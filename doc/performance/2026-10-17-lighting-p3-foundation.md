# P3 ownership foundation milestone — 2026-10-17

Status: ownership milestone validated, uncommitted; P3 remains in progress. Worktree `E:/BoxxyViewer-Lighting`, branch `codex/lighting`. Separate reviewer remains paused; this is self-review.

## Change and boundary

Projector slots use a vector and count-independent owner/pending-owner queries. Handoff policy first retires every expired owner, then assigns vacant slots in nomination order without duplicating retained/fading owners. Replacement invalidates captured content. Nomination, retirement, removal, valid-slot iteration and diagnostics follow the container. Index guards protect validity and publication.

The explicit receiver routing capacity remains two. No count control, allocation change, camera-ID expansion, shader change or higher rendered count is exposed in this milestone. Native coverage at counts 0–8 validates policy generality, not eight-light rendering. Variable allocation/camera capacity and opaque/other receiver routing are the next P3 work.

The camera audit covers NUM_CAMERAS-sized visibility/occlusion state in llvieweroctree, llspatialpartition and llvocache. Focused skin/hair captures currently reuse CAMERA_SPOT_SHADOW0-based IDs; a future expansion must isolate these from projector and water IDs and account for per-object storage growth.

Diagnostics expose slot capacity and receiver routing capacity. Slot events now read dimensions from the active target, fixing legacy-target zero dimensions on the array backend.

## Milestone validation

Per the user's lighter testing cadence, validation was grouped at the completed ownership milestone:

- `python scripts/tests/test_no_shadow.py`: production nomination/ownership at 0–8 slots, duplicate suppression, retained-owner reordering, shrink/grow, retirement and invalid-index checks; existing eligibility, removal, strict content validity, probe exclusions and 30/60/144 Hz fade coverage pass.
- `python scripts/tests/test_viewer_mcp_cpu.py`: diagnostic/CPU/replay regression checks pass with vector-backed slots and active-target dimensions.
- Release build passes: [build log](../../output/p3-foundation-build.log).
- Two short MCP captures pass, with no desktop input. No broad shader/GPU matrix was rerun because shader/storage behavior was unchanged.

Executable: `E:/BoxxyViewer-Lighting/build-vc170-64/newview/Release/secondlife-bin.exe`.
SHA-256: `e7c8ce53265ed6f11158bf2e04d7691a254af74ea1530a18abee140a41ffaa6f`.

## Live smoke setup and results

The viewer was closed when the initial MCP state-save was attempted. The new Release build was launched through the lighting MCP and logged in with the remembered account. Original camera/settings/environment were saved before changing the environment. Scene: the user's skybox, startup camera, 3440×1369, RTX 5090, GL-debug enabled. Fixed Midday (`Deterministic Midday 2`) is verified at the start and end of both captures. No camera or FPS-cap change was made.

| Capture | Warmup / samples | Sampleable owners | Mean GPU frame ms | Mean frame interval ms |
|---|---:|---:|---:|---:|
| Normal | 180 / 90 | 2 throughout | 9.382 | 10.032 |
| Local lights disabled | 30 / 30 | 0 throughout | 6.755 | 9.062 |

All 120 frames have zero receiver-admission misses, unique owners, valid current-frame/resource content when sampleable, and unchanged slot snapshots after auxiliary views. All 120 auxiliary views reuse main depth without rendering projectors. All 180 detailed slot events report the active array dimensions correctly. No GL correctness errors or watchdog expiry were found.

These are functional smoke tests, not performance comparisons or image-parity evidence. Login asset streaming is visible around the avatar in the screenshot; stationary room/shadows were inspected. Broader image/driver coverage remains the P2 baseline, and full variable-count validation waits for P3 routing.

[Validation summary](../../output/lighting-p3-foundation-2026-10-17/validation.json), [normal capture](../../output/lighting-p3-foundation-2026-10-17/baseline.json), [disabled capture](../../output/lighting-p3-foundation-2026-10-17/disabled.json), [screenshot reference](../../output/lighting-p3-foundation-2026-10-17/image.json), [GL diagnostics](../../output/lighting-p3-foundation-2026-10-17/gl-errors.json). Capture wrappers link the raw reports with build, camera, settings, timing samples and sky metadata. GPU scopes are inclusive and must not be added together.

All 154 exported graphics values match their pre-test snapshot; Shared Environment is restored, there is no local override, the camera is unlocked, and its position is unchanged. The updated viewer remains running. The normal checkout was not changed.
