# Asset streaming

The application owns one `streaming::AssetStreamer` (`src/asset_streamer.h`). It owns the mesh, texture, PBR material and legacy material engines, the shared fetch/decode workers, and cancellation at shutdown. The world and renderer consume immutable CPU results. The renderer owns GPU residency and retirement; its `GpuUploads` worker owns asset preparation, resource creation and copy submission.

Texture decode admission is capped at the codec concurrency (two) before shared workers take those jobs. Extra textures remain queued, leaving the other decode workers available for meshes, animations and materials. The native codec guard remains a process-wide safety bound for direct decoder users and separate pipelines; encoded reservations and codec scratch budgets are unchanged. Captures expose `codec_wait_total_us`, `codec_work_total_us` and `codec_completed` to distinguish time waiting for that guard from time spent inside it. These are cumulative worker counters, not main-thread frame time.

`SceneStreaming` takes immutable camera, bounds and texture-use snapshots from the scene bridge. Its worker completes visibility/quality scans and starts all admitted texture requests without waiting for further render frames. PBR and legacy material interests start on attachment; the same worker discovers their ordinary texture dependencies as soon as decoding completes. The mailbox coalesces pending snapshots and retains only one completed result. Scene epochs and texture serials reject obsolete results. Renderer access, GPU admission and binding remain on the application thread. Camera/bounds snapshots are refreshed at most every 250 ms, so new user input still arrives through application frames.

