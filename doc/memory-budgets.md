# Runtime memory budgets

Date: 2026-11-06

Prism's runtime cache allowances now follow available physical RAM, Windows commit headroom and DXGI's local-video-memory budget. The former fixed cache ceilings are not machine requirements. Parser validation, bounded execution and capture-file limits remain separate from cache policy.

## Shared CPU policy

`src/memory_budget.{h,cpp}` samples `GlobalMemoryStatusEx` at most once per second. The shared allowance is:

`min(total physical RAM / 3, (min(available physical RAM, commit headroom) + managed CPU bytes) / 2)`

Commit headroom is the commit Windows reports as available plus what the page files can still grow by (2026-11-15). Windows reports commit against its limit as it stands, RAM plus the page files at their present size, and raises that limit by growing a page file when it is reached. On the default settings the page file starts small (4 GB on the 64 GB machine this was found on) and may reach three times RAM, an eighth of its volume at most. Read against the 4 GB, a venue left the viewer 5.7 GB of commit with 20 GB of RAM and 25 GB of video memory free, and every budget shrank to protect a limit that would have moved. `memory::page_file_growth` works the growth out from the configured page files (`PagingFiles` in the registry: a configured maximum, or Windows' own rule) and each volume's free space less 8 GB, read every ten seconds. A page file of fixed size, or a full disk, gives no growth and the limit is then real. A page file that grows takes that much disk; it shrinks again at the next restart.

Crediting allocations owned by the managed caches prevents filling a cache from reducing its own target. Both RAM and commit pressure can shrink the allowance. Shrinkage applies at the next sample; growth requires a change of at least 1/32 of the previous allowance to avoid oscillation. No multi-gigabyte allocation is made merely because a budget increases.

The allowance is divided in 64 shares: decoded mesh 16, decoded texture 20, encoded texture 8, animations 4, materials 1, legacy materials 1, fetch/decode reservations 4, native decoder scratch 4, uploads 2, world metadata/geometry 2, UI 1, recording queue 1. Multiple owners of the same pool divide that pool rather than each claiming it in full. These are initial policy weights, not absolute byte ceilings; changing them has one implementation point.

For example, 8 GiB physical RAM with 4 GiB available gives a 2 GiB shared allowance before accounting for owned cache bytes. With 128 GiB physical and 64 GiB available it gives 32 GiB. The mesh pool in the latter case is 8 GiB, rather than stopping at the former 1 GiB cap.

This is a cache/admission policy, not a hard cap on total process memory. Driver allocations, active immutable scene snapshots, temporary C++ allocations and some external libraries are not fully accounted. Shared payload references are deliberately not credited twice. Metadata accounting is approximate; measured available RAM provides a second constraint. Pinned data and submitted GPU work may temporarily exceed a reduced target until their owners release them or their fences complete.

## Converted limits

| Owner | Current policy |
| --- | --- |
| Typed mesh, texture, animation and PBR caches | RAM pool bytes; entry/interest admission scales with the pool. Ordered LRU eviction skips in-flight results and retained immutable snapshots. |
| Encoded textures | Separate RAM pool and ordered LRU; a valid payload may still decode when it cannot be retained in this cache. |
| Legacy material cache | RAM pool entry/interest allowance with idle trimming. |
| Shared fetch/decode pipeline | The RAM pool bounds payloads fetched and waiting to decode (64 MiB at least). A fetch reserves nothing, so how many run does not follow free RAM (2026-12-19). Already reserved decode work can drain after a shrink; new fetches wait for the backlog. |
| OpenJPEG scratch | One RAM pool (256 MiB at least) that admits decodes by estimated size, in order, one alone whatever its size. Allocations are refused only when the system refuses them (2026-12-19). |
| Renderer upload queues and upload worker | RAM pool admission replaces the former 32/64/96 MiB ceilings. Graphics and copy command-list upload pools report owned bytes. Worker concurrency remains bounded. |
| World procedural-geometry cache, sculpt input and render-output mailbox | RAM pool limits and a soft geometry-production watermark. Lifecycle publications can drain after a shrink; count limits still detect a stalled consumer. |
| World texture/material metadata and avatar dependency graph | Fixed ceilings (262,144 texture, PBR and legacy records each; 524,288 avatar dependencies), not a share of the pool: see below. Their bytes are still reported to the world pool. |
| Avatar command history | RAM pool byte allowance; ordered-history count guard remains. Exhaustion still reports a failed publication rather than silently dropping commands. |
| UI geometry, reuse pool, images and frame uploads | RAM pool allowances replace the former 16/4/32/8 MiB limits. Existing resources remain owned until released. |
| Recording writer | RAM pool queue allowance; output-file bounds are independent. |

A count of records is not a cache (2026-12-13). The scene's texture records were admitted against the world pool's share (its limit / 4096 each; PBR and legacy materials / 2048, avatar dependencies / 1024), and the pool follows free commit. A cache that shrinks gives up what it can decode again; a record that is refused is a texture never asked for, and its faces draw without it for as long as the object stays. On a machine whose page file could not grow (11.5 GB free on its volume) the allowance was 6.8 GB of a possible 22.8, the scene's share 42 MB, and the count 10,400 in a scene of 14,300: see [asset streaming](asset-streaming.md#texture-records-refused-under-commit-pressure-2026-12-13). On an 8 GB machine the same arithmetic gives about 3,000. What bounds a texture's cost is the texture budget; the record is a few hundred bytes.

Asset runtime maintenance trims idle caches once per second, including when the viewer is offline. Capacity pressure remains retryable. CPU request handles, immutable snapshots, generation invalidation and cancellation retain their existing semantics. Explicit small budgets are available to deterministic regression fixtures.

Nonvolatile buffer uploads use at most 1 MiB per write and command lists allocate reusable 1 MiB upload chunks. This prevents gradually growing avatar palettes from retaining a separate whole-buffer allocation for every previous size. Volatile constant-buffer writes remain atomic. Every five seconds, completed graphics/copy slots may recreate their command lists to release oversized pools. Retention targets twice the recent slot demand, constrained by its upload allowance, with a 4 MiB minimum per slot. Outstanding GPU work always completes first; a busy scene may exceed a reduced target until then. Copy slots also trim while idle. This is reuse/retirement policy, not a hard cap on instantaneous upload requirements.

The renderer's material-binding cache shares the material RAM pool. It budgets an estimated 1 KiB per binding for CPU metadata and descriptor overhead; texture allocations are accounted separately. Its entry allowance follows the account's current share, with a one-entry minimum. Shrinking the allowance or adding a binding at capacity evicts least recently used entries individually. Texture retirement removes only bindings referencing that generation. In-flight command lists retain their own binding references, so eviction never frees a submitted draw's resources prematurely. The estimate is not an exact driver allocation measurement, and retained in-flight references can temporarily exceed the cache allowance.

## GPU policy

Textures use the sampled DXGI budget minus 20% headroom and measured non-texture usage. Video memory is charged to commit, so the texture budget also grows only into half of the commit headroom above a 6 GB reserve and comes down by the shortfall below it, to no less than 1 GiB: without that floor the shortfall came off what was held again every second for as long as other programs kept commit short, and a crowd's textures were all given up and asked for again. Meshes use up to one quarter of the sampled budget, also constrained by other usage/headroom. Index-page backing follows one quarter of the mesh allowance. Spare mesh LOD retention follows available VRAM and yields under pressure. Growth hysteresis is proportional rather than a fixed 64 MiB increment.

Resource slot admission follows VRAM at one slot per 64 KiB, up to the renderer's descriptor-table bound. With the current three-frame, two-view tables that bound is 41,666 slots per resource kind; it is derived from D3D12's one-million-descriptor bound with half reserved for other bindings. It is not an unlimited texture count. The normal live renderer requests automatic capacity; explicit slot limits are reserved for deterministic fixtures. Slot indices remain stable when budgets shrink; byte admission and retirement enforce pressure. The indirect tables reserve descriptor address space, not texture payloads.

Retirement allowances scale with the corresponding GPU pool and always permit at least one resource to retire, including at a zero target. Submitted work remains protected by fences. The renderer checks GPU admission before polling an evicted CPU texture, preventing repeated decoding while GPU capacity is unavailable.

## Retained bounds and their purpose

The audit covers first-party `src` cache, queue and size limits. Fixed limits below remain intentionally; they are not all protocol-imposed limits.

- **Untrusted input and decompression:** mesh compressed/inflated blocks, skin data and per-mesh geometry; texture encoded bytes, dimensions and channel counts; animation bytes/key counts; LLSD/XML/glTF containers, nodes, nesting and strings; HTTP bodies/ranges. These are format checks or conservative parser guards. They bound work before a resource is known to be valid and must not grow merely because a machine has more RAM.
- **Packaged/local input:** avatar definition/system-mesh files, font/image/audio files and UI hot-reload scanning. These protect the content-loading paths; they do not cap accumulated world assets.
- **World and per-frame work:** 131,072 world objects (raised from 32,768 on 2026-11-15, when a region of about 38,500 objects ended the session at the limit), 4,096 pending unknown-object records, 262,144 tombstones; bounded world input/output queues; 1,024 components/motions per avatar; 4,096 avatar command records; indirect draw/material tables, skin matrices, HUD faces, lights/probes, occlusion work and IK iterations. The 65,536-record indirect table falls back to direct rendering when full; it no longer caps prepared world faces or disables occlusion. Other bounds constrain correctness, stale-state tracking and frame latency and require their own scaling design if real scenes approach them.
- **Disk and diagnostics:** the persistent disk cache defaults to 2 GiB; recorded bundles to 8 GiB/16,384 entries; replay files to 64 MiB/65,536 records; bounded failed-asset samples and frame-statistics rings. These limit storage, replay input or observation windows, not resident scene-cache RAM. More RAM does not automatically authorize larger disk use.
- **Batch sizes and scheduling:** HTTP chunk sizes, per-frame index copies, thread/concurrency counts and subscriber wake-hint queues bound work/latency. Hint overflow triggers a rescan; it is not an asset failure.

These retained limits are explicit follow-up candidates when evidence calls for expansion. Removing validation or enlarging every work queue would not solve cache pressure.

## Diagnostics and acceptance

Existing live/replay JSON diagnostics now include available physical RAM, available commit, approximate managed bytes, the shared allowance and mesh/texture pool allowances. GPU pool and OS usage/budget counters remain available alongside them.

`memory_budget` tests model small/large hosts, physical and commit pressure, shared owners, arithmetic overflow, pinned snapshots, cache eviction/recovery and shrinking below in-flight reservations. Asset and graphics suites additionally exercise incremental loading, resource retirement, descriptor indices above the former 4,096-slot ceiling, reconnect/reset and blocked texture admission.

Final build/test results are recorded in `doc/m6/implementation.md`. Live crowd convergence still requires a later venue session; offline tests do not establish that acceptance or a performance advantage over another viewer.
