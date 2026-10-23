# P3 opaque packed-pair routing — 2026-10-17

Status: bounded opaque-routing foundation validated with Release/native/GPU/live checks. Uncommitted, P3 remains in progress.

## Change and tradeoff

Pair zero keeps the established deferredLight R/G directional/AO and B/A projector contract. Additional active pairs resolve into RGBA16F images owned by the current main/auxiliary/hero render-target pack. Captured projection/view matrices are remapped into the resolve's two matrix slots; raw and comparison depth-array accesses use the matching layer base. Projector-only resolves leave R/G neutral and skip directional/AO evaluation. Receiver-plane preparation stays before divergent shadow branches.

The separable visibility filter is now one shared function with explicit source and scratch targets. Extra pairs filter through screen scratch before opaque lighting/MRT outputs are populated, retaining their filtered images until consumption. Both volume and fullscreen spotlights bind a source and local B/A channel for each light, including unshadowed/return-to-base transitions. Missing/unready pairs disable the shadow index. An incomplete base target binds the existing white fallback. Allocation checks the existing render-target bookkeeping limit with an overflow-safe 8-byte/texel candidate estimate and replacement targets; failures retain storage but leave it unready for sampling and emit a bounded warning. Inactive pairs cannot expose prior-view contents.

This is the minimal packed-pair reference, not a measured final performance choice. At two projectors there are no extra images or passes. At N slots, each participating view retains ceil(N/2)-1 extra images at 8 bytes/pixel, resolving/filtering only active pairs. Per-light reusable scratch would bound image memory but require state-safe resolve/filter/consume interleaving and more resolves. Matched quality/cost comparisons at 4/8 lights remain open before P3 acceptance.

## Focused milestone checks

- `test_opaque_shadow_routing.py`: actual production binding through eight slots, arbitrary source order, missing/unready pair, unshadowed fallback and incomplete base target.
- `test_opaque_shadow_pairs.py`: actual production scheduling with fake targets/GL, 0-8 slots, odd final mask, inactive invalidation, resize allocation/peak-memory failure and retry, cleanup dispatch and auxiliary resource isolation. Numeric matrix operations are not validated by this stub fixture.
- `test_pcss_gpu.py`: 1,144 production-shader GPU cases, including added array-pair offsets through eight layers, raw/comparison isolation and GLSL 330/430 PCF/PCSS parity.
- `test_projector_cleanup_gpu.py`: 16 production cleanup-to-spotlight cases across both variants and legacy/PBR receivers, plus six production resolve-mode cases verifying neutral R/G and preserved B/A through combined/projector-only/combined transitions.
- Release build passed: [final log](../../output/p3-opaque-final-build.log). Executable SHA-256: `4dc2128f15814127a10adc770fac26ecbc9614031a40dc07a746f1cb0eaef29d`.

## Live setup

MCP only, GL-debug Release, RTX 5090. The viewer was initially closed, so MCP launched the previous validated build for a baseline and quit/restored it before building. Baseline executable SHA-256: `6104f2e5aa5dfdd69132a3c44f2f4a49da6dde63fee5d89d02580dd36f1d8899`.

User skybox in Brianconnais; global camera (289292.793, 278771.823, 1367.813), forward (-0.00885,-0.97598,-0.21767), FOV 60 degrees, viewport 3440x1369. No camera changes or locking. Fixed `Deterministic Midday 2`, verified in raw capture metadata. Baseline: 120 warmup/60 samples. Settings: shadow detail 2, resolution scale 1, PCSS enabled/quality 0/cleanup 3, local count 4096, alpha projectors and SSS enabled, ground fog enabled, volume fog and focused hair disabled.

[Baseline raw capture](../../.logs/viewer-mcp/20261018T040828Z-profile-5c1d5dd5.json), [baseline screenshot](../../.logs/viewer-mcp/20261018T040828Z-opaque-baseline-0cce4669.png). Final live results follow below.

## Limits and next work

Live capacity is still 0-2. Synthetic eight-layer and isolated scheduler tests do not establish four/eight simultaneous in-world shadows. Remaining work includes global camera/matrix capacity, alpha/glTF/fog routing, legacy-backend ceiling handling, generalized debug, persistent preferences and integrated 4/8-light comparisons. Base-pair PCSS debug remains unchanged. No broad unrelated GPU suite, additional driver/device test or focused-hair live test was run. Short debug captures are functional smoke only; GPU scopes are inclusive and must not be summed. No FPS or visual-parity claim is made. Self-review only; separate reviewer remains paused.

The existing global color-target counter still uses legacy 4-byte/texel estimates for some formats. The new guard prevents bookkeeping overflow; it is not a complete VRAM budget. Format-aware total accounting remains a concrete P4 budget dependency.


## Live results and restoration

The shared shader change required a cold compile. MCP launch timed out at 60 seconds while compilation continued; the existing process completed all programs and was reconnected without a second launch. The [273-program resource audit](../../.logs/viewer-mcp/20261018T041941Z-shader-resources-909e825e.json) passed with no errors.

The new-build camera retained the same direction, FOV and viewport, but login settling raised its Z from 1367.813 to 1367.921. Avatar streaming also differed. These captures are functional smoke, not a matched visual/performance comparison. Warmup: 120/60 samples for the first new-build capture; 45/30 for each transition.

| Capture | Samples | Sampleable slots | Mean frame interval ms | Mean GPU frame ms | Raw artifact |
|---|---:|---:|---:|---:|---|
| opaque-baseline | 60 | 2 | 8.529 | 8.303 | [raw](../../.logs/viewer-mcp/20261018T040828Z-profile-5c1d5dd5.json) |
| opaque-two | 60 | 2 | 12.466 | 9.872 | [raw](../../.logs/viewer-mcp/20261018T041943Z-profile-2318c039.json) |
| opaque-one | 30 | 1 | 10.792 | 9.357 | [raw](../../.logs/viewer-mcp/20261018T041946Z-profile-fb15699d.json) |
| opaque-zero | 30 | 0 | 9.697 | 8.675 | [raw](../../.logs/viewer-mcp/20261018T041948Z-profile-8113c3ef.json) |
| opaque-cleanup-off | 30 | 2 | 10.087 | 9.631 | [raw](../../.logs/viewer-mcp/20261018T041949Z-profile-118e20e9.json) |
| opaque-shadow-off | 30 | 0 | 8.361 | 6.612 | [raw](../../.logs/viewer-mcp/20261018T042002Z-profile-a4a3609c.json) |

All 180 new-build frames (plus 60 baseline frames) have expected sampleable-owner counts, zero receiver-admission misses, identical slot snapshots before/after auxiliary views, and no auxiliary projector renders. Budgets 2/1/0, PCSS cleanup off and shadow-detail zero pass. Fixed Midday is verified in raw metadata throughout. The bounded log scan found no GL-error/watchdog indicators. [Analysis](../../output/lighting-p3-foundation-2026-10-17/opaque-analysis.json), [log check](../../output/lighting-p3-foundation-2026-10-17/opaque-log-check.json), [new-build screenshot](../../.logs/viewer-mcp/20261018T041943Z-opaque-routing-3df767f9.png).

Room images show no obvious corruption; the loading/avatar and camera differences preclude strict image parity. The higher new-build smoke timings cannot establish a regression or improvement; warmed matched comparisons remain open. Synthetic PCF/PCSS and cleanup tests provide the controlled shader-quality evidence for this milestone.

All 155 exported settings and the new session's full pre-test camera snapshot match after restoration. Shared Environment/no local override is restored. The final Release viewer remains running. No normal-checkout changes were made.