Texture and camera-aware avatar mesh requests use projected screen diameter to order visible work: `floor(90 * pixels / (pixels + 128))`, with input capped at 65,536 pixels. This preserves screen-area ordering within the scheduler's -100..100 range without squaring, logarithms or sorting consumers. Offscreen demand stays at -20; full-detail texture bounds (unknown bounds) and scene sculpt requests use 100. The player's avatar and HUD use the self tier described under [Player priority](#player-priority-2026-11-10). Shared requests take their strongest consumer's demand. Texture priority is independent of resolution, UV repeats and retained mip floors, so fixed-quality textures still favor larger visible objects. Existing queue aging continues to prevent starvation.

The texture worker computes the score once per object during its existing bounds scan and publishes it with the demand. Main-thread request creation uses that cached score; polling never overwrites the worker's newer priority on a shared handle. Avatar gather reuses the stable body projection already needed for LOD and maps it once per avatar, then aggregates shared mesh interests. This adds no projection, scene traversal or worker thread to avatar gather. GPU admission, upload ordering and the existing 250 ms texture snapshot cadence are unchanged.

The November 7 priority change passed eight selected Release checks: scene streaming, asset streaming, streaming stress, avatar frame, avatar quality, world worker, and both direct/indirect renderer smoke tests. Gated requests verify actual download order, shared demand, camera reprioritization without duplicate mesh requests, and the main-thread texture path retaining worker priorities. The Release viewer was rebuilt; live crowded-scene FPS has not been remeasured for this change.

The service maintenance worker checks retained interests for due transient retries every 100 ms, with the existing retry cooldown and at most 256 retries per cache per pass. It does not recreate evicted ready images or restart decoded-capacity failures behind GPU backpressure. An authorization-context revision permits a denied request to retry when capability endpoints change; repeated updates for the same context do not retry permanent denials.

Avatar mesh LOD uses stable simulator body dimensions, independently of animated attachment bounds used for visibility. Downgrades require 250 ms of sustained lower demand. Alternate LOD interests survive for 500 ms while their mesh UUID remains attached; detachment and session reset remove them. This prevents a decoded LOD's bounds from selecting and cancelling the next LOD every frame.

Transport-complete raw JPEG2000 assets missing their end marker get one bounded, non-strict decode attempt. Header/layout, component, dimension, allocation and cancellation checks still apply; short HTTP responses never enter this recovery path. Successful recovery is final usable content marked `recovered`, rather than a progressive download preview. `texture_recovered` counts these decode results in the live JSON evidence. Texture codec failures preserve a bounded diagnostic, and animation failures preserve the validation field and byte offset. The streaming panel and asset-issues JSON include these failure details.

The November 6 streaming changes passed 25 selected CPU, session, UI and GPU checks, including both renderer modes. New regressions cover 1,024 textures completing without render ticks, material dependency discovery, wall-clock retries, authorization changes, LOD feedback and cancellation, and resolution selection after GPU pressure. Both failing private texture samples recovered at 128, 512 and 2048 pixels. Local build/test evidence is recorded in `build/streaming-verification.json`; live crowded-region FPS has not been remeasured.

The crowded-scene follow-up found graphics upload pools retaining 22.70 GiB after loading. Growing whole-palette writes were responsible for every observed pool increase in the loading capture. Buffer writes now use reusable 1 MiB chunks; graphics and copy slots release oversized pools after GPU completion, and graphics pools participate in RAM accounting. The GPU regression grows the same payload over 112 frames: retained upload capacity falls from 90,292,224 to 6,291,456 bytes, with exact readback verification. This is an isolated allocation test, not a measurement of the live venue's new memory use.

Prepared world faces no longer stop at the indirect table's 65,536-record capacity, and large scenes keep conservative occlusion enabled. Adjacent same-object faces with identical material state and contiguous indices share direct submissions without changing transparent order or HUD picking. Direct and indirect GPU fixtures cover 80,000 faces, pixel equality, occlusion, revision changes and completed-pool retirement.

Material bindings use a RAM-budgeted LRU cache instead of clearing all bindings at 4,096 entries. Texture retirement invalidates only bindings referencing that texture generation; color/data sampling remains part of the key. A 6,000-binding regression checks unchanged reuse, selective retirement and pressure eviction. This is a test workload, not a new runtime capacity. A working set larger than the available budget can still cause repeated binding creation; capture hit/miss/eviction counters expose that case.

Pose evaluation validates each unique palette on its worker and publishes the result with its vector identity and immutable revision. The render thread checks that identity/revision before trusting the result; callers without matching validation retain the full matrix checks. Packing and GPU upload remain on the renderer. This moves validation work, rather than omitting it. Avatar scene publication marks retained components by generation and checks desired geometry only when pending uploads exist. Gather reuses mesh-demand records and classifies attachment HUD ancestry once per frame. New texture arrivals keep the scheduled 250 ms visibility cadence instead of forcing a full scan every frame.

The application moved to 16 fetch workers with the existing reservation backpressure and four decode workers (the decode limit has since become core-count based; see the limits table). This follows the live capture's eight continuously busy fetchers and mostly empty decode queue; it is a concurrency adjustment, not evidence that the CDN will serve twice as quickly. F4 captures add per-kind request/cache/retry counters and process/nonlocal GPU memory samples; see [capture semantics](performance/captures.md#streaming-and-memory-counters). Live venue throughput and FPS still need to be measured on the rebuilt executable.

A six-run alternating worker sweep used 96 fixture requests, real JPEG2000 decoding/mips/disk caching, a 128-pixel target, 512 MiB encoded reservations and **simulated 100 ms delay per network range**. Median cold completion was 1.548 s with eight fetchers and 0.872 s with sixteen. Every cold run made the same 112 range requests; warm runs made zero. Peak encoded reservations rose from about 134 to 259 MiB. These are reservation high-water marks, not actual payload or total process memory; the experiment checks latency overlap, not live CDN speed. Raw rows are in `build/crowd-fetch-benchmark.jsonl`.

This follow-up passed all 104 Release tests and 20 selected D3D12/NVRHI validation tests. Both executables were rebuilt. `build/crowd-verification.json` records build hashes, regression results, worker-sweep medians and log paths; the original live loading/settled analysis remains in `build/streaming-review/2026-11-06-crowd-analysis.json`.

```mermaid
flowchart LR
    Consumers[World / scene consumers] --> Handles[Typed request handles]
    Handles --> Cache[Representation cache / shared interests]
    Cache --> Fetch[16 fetch workers]
    Fetch --> Disk[Encoded disk cache / shared downloads]
    Disk --> Network[HTTP on cache miss]
    Disk --> Decode[4 decode workers]
    Network --> Decode
    Decode --> Cache
    Cache --> CPU[Immutable CPU snapshots]
    CPU --> Upload[Upload worker: preparation / D3D12 copy queue]
    Upload --> GPU[Render thread: publish after copy fence / retire]
    Geometry[2 geometry workers: prims / sculpts / terrain] --> CPU
    Handles --> Legacy[Legacy material batches: one throttled worker]
    Legacy --> CPU
```

## Using the service

```cpp
// Session must outlive the streamer. A replay uses replay_sources(directory).
streaming::AssetStreamer owner(streaming::live_sources(session));
streaming::AssetClient assets = owner.client(); // Pass this view to other systems.
auto mesh_request = assets.request_mesh(mesh_id, {.priority=50, .max_lod=2});
auto texture_request = assets.request_texture(texture_id, {
    .priority=50, .max_dimension=512,
    .sampling=texture::Sampling::srgb_mips
});

// Keep handles with the consuming object; inspect them during ordinary updates.
auto result = texture_request.snapshot();
if (result.status().usable()) {
    // Submit result.image to the renderer on its owning thread.
    // Preview data is temporary; needs_poll() stays true until final refinement.
}
texture_request.set_priority(100);
texture_request = {}; // Releases this interest; the final interest cancels pending work.
```

`AssetClient` exposes requests, per-consumer mesh completion hints and read-only statistics. It cannot reset the session, stop workers, clear the disk cache or expose the underlying engines. World workers and scenes receive this view. It holds a weak runtime reference, so a retained client cannot keep cache ownership or directory locks alive after shutdown. `AssetStreamer` is the noncopyable application owner.

`request_mesh`, `request_texture`, `request_material` and `request_legacy` return typed handles. A false handle has no admitted interest; its snapshot distinguishes retryable capacity rejection from a stopped service. Copies share one interest; independent requests also protect shared work from premature cancellation. `snapshot()` may enqueue work after eviction or a retry cooldown, but performs no download, decoding or completion callback on the caller thread. Retain the handle, rather than repeatedly acquiring one each frame.

All typed snapshots expose `status()`: `pending`, `preview`, `ready`, `failed` or `cancelled`, with a failure reason and retryability. `usable()` accepts preview/final CPU data; `final()` accepts only successful final CPU data; `needs_poll()` covers pending work, refinement and retryable failures. Failure reasons distinguish capacity, invalid/unsupported content, size, missing/denied assets, transport failures and lifecycle cancellation. A default handle reports `no_interest`; reset and shutdown report `context_reset` and `service_stopped`. CPU readiness does not mean GPU residency: the renderer separately waits for upload completion before binding a resource.

The mesh/texture/PBR cache key includes asset identity and representation. Consumers requesting identical representations share work. Different texture resolutions or color/data filtering are independent immutable outputs. An encoded texture cache allows later representations to reuse the original download. Live sources also share concurrent downloads by asset kind, UUID and requested byte range, so cold requests for different texture representations reuse one transfer. Cancelling one consumer leaves the transfer running for the remaining consumers.

Handles do not pin decoded memory. Holding a ready snapshot's `shared_ptr` does retain its CPU data; discard it once the renderer accepts the upload. Cache byte limits bound cache ownership, not arbitrary snapshots retained by callers. The low-level engine adapters remain for codec/cache tests; application consumers use `AssetClient`.

`watch_meshes(wake)` gives each subscriber its own completion hints. Polling one watch cannot drain another. Each watch holds at most 2,048 distinct IDs and reports overflow explicitly; the world then revisits its mesh interests. There are at most 256 live watches per runtime. Watches are hints, not a durable event stream; pending handles must still be polled. Wake callbacks may run concurrently on workers and must be short; an observer exception cannot turn a successful asset into a failure.

Only the application calls `owner.on_session_event(event)`, before forwarding events to world consumers. A new session generation or transition to offline/failed calls `reset_session()` once; older and duplicate events cannot reset current requests. A region change resets region-scoped legacy materials while retaining UUID-based mesh, texture and PBR requests. Clearing a world/scene only releases that consumer's interests and GPU resources.

`reset_session()` invalidates old interests, cancels pending jobs and rejects stale publications. Complete mesh/texture/PBR entries and encoded texture bytes stay warm; incomplete previews are discarded; the legacy cache resets. Owner destruction stops and joins workers and releases cache ownership even when clients remain alive. Those clients/handles safely report a stopped service. Previously retained immutable snapshots remain valid. Ordinary request/snapshot operations are synchronized; session lifecycle operations are serialized by the application, and owner destruction must not race calls through references to the owner itself.

## Threads and sources

`Sources` supplies typed fetch, local lookup, ready and failure functions. `live_sources` connects the session transport and optional capture bundle; `replay_sources` supplies bounded local bundle readers. Tests inject sources without a network or graphics device.

Fetch and lookup functions execute on the fetch pool. Decoding, PBR parsing, resizing and mip generation execute on the decode pool. Mesh header parsing stays on the fetch worker because it selects the next range. Capture callbacks run on workers before ready publication and may run concurrently. Sources must be thread safe and honor stop tokens. They must not destroy their own engine or runtime from inside a callback. OpenJPEG 2.5.4 uses a separate native codec per call, with one native codec thread to avoid nested thread pools. No per-asset thread is spawned.

The world coordinator dispatches bounded batches to two persistent geometry workers. Prim tessellation, sculpt generation and terrain patch construction run there; only the coordinator mutates world state. The upload worker scans mesh bounds and section centers, validates indices, creates GPU resources, copies staging data and records/submits three reusable copy command lists. It owns its own NVRHI lifetime tracker. Copy resources start in COMMON; after their copy fence completes, the graphics queue waits on that copy submission and transitions them once into permanent read-only states. Cancellation retains resources until both copy and graphics fences are safe. Shutdown joins the upload worker before device teardown.

The main thread still selects visible assets/quality, manages handles and GPU residency, queries texture allocation size, publishes completed uploads, builds draw bindings and records the frame. Small UI/material/fallback uploads remain on the graphics path. There is no per-frame asset byte allowance anymore; bounded queues and three in-flight copies provide backpressure independently of frame rate.

One process-owned WinHTTP session retains connection pooling across fetch workers. Connection and request handles close inside each request, before thread teardown; WinHTTP cleanup must not run in thread-local destructors under the Windows loader lock. Cancellation, TLS checks and response validation remain independent. This does not remove the existing range, redirect, authentication or size checks.

Legacy `RenderMaterials` retains a dedicated worker: batches of at most 50 IDs and at least one second between network requests. Running that protocol through unrestricted parallel requests would defeat its throttle. It operates concurrently with mesh, texture and PBR work.

## Persistent cache

`AssetDiskCache` (`src/asset_disk_cache.h`) stores immutable encoded ranges separately from decoded CPU representations and GPU resources. `live_sources()` installs it automatically at `%LOCALAPPDATA%\Prism\cache\secondlife-v1`. `cached_sources(source, cache)` allows tests and other callers to inject a directory and byte/entry limits through `DiskCacheConfig`. Replay sources remain local bundle readers and never consult this cache.

The on-disk key is asset kind + UUID + offset + requested length. Texture chunks, mesh headers/LOD ranges and whole PBR responses survive viewer restarts. A mesh LOD change cannot invalidate a texture record. The cache retains only successful, complete, bounded transport responses; HTTP errors and partial responses are not stored. Existing format decoders still validate the returned asset. Cached responses and consumers sharing a transfer do not increment HTTP request/received-byte counters.

Each versioned file contains its key, total asset size, payload length, encoded bytes and a SHA-256 checksum over header and payload. Reads check the file size, exact key, expected range and checksum before returning bytes; damaged records fall back to downloading and replacement. Writes use a private temporary file and atomic rename. A crash may leave an uncommitted temporary file, which the next owner removes. There is no separate index file to corrupt. Initialization reconstructs a bounded index on a fetch worker, and later lookups/eviction use that index. Least-recently-used entries are evicted within the byte and entry limits; persistent access timestamps are updated at most once per minute. Only names belonging to this cache format are removed.

Disk reads/writes, hashing, startup indexing and clearing run on the existing worker pool. Cache stats are atomic snapshots. Unrelated downloads remain parallel; duplicate ranges share a transfer and independent cancellation interests. A directory ownership lock prevents two viewer instances from mutating the cache simultaneously; a second instance or an unwritable cache falls back to network loading. Disk failure must not turn a successful download into a missing asset.

Settings → **Clear asset cache** removes persistent entries on a worker without destroying the active scene's RAM/GPU resources. Downloads that started before or during clearing can still satisfy their consumers but cannot repopulate the cleared cache. New requests after clearing may cache again. The button reports progress, completion or retry, and is keyboard accessible.

Aggregate metrics: `asset_disk_hits`, `asset_disk_misses`, `asset_shared_fetches`, `asset_disk_writes`, `asset_disk_corrupt`, `asset_disk_errors`, `asset_disk_evictions`, and `asset_disk_bytes`. The cache stores asset UUIDs and encoded content, but no capability URLs, HTTP headers or credentials.

The SL reference uses a threaded texture cache with UUID/header/body records and a small decoded fast cache, and checks mesh header/LOD ranges on disk before requesting them. Its general disk cache trims by recent file timestamps. References: [texture cache interface](https://raw.githubusercontent.com/secondlife/viewer/develop/indra/newview/lltexturecache.h), [mesh repository](https://raw.githubusercontent.com/secondlife/viewer/develop/indra/newview/llmeshrepository.cpp), [disk eviction](https://raw.githubusercontent.com/secondlife/viewer/develop/indra/llfilesystem/lldiskcache.cpp). Prism uses these behavioral principles with its own format and existing pools; it does not copy or link the reference implementation.

Current scope: cache records are exact requested ranges, not a sparse file that merges arbitrary overlapping requests. The existing texture RAM cache combines encoded chunks for representation reuse. Legacy `RenderMaterials` batches retain their in-memory cache and throttle; they are not persisted by this layer. Cached UUID content is treated as immutable within the Second Life cache namespace. Prefix previews are supported; stopping downloads at a requested quality remains future work.

## Scheduling, limits and recovery

Runtime memory allowances follow physical RAM, commit headroom and the OS VRAM budget. See [the shared policy and retained-limit audit](memory-budgets.md); the table below describes current defaults. Historical benchmark budgets later in this document describe those runs, not current cache ceilings.

| Resource | Default bound |
| --- | --- |
| Shared workers | Application service: 16 fetch (`AssetStreamer::default_fetchers`; 32 was tried on 2026-11-11, stayed fully busy with arrival still fetch-bound, and was reverted) and the texture codec limit + 2 decode; the constructor accepts 1–64 fetch and 1–16 decode. The standalone adapter pipeline keeps its 8-fetch default. |
| Queued stage jobs | 262,144 across both queues |
| Encoded work reservations | Pipeline RAM pool (64 MiB at least): the actual payload from arrival through decode. A fetch reserves nothing (2026-12-19) |
| Mesh decoded cache | Mesh RAM pool; representation admission scales with bytes |
| Texture decoded cache | Texture RAM pool, including mips |
| Texture encoded cache | Encoded RAM pool and ordered LRU |
| Persistent encoded cache | 2 GiB / 262,144 records; mesh, texture and PBR assets; textures as canonical segments |
| PBR / legacy cache | Separate RAM pool entry allowances |
| Shared-cache interests | Scales with each typed cache's allowance |
| Texture input / dimensions | 16 MiB encoded / at most 2048 × 2048 |
| OpenJPEG scratch | Decodes are admitted by estimated size against the codec RAM pool (256 MiB at least), one alone whatever its size; the allocator refuses only when the system does (2026-12-19) |
| Geometry workers | 2; batches of 4 prims/sculpts or 8 terrain patches |
| Asset upload worker | Upload RAM pool and proportional request count; 3 copy command lists with reusable staging |
| Renderer admission | Upload RAM pool; mesh/texture bytes and retirement follow DXGI VRAM budgets |

A fetch reserves nothing while it runs (until 2026-12-19 it reserved its kind's largest payload, which tied the number of fetches running to free RAM: see the section of that date). At decode handoff the actual encoded payload is charged, and stays charged until its decode completes; fetching pauses while that backlog is over the pool's allowance. Fast downloads cannot build an unbounded encoded backlog. Cache memory, codec scratch, in-flight response chunks, retained snapshots and GPU allocations are separate budgets; the reservation is not a process memory cap.

The native allocator counts what OpenJPEG holds, including alignment headers and overlapping reallocations, and refuses a block only when the system does; that still produces a retryable capacity result instead of classifying the image as invalid. Memory is kept in hand by admission instead: half the processors' worth of native decodes run at once (2 to 8), fewer when the images waiting would together take more scratch than the codec pool allows, and additional decode workers wait cancellably. Fetching, mesh/material decoding and image preparation continue independently. A six-worker regression checks every pixel of 2048×2048 RGBA decodes under contention, allocator alignment/overflow and cleanup.

Queued work uses the highest interested consumer priority. Scene demand uses −100…100; the player's own avatar and HUD use a separate tier (`self_priority`, 200, in `src/asset_priority.h`). Age adds one priority point per 100 ms, capped at 50 (five seconds), so waiting scene work still rises past newer offscreen demand but can never overtake the player's assets. Visible textures, nearby meshes and sculpt inputs receive higher priority from the scene bridges. Updates can reprioritize jobs already queued; active jobs finish or observe cancellation.

Network/timeouts, unavailable capabilities still being discovered, HTTP 408/429 and selected 5xx failures get four attempts with cancellable 100/400/1600 ms delays. A transient failure remains retryable after a five-second cooldown, driven by service maintenance or the next snapshot. Legacy retries preserve the one-second throttle. Permanent failures such as 403/404, invalid content and range errors are not repeatedly downloaded. Capacity rejection can be retried when space becomes available. Cancellation and reset generations prevent late results from attaching to a replacement request. A fetch stopped by something other than its own request (the session ending its downloads at a teleport, a shared download whose first asker left) counts as transient too, and new capabilities ask again at once for everything that was waiting to be retried: see the 2026-12-09 section.

## Quality and GPU handoff

Mesh requests choose the highest available LOD no greater than the requested LOD, falling back to the cheapest available higher LOD if necessary. The world selects LOD from object size and distance, with downgrade hysteresis. Existing geometry stays visible during replacement decoding and upload. Geometry replacement within the same object lifetime retains unchanged texture/material bindings and GPU texture handles; only changed appearance dependencies are released.

World LOD camera demand is published every application frame independently of texture visibility work. The renderer bridge coalesces the latest update per object and retries up to 64 replacements fairly per frame; one pending GPU copy no longer blocks other uploads, deletion or pose updates. Existing geometry stays installed until the replacement is ready, and staged consumers retain shared uploads if another owner disappears. Nearby avatars keep distance-based detail when outside the frustum instead of forcing low detail on a camera turn. Fetch, decode and copy-upload workers run independently of rendering; publication, camera sampling and avatar pose scheduling remain synchronized with application frames.

Normal interactive sessions choose texture dimensions from how many pixels one full texture width covers on screen, with a 2x margin, rounded to 128–2048, with downgrade hysteresis. That width comes from each mesh's own mapping, measured at upload (`texture_span.h`: the surface one texture width covers along its most stretched direction, for 80% of the mapped area) and scaled by the instance, and is never taken as less than the object's diameter, which was the whole rule before. A face that magnifies its texture (repeat below 1) asks for proportionally more; repeats above 1 keep the allowance they had. So an atlas cell or magnified image stretched over a face asks for more, and nothing asks for less than it used to. Captures record `texture_detail` in the manifest: visible textures by resolution wanted and held (what is resident, not what was last decoded), and those held below what is wanted. `whole_image` counts those whose whole image is held, which are not short. The rest are split by cause: `short.pressure` (texture pressure has it there), `short.limited` (a larger size could not be had and is being waited out), `short.no_room` (it wants a larger image and the texture budget has no room), `short.request_failed`, `short.awaiting_request` (still on its way) and `short.idle.*`, which none of these explains and is a fault to look for. `pressure_x100` is the pressure itself (2026-12-19 section). Color mip chains use linear-light, alpha-weighted filtering; data maps use linear channel averages. A UUID used simultaneously as both color and data stays at exact full resolution in the current scene bridge. Sculpt inputs also use exact full images. GPU publication waits for every mip to upload, and old textures remain bound until their replacements are ready. Allocation, upload queue, staging and retirement accounting include mip levels.

Capture/replay and fixed-frame diagnostic runs retain exact full-quality requests so existing comparison fixtures stay reproducible. Capture queues can hold early mesh/texture completions until replay identity registration; snapshot polling does not repeat capture callbacks.

Use `--adaptive-streaming` to exercise live quality selection in an offline replay, or `--no-adaptive-streaming` to compare exact textures and mesh LODs. These override the automatic mode selection.

OpenJPEG decodes at the requested wavelet resolution before mip preparation, reducing CPU work and temporary memory for distant textures. Large raw JPEG2000 assets also attempt a 128-pixel preview after the first 1 MiB range. A continuation downloads the remaining ranges and publishes the complete requested representation. Unsupported prefixes simply continue without a preview. Previews never enter capture bundles or sculpt generation, and consumers retain their interest until final refinement. Reset/cancellation discard incomplete cache entries; final publication replaces preview byte accounting.

**Current limit:** previews improve time to first visible texture but still fetch the complete codestream eventually. This does not yet stop network transfer at a distant texture's required quality. Actual CDN throughput, simulator throttling and network latency remain external limits.

## Repeatable benchmarks and stress tests

The maintained runners are `tools/benchmark_asset_streaming.py` and `tools/asset_streaming_benchmark.cpp`; generated results and private captures stay under ignored `build/`. The Python runner writes raw logs/CSVs, per-run results and medians to a **new** output directory. Reports include input and executable SHA-256 identities, host information and workload settings. `--baseline previous/report.json` compares only matching input, quality, camera, resource counts and measurement windows. Worker counts are recorded separately so concurrency configurations can be compared.

```powershell
cmake --build --preset release
ctest --preset release
& .\build\release\Release\prism_asset_streaming_stress_tests.exe --rounds 200

# Authored JPEG2000 fixtures; unique requests repeat inputs if fewer than 96 exist.
python tools/benchmark_asset_streaming.py --runs 3 --output build/bench-textures textures --executable build/release/Release/prism_asset_streaming_benchmark.exe

# Identical inputs, with a different fetch-worker count.
python tools/benchmark_asset_streaming.py --runs 3 --output build/bench-textures-16 --baseline build/bench-textures/report.json textures --executable build/release/Release/prism_asset_streaming_benchmark.exe --fetchers 16

# A private recorded scene: supply its actual camera and expected final counts.
python tools/benchmark_asset_streaming.py --runs 3 --output build/bench-scene scene --viewer build/release/Release/prism.exe --replay path/to/scene.events --bundle path/to/scene-assets --camera-local X Y Z DX DY DZ --expected-meshes M --expected-textures T
```

Texture mode accepts `--assets DIRECTORY` for a private JPEG2000 corpus, choosing the largest files with stable ordering. It runs real native decoding, mip preparation and production disk caching against an in-memory source with configurable simulated latency (default 20 ms), using 96 requests at 512 pixels. Each process uses its own temporary cache, runs cold then warm, and requires zero network requests in the warm phase. It never clears the viewer's cache. Files are loaded before timing; the corpus is capped at 512 MiB and each encoded file at 16 MiB. This measures the CPU asset pipeline, not GPU uploads or live CDN throughput.

Scene mode uses decoded capture assets and measures the geometry/scene/GPU path. It records 20,000 uncapped hidden frames at exact quality by default, a five-second loading window and 2,000 fully loaded steady frames. It rejects incomplete runs, mismatched final counts and readiness that does not persist through the steady window. Increase `--frames` for slower configurations. Time-to-ready starts with render-loop frame intervals, not process launch. Close competing viewers, retain identical captures/camera/settings, use the same hardware/driver, and compare several Release runs; validation builds are for correctness.

CTest includes the native benchmark's small correctness smoke test, consumer ownership/status tests and a 24-round mixed-asset stress test. The stress test exercises shared-consumer cancellation, resets during blocked fetches, transient/permanent failures, alternating mesh LODs, texture quality changes, decoded-cache eviction, bounded reservations and shutdown with retained clients. `--rounds 200` extends the same workload. Python report tests are included when a Python 3 interpreter is available; Python is not required to build the viewer. Timing improvements are reported, never asserted as machine-independent test thresholds.

Interface hardening verification (2026-11-04): all 45 tests passed in both Release and D3D12/NVRHI validation builds, plus an extended 200-round Release stress run. The normal Release executable is updated. The permanent runners and matching-report comparison completed against the existing private workloads: two texture runs averaged by their median at 1.652 seconds cold and 1.532 seconds warm, with zero warm network requests; one recorded-room run reached 424 meshes/494 textures in 3.572 seconds. These runs verify the tools and preserve the earlier performance gains; they do not establish an additional speedup from this interface change. Raw evidence is in `build/interface-hardening/texture-final/`, `scene-final/`, `tests-owner-release.log`, `tests-owner-validation.log` and `stress-owner-200.log`. Live CDN loading and interactive login were not remeasured in this pass.

## Parallel preparation, uploads and decode measurements (2026-11-04)

Measured on this workstation (Core i9-13900K, RTX 5090). These compare the previous Prism build with this change, not Prism 1.0 or the Linden viewer. Three runs per configuration were repeated after the user signed off the other viewer. The baseline contains only the same added timing counters.

The recorded room uses the same camera, 1720×685 viewport, 20,000 uncapped hidden frames, exact asset quality, and local decoded capture bundle. Every run reaches 424 resident meshes and 494 textures; four textures absent from the recording remain absent in both builds. This isolates scene/geometry/GPU handoff and does not measure network or native texture decode. Times below are medians of the three runs; readiness starts at the render loop, not process launch or login.

| Recorded scene metric | Before | After | Change |
| --- | ---: | ---: | ---: |
| Time to all recorded resources ready | 6.141 s | 3.754 s | 39% less |
| Loading frame p95 (first 5 seconds) | 4.284 ms | 2.209 ms | 48% less |
| Loading frame p99 (first 5 seconds) | 6.387 ms | 3.719 ms | 42% less |
| Main-thread scene update total (first 5 seconds) | 663 ms | 376 ms | 43% less |
| Fully loaded frame median (last 2,000 frames) | 1.602 ms | 1.192 ms | 26% less |

Fully loaded p95 varied substantially (after: 2.94–4.30 ms; before: 3.14–3.83 ms), so this sample does not establish a steady-state tail-latency improvement. Loading readiness ranged 5.88–6.21 seconds before and 3.66–4.00 seconds after.

A separate encoded-texture benchmark requests the 96 largest complete JPEG2000 assets from the local cache (97,627,594 encoded bytes), with a 512-pixel target and color mip chains. It uses the production texture engine and disk cache, a fresh runtime for each phase, and an in-memory source with **simulated 20 ms latency per missing range**, without a bandwidth limit. Both versions fetch the same 141 ranges on cold runs and zero on warm runs. These are large-texture stress results, not representative live CDN timings.

| Encoded texture batch | Before | After |
| --- | ---: | ---: |
| Cold disk cache, all 96 final representations ready | 31.586 s | 1.622 s |
| Warm disk cache, all 96 final representations ready | 32.995 s | 1.781 s |
| First preview, cold cache | None | 45 ms |
| First preview, warm cache | None | 8 ms |

All batches completed without decode failures. The same 96 images also completed at full resolution. A full-resolution pixel comparison covered 1,077,936,128 channel samples: identical dimensions and opacity, mean absolute channel difference 0.053/255, maximum difference 3/255. These small differences come from lossy decoder rounding; the independent lossless fixtures remain exact. The large gain combines replacing JasPer with OpenJPEG, native wavelet reduction before image preparation, concurrency and reservation changes; it is not attributable to thread count alone. Reduced-resolution wavelet reconstruction can differ from resizing a full image, while exact/sculpt requests retain full resolution. The cold and warm variations here are small compared with the decoder gain; a warm cache is not expected to beat every individual cold run.

A fetch-worker sweep at that revision measured 1.792 s with four, 1.622 s with eight, and 1.620 s with sixteen for the cold batch. Eight was retained then because sixteen added no useful gain in this workload. Peak encoded reservations increased from 64 to 128 MiB; the native allocation cap was 384 MiB. These were bounded accounting limits, not total process memory. The later crowded-scene changes below supersede that default and the fixed memory allowances.

Raw CSVs, summaries, benchmark harnesses and the instrumented baseline are under `build/streaming-parallel/`. Captured user assets stay in the ignored build tree. Frame CSVs now include `scene_update_ms`, `ready_meshes` and `ready_textures`. Asset uploads are independent of frames: the old per-frame `upload_bytes` is zero; cumulative uploaded bytes, queue/retirement totals and reusable upload-worker staging describe that path.

Final verification: all 41 tests pass in both Release and D3D12/NVRHI validation builds. New checks cover real geometry-worker overlap and exception recovery, actual-byte reservation backpressure, reduced-resolution/prefix decoding, allocator overflow and cleanup, preview refinement/reset/last-interest cancellation, and a renderer integration test that withholds a sculpt until its complete texture arrives. Existing tests cover image correctness, mip uploads, cancellation, retirement, resize, LOD replacement, logout and shutdown. The normal Release executable is updated.

## Earlier pipeline measurement (2026-11-04)

Release: all 40 tests passed. The D3D12/NVRHI validation build passed the renderer test (including adaptive refinement, complete mip uploads and mid-upload cancellation), the service/concurrency test, and the related world, codec, capture and legacy tests. The residency fixture excludes terrain so its only GPU slot belongs to the removable object regardless of worker batching; it passed ten consecutive runs.

The deterministic streaming suite gates fetches and decodes to prove actual overlap and reservation backpressure. It also covers independent consumer cancellation, transient recovery after exhaustion, permanent failures, priority changes, separate native decoder lifetimes, representation isolation, reset and service shutdown. The legacy test verifies that undrained completion hints cannot stall handle consumers. World mesh tests cover low/high LOD transitions and warm reuse. Existing parser, transport, capture and GPU retirement tests remain enabled.

The synthetic benchmark requests 24 one-pixel assets with 20 ms simulated fetch time and 10 ms simulated decode time. Both configurations use the new pipeline and the same memory budget. Windows sleep scheduling contributes to measured elapsed time.

| Run | 1 fetch / 1 decode | 4 fetch / 2 decode |
| --- | ---: | ---: |
| 1 | 785 ms | 311 ms |
| 2 | 768 ms | 297 ms |
| 3 | 756 ms | 315 ms |
| Median | 768 ms | 311 ms |

The median is 2.47× faster in this synthetic workload. Peak encoded reservations were 32 MiB and 64 MiB respectively; these are conservative reservations, not actual one-byte payload memory. This measures pipeline overlap, not production decode throughput or frame performance.

```powershell
cmake --build --preset release
ctest --preset release
& .\build\release\Release\prism_asset_streaming_tests.exe --benchmark
cmake --build --preset validation
ctest --preset validation -R '^renderer$|asset_streaming|world_mesh|texture_decode|asset_bundle|legacy_material'
```

Aggregate evidence includes fetch/decode queue lengths, active counts, reserved/peak bytes, queue residence, fetch/decode elapsed time, renderer upload admission-to-copy latency and texture request-to-binding latency. Stage durations are summed wall time across workers (fetch includes network waits), not CPU utilization; current upload readiness means the copy fence has completed; the older synchronous measurements below used graphics ordering instead. No asset IDs or capability URLs are added to the evidence.

## Cache regression checks (2026-11-04)

A renderer regression first reproduced the LOD replacement discarding an unchanged GPU texture, then passed with bindings retained. The persistent-cache suite covers cold/warm/restarted reads, distinct asset kinds and mesh ranges, checksum recovery, byte/entry eviction, failed/partial responses, unavailable or already-owned directories, independent cancellation, concurrent unrelated downloads, simultaneous texture representations, and asynchronous clearing during a transfer. The service fixture downloads one mesh, one texture and one PBR asset (three network calls total), then requests alternate LOD/resolution and repeats through a new runtime without any additional network calls. The UI test activates the clear button through the keyboard and checks that disk usage reaches zero. These are synthetic checks, not a live-region performance measurement.

Final verification: all 41 Release tests passed; the cache, renderer and UI checks passed with D3D12/NVRHI validation. After the visual review corrected the button spacing, the UI checks passed again in both builds, including non-overlap and high-DPI layout checks. The normal Release executable is updated.

## Local failure diagnostics (2026-11-06)

`--asset-diagnostics PATH` writes a local JSON snapshot every ten seconds while a world is active. The crowd launcher enables it as `build/avatars-live-*.asset-issues.json`. It preserves the last connected snapshot after logout. Unlike aggregate evidence, this opt-in file contains texture/mesh/material/animation asset IDs, plus local scene IDs for unresolved textures; it contains no capability URLs, credentials or avatar account IDs. Failure and phase numbers use `streaming::Failure` and `streaming::Phase` in `src/asset_status.h`. Texture entries distinguish source failures, refinement, visibility, upload completion and residency pressure. The snapshot is bounded to 128 texture issues, 16 dependents per texture and the existing 64 failures per asset kind; it is diagnostic evidence, not a complete scene export.

The crowd launcher also passes `--no-evidence-image`. This suppresses automatic scene captures while retaining aggregate logs, local asset diagnostics and typed event recording.

## Player priority (2026-11-10)

Everything the player's own avatar and HUDs need is requested in the self tier: textures (including bakes, sculpt maps and material maps on those components), attachment meshes, morph-mask bakes and animations. Scene and other avatars' assets keep loading concurrently; the tier only decides order when both are queued. Other avatars' animations follow that avatar's projected demand (+10, at most 100) instead of a fixed 100.

Self textures start at full resolution (2048) on attachment, rather than 128 followed by a visibility scan, and remain full resolution and visible when offscreen. The player's attachment and body meshes stay at the highest LOD. Self texture uploads go ahead of ordinary scene uploads on the copy queue. When the GPU texture budget is full, a self texture may evict visible scene textures (lowest priority first); scene textures still evict only invisible textures. Self textures are never eviction victims and retry admission every 50 ms instead of 250 ms.

A visibility result that is older than a main-thread request is still applied when it asks for a higher resolution, so a texture's first upgrade no longer waits an extra scan.

## Texture completion hints (2026-11-10)

`AssetClient::watch_textures(wake)` delivers the image UUID of every texture representation that publishes a preview, final image or failure (baked textures included), separately from mesh hints. The scene no longer re-polls pending textures every frame: a texture whose download is pending is parked until a hint names its UUID, and a texture waiting for its GPU copy is parked until the copy fence completes (checked each frame, a cheap atomic). A four-per-frame round-robin sweep rechecks parked downloads in case a hint is lost; watch overflow, a missing watch or a new streamer recheck everything. The per-frame work budget (64) therefore covers actual work only, and the batch is taken before processing so the player's textures, scheduled at the front, are handled first without repeating within a frame. `TextureCounts` reports `downloading` and `uploading` alongside `queued`.

## Partial texture downloads (2026-11-10)

Texture requests fetch only the bytes their resolution needs when the codestream allows it. `texture_layout.h` reads the main and first tile-part headers without the codec. A prefix is trusted only for a single tile with resolution-first packet order (RLCP or RPCL, or LRCP with one layer) and no progression changes; the viewer's own uploader writes RLCP. Anything else, including JP2 boxes, is fetched whole.

For a reduced decode, the estimate starts at 1.6x the payload, halves per discarded resolution level, and never goes below 6 bits per output sample (so flat, sharp-edged textures, which compress small, are fetched nearly whole). It was checked by decoding 33 viewer-style encodes (RLCP, rate layers 8192..8; natural images plus synthetic patterns at 512, 1024 and 2048) from the estimated prefix and from the whole file with OpenJPEG at the same reduction: every case was at or above 44 dB PSNR and most were bit-identical. Typical estimates (before rounding to a segment boundary) for a 2048 texture: 10% for 128 px, 20% for 256 px, 40–80% for 512 px; a 1024 texture needed at 256 px fetches about 40%.

The first range is sized from the requested dimension (32 KiB up to 256 px, 128 KiB to 512, 512 KiB to 1024, 1 MiB otherwise), and the result is rounded up to the next canonical boundary. A later, larger request reuses the retained prefix from the encoded RAM cache and fetches only the tail. The 128-pixel preview path still applies when a 1 MiB first range is not enough.

The persistent cache stores texture and baked-texture bytes as canonical segments: boundaries double from 16 KiB to 1 MiB, then every MiB. Each request is one network range; the cache splits it into segment records, reads leading segments locally, and joins a transfer already in flight from the same offset (another resolution of the same texture) instead of starting a second one. Unaligned ranges keep exact-range records. Records written before this change are not reused, so the texture cache refills once. `texture_stats().partial_decodes` and `partial_saved_bytes` count reduced decodes and the bytes they left unfetched.

## Block-compressed textures (2026-11-10)

In live sessions, mipmapped scene textures larger than a 128x128 preview are stored on the GPU as BC7 (1 byte per pixel instead of 4). The decode worker encodes every level right after mip generation (`texture::compress_image`, encoder in `src/texture_bc7.cpp`), so neither the main thread nor the upload thread does any encoding. The image keeps its base RGBA for CPU users (opacity, captures) and drops mip RGBA, so CPU memory is unchanged while GPU allocations, staging and upload bandwidth fall to about a quarter. Textures are typeless BC7 viewed as `BC7_UNORM_SRGB` for color slots and `BC7_UNORM` for data slots, like the RGBA path. Residency admission sizes BC7 allocations with `GetResourceAllocationInfo`, so the same texture budget holds about four times as many full-resolution textures.

These stay RGBA:
- the player's own textures (self tier), for full fidelity on the avatar and HUDs;
- exact-sampled images (sculpt maps, avatar bakes with morph masks);
- previews and small textures;
- bases that are not a multiple of 4 pixels (a D3D12 requirement for BC formats).

A cached decode is shared, so a texture first decoded for the scene and later used by the player can stay BC7 until it is decoded again.

The encoder uses BC7 mode 6 only: one RGBA line per 4x4 block with p-bits and 4-bit indices, principal-axis endpoints plus one least-squares refinement, and no mode search. It runs at about 10 Mpix/s per worker (roughly 0.15 s for a 1024 texture with mips). Quality on test photographs:
- 40–50 dB RGB, and 53 dB on an alpha gradient with text;
- about 39 dB on blocks whose channels vary independently in x and y (the single-line worst case).

Its output was decoded bit-identically by Pillow's independent BC7 decoder. Replays and smokes keep exact RGBA so their pixel checks stay deterministic. `--texture-compression` / `--no-texture-compression` override the default. The `texture_compressed`, `texture_compressed_bc1`, `texture_compress_us` and `texture_compressed_saved_bytes` metrics report the work and the GPU bytes saved.

### BC1 for opaque colour (2026-12-21)

An opaque image (every alpha 255 at decode) sampled as colour (`Sampling::srgb_mips`: diffuse, PBR base colour and emissive, legacy specular colour) is stored as BC1 instead: 8 bytes a block, half of BC7, an eighth of RGBA. Everything else stays BC7: anything with alpha, and data maps (normals, roughness/metal), whose lighting shows BC1's 565 endpoints as banding. The encoder (`src/texture_bc1.cpp`) uses the principal axis, two least-squares refinements and, for flat blocks, the endpoint pair whose two-thirds point lands nearest the colour. It always writes the four-colour mode, so no texel decodes as clear. Storage is typeless `BC1` viewed as `BC1_UNORM_SRGB`/`BC1_UNORM`, as BC7 is. Disk records moved to format 3 (a flag bit names BC1), so BC7 records from before are decoded again. On four 1024x1024 pictures from `docs/landing-assets` it gave 35–43 dB RGB against BC7's 41–52 dB (6–9 dB lower, usual for BC1), encoded in 52–70 ms against BC7's 69–109 ms, and Pillow's BC1 decoder read its blocks within 1 of `decode_bc1_block`, every texel solid. Not yet measured: VRAM held in a busy region before and after, and how visible the banding is in-world.

## Resource retirement (2026-11-10)

Retired meshes, textures and material bindings are destroyed on a background thread (`DeferredRelease`, `src/deferred_release.h`). The renderer still decides when a resource may go (after its last frame's fence) and updates its accounting at that point; only the final release of the GPU objects moves. A live capture showed frames that retired about 64 textures spending 15–25 ms in frame completion on the render thread.

## Animesh (2026-11-10)

The ExtendedMesh extra parameter (0x70, bit 0) marks an Animesh linkset root, and ObjectAnimation (High 30) carries its signaled animation list; `World::object_animations()` keeps the latest list per object UUID, including lists that arrive before the object, and drops it when the object is deleted.

`AvatarExchange` publishes each Animesh linkset root (in-world, or worn directly by an avatar) as a control avatar: an `AvatarInput` with `control` set, a synthetic avatar-shaped owner (`control_owner_local`) and the linkset as its only attachment. Control avatars use the default shape's weights and no bakes, so no body renders, but their bones stay at `avatar_skeleton.xml` positions and scales: the reference viewer never applies visual parameters to a control avatar's skeleton, and the default sliders stretch Bento eyelids; their root is the Animesh object's pose without foot placement, hover or ground plane, and they play the object's ObjectAnimation list. Only rigged meshes render on a control avatar; unrigged prims stay ordinary world objects or attachments. A worn Animesh is placed at its linkset root on the wearer, using the wearer's previous evaluation, and the wearer never skins its rigged meshes or applies their joint overrides. Animesh worn by the player streams in the self tier. Control avatars have no nameplates. The world worker requests in-world meshes with their skin: a rigged mesh part of an Animesh linkset is left to the control avatar and hidden from the static path, while a rigged mesh rezzed in-world without the Animesh flag renders as static geometry in its bind pose, as the reference viewer does (it used to be rejected as unsupported). Avatar frame stats report `control_avatars` and `animesh_excluded` (worn Animesh parts kept off the wearer).

Current limits: the bind-shape rotation correction the reference viewer applies to the control avatar root is not applied, nor its position/scale constraint fixups; Animesh seated on another object is not published; replay recordings do not store the Animesh flag or ObjectAnimation events.

## Simulator object data (2026-11-10)

Assets come from HTTP capabilities, but object descriptions come from the simulator over UDP, and an asset request cannot start before its object is known. `AgentThrottle` now sends the reference viewer's default 3000 kbps profile (task channel 1006 kbps, previously 512 kbps).

Live sessions keep a persistent object cache (`world::ObjectCache`, `%LOCALAPPDATA%\Prism\cache\objects-secondlife-v1`, one file per region UUID). It stores each ObjectUpdateCompressed block with the CRC it carries. On a region with a cache file, the handshake reply asks for ObjectUpdateCached probes instead of full objects; a probe whose CRC matches a stored block replays that block through the normal compressed-update decoder, and any other probe is requested with RequestMultipleObjects as before. Without a cache file the simulator sends objects directly, which fills the cache for the next visit. Files are bounded (65,536 objects or 64 MiB per region), validated on load and discarded whole when malformed; changed regions are written every 30 seconds and when a circuit ends. Cache misses are now requested up to 255 per packet every 50 ms (previously 64 per 100 ms). `Traffic` reports `object_cache_hits` and `object_cache_misses`. Objects with PBR materials are never cached: the simulator sends their GLTF material overrides only alongside a full update, so a replayed block showed the base material (wrong maps, unintended metal). Format version 2 discards files written before this rule. Tests and replays do not enable the cache. **Clear asset cache** does not yet remove object cache files.

## Commit headroom, the texture cap and materials by region (2026-11-15)

Found at a crowded venue: textures at their limit and avatars losing theirs with RAM and video memory free, nearby textures that stayed small until the place was left and entered again, and legacy materials listed as unavailable. The sources compile and the twelve affected CPU tests pass (`memory_budget`, `legacy_material`, `session_teleport`, `session_owner`, `scene_streaming`, `asset_client`, `asset_streaming`, `asset_streaming_stress`, `texture_decode`, `world_worker`, `avatar_frame`, `performance_capture`). Of the 42 graphics tests 39 pass, the texture residency and adaptive refinement cases in `renderer` among them. `ui` and `ui_indirect` fail on "settings controls do not fit or scroll into view at high DPI", which `build/fatal-errors.log` shows failing the same way that morning, before these changes; `frame_metrics` depends on `ui` and did not run. One run of `ui_indirect` stopped at "HUD press started orbit or lost capture" instead, and did not do so again. None of this has run at a venue.

**The limit was commit, read against a page file that could grow.** See [the shared policy](memory-budgets.md): the budgets now count the page files' room to grow. On the machine it was found on that is 68 GB more (the free space on the page file's volume less 8 GB; `memory_budget` prints it), and what binds is RAM and video memory again. The cost is disk: with other programs holding as much commit as they did that morning, the viewer's video memory now takes the page file past its 4 GB. Video memory is the larger part of the viewer's commit: about 25 minutes into a session the same day it held 29.5 GB of private bytes with 9.4 GB of them in RAM and 19.4 GB of dedicated video memory. Textures keep the largest size they were wanted at for as long as their object is in the scene, so that figure climbs toward the budget over a session; nothing gives them up short of pressure. Where the page file cannot grow the texture budget still comes down for commit, to a floor of 1 GiB.

**Small textures that stayed small.** Three causes, all from the budget being full:

- The cap on the size newly asked for (`texture_detail_cap_`) came down under pressure and went back up only when the texture budget was half empty. A budget held just above what is resident is never half empty, nor is a healthy one in a busy scene, so the cap stayed down until the scene was cleared: leaving and coming back was the only cure. It now goes back up when nothing has been pressed for the hold and a quarter of the budget is free, and the hold starts over at 30 s once the cap has held at 2048.
- A texture in view holding a small image and waiting for room for a larger one was left out of what `trim_textures` makes room for (only a texture with no image counted). It now counts: textures out of view are given up for it, and if there are none the cap comes down.
- That texture kept its request for the larger image whatever the cap came down to, and polled for room every 250 ms. The visibility scan may now ask for less on its behalf, down to what is resident, and an image no larger than the resident one is not uploaded again.

The report could not show the second and third: it counted the image last decoded as held, so a 128-pixel texture with a 2048 image waiting for room read as holding 2048. The scene now records what is resident, and images carry the size of the encoded image they came from (`texture::Image::source_width`), so the report tells a whole image from one that is short.

**Legacy materials.** A region's `RenderMaterials` answers only for materials on its own objects, and every request went to the agent's region. A material on an object across a region border (or on an avatar standing there) came back absent and was recorded as a failure for good. `Session::legacy_material_post` takes the region's handle and keeps an endpoint per region whose capabilities have arrived; a request for a region whose capabilities are still on their way is `not_ready` and retried. `legacy::Assets` batches by region. An id is a hash of the material, so a value from any region serves every user of it; one a region answered without is now `not_found` (it was `unavailable`), and is asked again of another region when an object there uses it. Whether the venue's 23 failures were across a border was not established: the viewer was restarted before they could be traced to their objects.

New capture fields: `ram_commit_growth_bytes` and `texture_budget_bytes`.

## Stranded upgrades, first paint and world mesh priority (2026-11-23)

Reported: a wall's normal map in a small skybox that stayed blurred, and advertising boards at a crowded venue that came very late. The sources compile and the viewer was run at the venue (`tools/spots/warehouse21-boards.json`); there is no test suite. None of the three changes has a before-and-after capture: see the end.

**A texture that kept its 128-pixel image.** The visibility scan's result is not adopted while a texture's image is uploading, so a texture whose first 128-pixel image was on its way to the GPU when the scan asked for 1024 had the larger image asked for by the main thread's path instead, once the upload finished. That path did not mark the texture as refining, and `schedule_texture` passes over a texture that holds an image and is not refining: the larger image arrived and was never looked at. Captures showed it as `short.image_smaller_than_request.128_of_1024` (2 of 7,660 textures in view at the venue). Which textures it took depended on timing, and a texture stayed that way until its object left the scene. The main thread's path now marks the texture, and the upload's completion keeps it refining if anything was asked for since the image was taken (`TextureResource::pending_revision`). Two settled captures at the venue afterwards had no `short` entry (6,731 and 7,380 textures in view).

**First paint.** A texture is asked for at 128 pixels when it arrives, and the scan's first result then replaced that request with the size wanted. The small one was cancelled, or its image dropped unseen, and nothing showed until the large image had been fetched, decoded and compressed. The small request is now kept beside the large one (`TextureResource::first_paint`), ten points ahead of it, and its image is shown as a preview if it comes first. It applies when nothing of the texture is resident and 512 pixels or more are wanted; the player's own textures and sculpt maps are left out.

**World meshes on the textures' scale.** A world mesh asked at `object detail * size / distance * 100` and a texture at `projected_priority` of its size on screen: a 4 m object 40 m away asked at 10 and its texture at about 40. The fetch workers are shared, so a small mesh waited behind nearly every texture in view. `streaming::mesh_priority` puts a world mesh on the textures' scale, ten points ahead. Avatar meshes already used that scale and are unchanged.

**What the venue showed.** With 69 avatars the queue is the fetch workers', not the decoders': 6,000 to 10,000 fetches waited throughout the first 100 seconds after login and the decode queue was empty. In those seconds 2.3 to 2.7 GB came from the network (two logins a few minutes apart, each after the place had loaded in full) and 0.2 to 0.6 GB from the disk cache, which stood at its 2 GiB limit: one visit there is more than the cache holds, so each visit evicts the last. About 10,500 mesh requests (840 MB) were served in the first minute and most textures after them.

**The disk cache's limit.** Now 16 GiB, and a choice in Settings > Graphics (`graphics.asset_cache_gib`, 2 to 64; `streaming::set_asset_cache_limit`); the count of records it may hold rises with it. After one full load at the venue the cache held 5.9 GB in 73,910 records. The login after that, at the same spot: 474 MB from the network and 5.1 GB from the cache in the first 100 seconds (2.3 to 2.7 GB and 0.2 to 0.6 GB before), the fetch queue empty at 60 seconds and 9,285 textures ready at 75 (3,000 to 3,700 at 90 to 100 before). What waits is now the decoders: 1,200 to 2,500 queued through the first minute. Not controlled: the crowd (61 to 77 avatars). The directory is still flat and indexed at the first read.

**Children of a deleted object.** `World::remove` unbound an object's children and left them: the simulator names the object alone, and the reference viewer deletes what is linked to it (`LLViewerObject::markDead`). The attachments of every avatar that left stayed for the session with no parent and so no pose, counted as mesh objects pending: 900 to 2,905 at the venue. They now go with the object, except an avatar seated on it and a child described since the deletion. Five minutes at the venue afterwards, with avatars coming and going: none pending, and the mesh objects counted are the 2,932 ready.

**A preview over a larger image.** A download's 128-pixel preview is no longer uploaded over an image already resident (it was, when a larger image was asked for after the encoded prefix had left memory). Not seen happening before or after; a settled capture on this build has no `short` entry.

**Decoded images on disk.** A compressed scene texture is kept as it decoded: its BC7 levels, its size and the encoded image's, and whether it is opaque or a cutout, in a record of the disk cache beside the encoded ranges (`AssetKind::decoded_texture`, `AssetDiskCache::read_record` and `write_record`), under the size asked for and the sampling. `texture::Assets::load` reads it in place of the encoded image and nothing is decoded or compressed. The base level's RGBA is four times the size of all the BC7 levels and is not kept; it is made again from the blocks on a decode worker (`decode_bc7_block`), so what reads an image on the CPU (the interface's pictures) gets what the GPU shows of it. Left out: the player's own textures and anything 128 pixels or smaller (neither is compressed), server bakes, images recovered from an incomplete download, and everything while a recording is taking whole images. `stored_format` in `texture_assets.cpp` must be raised when what a decode produces changes. One visit to the venue wrote 7,041 records, 4.9 GB. A login there with them, against the one before without, same spot: the decode queue 157 at the start and empty by 30 seconds (1,200 to 2,500 through the first minute), 5,831 textures ready at 30 seconds (1,936) and 7,348 at 45 (3,513), time waiting in the decode queue 2,300 s summed over jobs (130,000). Codec work was 176 s (355): what is still decoded is what is left out above and what the first visit did not ask for. Not controlled: the crowd, and the second capture began a few seconds nearer the login.

**Disk space.** The cache gives way to the volume it is on. Before a write it asks what is free (at most once a second) and counts as its limit what it holds plus what is free beyond 2 GiB; where less than that is free it evicts the difference, oldest first. A write that fails as a full volume or quota all the same is given up, its temporary file removed, and nothing is written for five seconds. The object cache already wrote to a temporary file, checked the flush and renamed, and removes the temporary file when any of that fails. Neither was tried against a full volume.

**Not measured, not done.** The old build was not kept, so there is no comparison of when the boards arrive, and whether the boards are meshes or prims was not established (`object_at` does not say). Scene objects are still taken in the order they arrive rather than nearest first.

## Teleports and region crossings (2026-12-09)

Reported: after a teleport or a region crossing, things on the player's own avatar often did not load, and could load in part (half of a head of hair). Found by reading the code and the logs, not reproduced: the sources compile and the offline replay renders as before, and the changes wait for a check in the viewer.

**A teleport reset the asset service.** `Session` counts a new generation for each teleport, and `AssetStreamer::on_session_event` answered any new generation with `reset_session`: every request came back `context_reset` and every queued or running download was cancelled, the carried avatar's with the rest. It is now a reset only for a login or the end of a session. For a teleport (`AssetStreamer::teleported`) requests stay good. The world lets go of what it no longer wants as it is cleared, and a pending download with no interest left is dropped where it waits (`Cache::release`), as before. What the player's avatar wears is wanted again as soon as the avatar is put back (`World::carry_in`), so each cache keeps an interest of its own in every request wanted at `self_priority` (`Cache::hold`, 30 seconds, the time the world gives a carried avatar): those downloads go on through the gap.

**An aborted fetch was a final failure.** At a teleport the session stops every download in flight (`asset_stop_`), and they return `HttpError::cancelled`; a download shared through the disk cache (`AssetDiskCache::fetch_impl`) hands that result to every request waiting on it. `transient()` did not count `cancelled`, so the result was published as a failure never tried again. The only assets asked for on both sides of a teleport are the player's own, which is why only that avatar showed it. `cancelled` is now transient: a request's own stop is looked at before the result is (`fetch_retry`, `Cache::valid`), so what reaches `transient()` is always someone else's stop.

**New capabilities did not ask again.** `authorization_changed` (new capabilities, or another region's) made only a denied asset retryable. A fetch that failed because the capability was not there yet waited out its five seconds to five minutes. It now asks again at once for a denial, for a fetch the capability was missing for, and for anything already waiting to be tried again, and starts their wait from five seconds. `WorldScene::update` reschedules the same set when `context_revision` changes.

**Bake sources went with the teleport.** A `BakedTextureSource` carried the session generation, and `Session::baked_texture_range` refused one from another generation. A bake asked for before a teleport was refused after it for as long as it was retried. Sources now carry a count of logins (`Session::login_serial_`).

**Attachment materials asked of a region that does not exist.** A carried avatar's attachments stand in `World::carried_region` (handle 1) until the region arrived in sends them. Their legacy materials (normal and specular maps, and the alpha mode of the face) were requested from that region, for which the session has no capability: `not_ready`, for ever, and the request stayed with region 1 after the attachment was sent again, because `attach_legacy` asked elsewhere only for `not_found`. Without its material a face keeps the default alpha mode (`material::resolve_surface`): one whose material says opaque, alpha mask or emissive mask drew as blended, see-through wherever its texture's alpha channel is low. `attach_legacy` now asks the agent's region for a carried object, and asks again where the object is when the earlier request got nothing (not found, no capability, or a request from before a reset). `legacy::Assets::reset` keeps materials that have arrived: a material's id is made from its content and the region is only where to ask, so the avatar has them on the far side of a teleport or a crossing without asking at all.

**Requests that were never made again.** `legacy::Assets::reset` runs at every region change, and a legacy material still on its way then stayed `context_reset` in `WorldScene` for good. Scene textures, PBR and legacy materials, sky and particle textures, the local bake composites (`layer_composites.cpp`, where a lost request counted as a failed layer and the bake was made without it) and avatar meshes now make the request again on `context_reset`. For avatar meshes a cancelled request used to be taken for a failed mesh: a lower LOD moved up one and LOD 3, where the player's avatar always is, was left with nothing.

**Worn linksets sent again prim by prim.** Not an asset fault, but the same symptom. After a teleport or a crossing the new region sends each worn prim again. Between a linkset's root and another of its prims, that prim still names its root as it was in the region left (or the carried one), `World::described_parent` gives it no parent, and it was left out of the avatar: hair of several prims showed in part until the rest came, which in a busy region is not soon. The reference viewer keeps what the avatar wears until each piece is replaced (`LLViewerObject::setRegion` takes the children along). `AvatarExchange::add_loose` now keeps such a prim worn, presented under the local id its parent has now, unless that local id is already in use by another attachment.

**Mesh failures are logged.** `Asset failed: mesh <id>: <reason>, LOD n`, as textures and PBR materials already were (`streaming::log_failure`). Before, a mesh that failed left no record.

**Not done, not checked.** A prim sent again before its linkset's root is hidden until the root comes (`World::bind` waits for the parent). Carried and adopted objects the region never sends again are still dropped after 30 seconds. No capture or viewer run stands behind any of this yet.

## Texture records refused under commit pressure (2026-12-13)

Reported at Templemore City with 25 avatars: avatars' textures stopped arriving and their faces stayed untextured, with nothing pending anywhere (no fetch or decode queued, no texture in view short of what it wanted, no avatar held). Found in the running viewer. The record limit below was checked at the same spot after a restart: 25,234 texture records with none refused, and the capture's `avatar.opaque.untextured` (1,433) and `world.opaque.untextured` (7,460) both gone. That restart is what showed the faults under "A full budget"; their changes compile and the offline replay renders as before, and they wait for a check in the viewer.

**What was refused.** `WorldScene` kept a record for at most `metadata_memory_.limit()/4096` textures, a share of the world RAM pool, and `attach_texture` refused a new one above that. A refused texture has no `TextureResource`: nothing is requested, nothing waits for room, the floor image (64 pixels over a full budget) does not apply because there is nothing to show it for, and the object sits in `texture_waiting_objects_` asking again every frame. The capture counted it only as `avatar.opaque.untextured` (1,433 faces, against 1,161 with a texture).

**Why the count fell.** The RAM allowance follows free commit ([memory budgets](memory-budgets.md)). The page file was on a volume with 11.5 GB free, so it could grow by 3.5 GB; the system stood at 65.4 of 69.7 GB committed with 23 GB of RAM free. The allowance was 6.8 GB (22.8 with commit to spare), the world pool 2/64 of that, shared by five owners: 42 MB, 10,400 textures. The scene held 14,335 ready, admitted earlier in the session while the limit was above them. Video memory is charged to commit, so loading textures is itself what brought the limit down under them. Whatever arrives last goes without, and that is avatars.

**Now.** The count is `WorldScene::record_ceiling`, 262,144, for textures, PBR materials and legacy materials each, and 524,288 for the avatar dependency graph (`avatar::AssetInterests`), which had the same rule at / 1024. They bound a scene gone wrong and do not move with memory. A texture's cost is still bounded where it was: by the texture budget, through `trim_textures`.

**Seeing it.** The agent's `metrics` reports `scene_textures`: the scene's records, how many are pending, and `refused_objects`, `refused_material_objects` and `refused_legacy_objects`. The Asset streaming window's rows are the decoded cache's (2,299 textures there, of the scene's 14,335) and showed nothing wrong.

**A full budget.** With every texture given its record the scene wanted more than the texture budget holds (17.2 GiB: four fifths of the 29.3 GiB the adapter offered, less the 6.2 GiB that is not textures; 38 avatars, 17,600 textures in view, 5,000 of them wanted at 2048). Three faults that the record limit had been hiding:

- *Asked for again on every scan.* A texture stepped down for room, or shown at its floor, grows only in view and into room to spare, and the scan's result is not adopted for it until then. The scan asked for its larger image all the same, each pass, and the request was let go with the result. Twenty seconds at the spot: 19,051 fetch jobs and 19,035 decode jobs completed against 64 network requests, 136 disk-cache hits and 1,259 codec decodes, the count of ready textures unchanged, 244 MB/s read from the disk, eight decoders busy and 1,000 to 1,600 fetches queued without end. The requester was not traced: this is read off those counters and the code. `update_texture_visibility` now lists such a texture as blocked (it may ask for less, not more) until it is in view with room to spare.
- *What came last stayed at its floor.* Such a texture asks for nothing, so `trim_textures` counted nothing for it: nothing out of view was given up, nothing pressed, and the cap stayed at 2048 with 1,187 textures in view at 64 pixels beside 757 at 2048. And had the cap come down it would have made no room, because it held only for what was asked from then on. Now a texture waiting in view counts as needing the room it may grow into: textures out of view are stepped down for it, and with none left the cap comes down. The cap holds for what is resident in view too: an image above it is stepped down to it, the least important first and only while room is needed, and is never given up for it. This is the old viewer's rule (its bias takes resolution off everything in view under pressure) in the cap's whole steps.
- *Let go in the frame.* The scan's result held those 1,200 requests, and the application thread let the result go when it had taken what it wanted: 1,200 leases released at once, each taking the texture cache's lock against the decoders and cancelling a queued job. That was a frame of 52 to 58 ms on every scan, twice a second (`texture_visibility_ms` 38 to 45 ms against 1.0, capture `20261213-210630-600-9888-0`). The scene now hands a spent result back to the scan's worker, which lets it go (`SceneStreaming::retire`); what was adopted is shared with the scene's record and costs nothing to drop.

Captures and `metrics` count a texture in view that waits this way as `short.stepped_for_room` (it was among `short.awaiting_request`). `metrics` also gives `scene_textures.in_view`, the capture's `texture_detail` read live, with `evictions` and `step_downs`.

**Not done.** The Asset streaming window does not show the scene's own counts. The disk cache leaves its volume 2 GiB free and the page file is counted as able to grow into what is free beyond 8 GB, so a cache on the page file's volume can take the room the page file was counted on having.

## Loading with memory short, and one state for a texture (2026-12-19)

Reported with other programs holding most of the machine: assets loaded very slowly with two or three of the sixteen fetch workers busy, the Failed assets list filled with `Textures · Capacity (retryable) · Size of tile data exceeds system limits`, and the player's own avatar stood untextured with 19.5 of 31.5 GB of video memory in use. The machine: 63.7 GB of RAM with 1.8 GB available, 104 of 105.9 GB committed, and its page file on a volume with 2 GB free, so it could not grow. Both changes below are built. Checked offline: the replay's capture is the same as the build before them (no channel more than 8 of 255 apart), also in an adaptive session under `--vram-limit 1 --ram-limit 2`, and the lighting test scene's one colour texture loads through the new record and draws. Neither has a texture to fetch or decode, so fetching, decoding, pressure, stepping down and giving up are not exercised; nothing is seen in the viewer or measured. (A `--vram-limit` below what the viewer holds apart from the scene, about 2.2 GB at 3440 × 1417 with frame generation, is no test of this: the mesh budget is zero from its first sample and what draws is whatever arrived before it. The build before these changes gave three different pictures of the lighting scene that way.)

**Why loading stopped.** The RAM allowance follows what is free ([memory budgets](memory-budgets.md)). With 1.8 GB free, the pools that are a sixteenth of it came to roughly 70 to 100 MB each (worked out from the rule and the machine's numbers, not read from the running viewer). Two of those were gates on work, not caches:

- *Fetches.* Each fetch reserved its kind's largest payload against the pipeline pool before a byte arrived: 16 MiB for a texture, 9 MiB for a mesh. A pool that size holds four to six such reservations, less what waits to decode. The reservation bounded nothing real: a texture's first range is 32 KiB to 1 MiB.
- *Decodes.* OpenJPEG's allocator refused any block that took the codec pool, shared by eight decoders, over its limit. OpenJPEG reports a refused tile buffer as "Size of tile data exceeds system limits" (`tcd.c`), the decoder passed that on as a capacity failure, and the cache tried the same size again every five seconds. The player's own textures were asked for at 2048 only, with no small image first, so they were the ones that never arrived.

The texture budget also follows commit, because video memory is charged to it, which is why a third of the card stood unused. That part is as intended and gives smaller textures, not missing ones.

**Fetches and decodes now.** A fetch reserves nothing. The pipeline's reserved bytes are payloads that have arrived and wait to decode, at their real size, and fetching pauses only while that backlog is over the pool's allowance (64 MiB at least); the queue is bounded at 262,144 jobs. The codec allocator refuses only when the system does. In its place decodes are admitted: before it decodes, an image reserves an estimate of its scratch (width × height × channels × 8 at the resolution decoded, plus its encoded bytes) against the codec pool (256 MiB at least), in the order they came, and one decode alone is always admitted whatever its size. The rest wait, cancellably. With memory short fewer decode at once; none fails for it.

**One state for a texture.** The scene kept, for each texture, which request it held, which size it had asked for, which was resident and which was uploading, each with flags of its own (refining, preview, stepped, evicted, residency_full, and a first-paint request beside the real one), and the visibility scan made requests of its own, one per size, for the scene to adopt or let go. Pressure was three mechanisms: `trim_textures` giving textures up or stepping them, a cap on the size newly asked for, and a floor image. Most of the faults recorded above between 2026-11-14 and 2026-12-13 are two of those disagreeing. They are replaced by the old viewer's model, which has one of each:

- *Held and wanted.* A `TextureResource` has `held`, the largest side of the image on the GPU, and `wanted`, what the scan asks of it by its size on screen. The scan (`SceneStreaming`) measures and asks for nothing.
- *One request.* A texture has at most one request out, for one size, and lets it go when its image is uploaded (`WorldScene::service_texture`). In an adaptive session every texture starts with a 128-pixel first image, the player's own included, a step ahead in priority; then it asks for what it should hold. A request that fails for want of memory is asked again one size down at once, and at full size half a minute later.
- *One pressure.* `texture_pressure_` (0 to 6) is the only thing that lowers resolution. What a texture should hold is `wanted` less the levels pressure takes off (`texture_goal`): out of view for two seconds or more, a level for each point of pressure begun; in view, nothing for the first point and then a level a point, what matters most on screen a full point later than what matters least; the player's own, nothing. It rises by a quarter of a point a second while something in view wants a larger image and has no room for it, faster the further the budget is over, and fastest while the player's own waits. It falls by a tenth of a point a second once an eighth of the budget is free and it has held for ten seconds, a wait that doubles, up to a minute, each time it has to rise again after falling (`press_textures`).
- *Stepping, not dropping.* A texture a level or more above what it should hold is stepped down in place on the GPU (`Renderer::step_down_texture`), sixteen a frame, never below 64 pixels, and only under pressure: zooming out gives nothing up. A texture that wants a larger image with no room for it does not ask; it presses. An image that arrives with no room after all is shown at the largest of its own levels that fits.
- *Last resort.* With pressure at its ceiling and the budget still over (a scene whose 64 KiB floors alone do not fit), textures out of view are given up whole, the longest out first. Nothing in view is given up.

The texture batch a frame is 256 within the same 2 ms (it was 64): asking for an image costs little, and the time bounds the uploads.

Not copied from the old viewer: a texture whose decode or allocation fails there is marked missing for the session, or held at the size it has. Still different here: a request is for one size (the cache's key), so growing is a new request, which reuses the encoded bytes already fetched ("Partial texture downloads"); and a decoded image stays in the decoded cache after its upload, where the old viewer frees it.

**Seeing it.** `texture_detail` in captures and `scene_textures.in_view` in `metrics` give `pressure_x100` in place of `detail_cap`, and split the textures in view held below what the scan wants into `whole_image`, `short.pressure` (pressure has them there), `short.limited` (a larger size could not be had and is being waited out), `short.no_room`, `short.request_failed`, `short.awaiting_request` and `short.idle.*`, which none of these explains and is a fault to look for. `short.stepped_for_room` and `short.image_smaller_than_request.*` are gone. `step_downs` and `evictions` count as before.

**To check in the viewer.** With memory short: fetch workers all busy, no capacity failures listed, the avatar textured within seconds of arriving. In a crowd over the texture budget: `pressure_x100` settling, `short.no_room` and `short.idle.*` near zero, `step_downs` no longer rising once it has settled, and frame time on the application thread while a region loads. The decoded cache's own refusal of an image it cannot hold (`Cache::publish`) is unchanged; the scene now answers it by asking one size down.
