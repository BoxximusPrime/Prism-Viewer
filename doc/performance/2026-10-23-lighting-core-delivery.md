# Core projector-shadow delivery — 2026-10-23

## Result and scope

Core ordinary variable-projector shadow implementation is complete in the lighting worktree, uncommitted, with offline verification. Count-scaled quality and saved controls close the remaining core allocation/preferences work. This is not full release certification: the user prohibited launching the viewer this sprint. Live appearance/performance of the new defaults, actual preferences interaction/restart, and other GPU/driver coverage remain release follow-ups. Historical live evidence is not relabeled as validation of this binary.

The complete core includes P1 receiver selection/fades, P2 array storage/fallback, P3 0–8 routing and controls, and P4a count/quality/memory policy. Caching remains parked/off by explicit direction. P4 mixed-quality banks and update quotas, broader P5 batching/workers, and receiver/PCSS changes are optional measured optimization paths. P6 clustered/cookie lighting and P7 point-light/other-lighting features remain separate future extensions; they are not claimed implemented.

## Build and environment

- Checkout: `E:/BoxxyViewer-Lighting`, branch `codex/lighting`; base commit `db28461692d158f7dccdd87c2eb4f7e409a239b7`, with the existing uncommitted lighting project plus this change.
- Command: `cmake --build build-vc170-64 --config Release --target secondlife-bin -- /m:2` — **pass**, exit 0.
- Binary: [Release secondlife-bin.exe](../../build-vc170-64/newview/Release/secondlife-bin.exe), SHA-256 `1a7ae900d2aab19a3495b49c7b9bdc7ad69b9ad63e79abf9e3eb0b5a2eddf762`, 52714496 bytes.
- [Build output](../../output/lighting-resolution-build-2026-10-23.log).
- No viewer launched or contacted. No scene, camera, environment, viewport or user settings were modified. There are no warmup/sample counts, screenshots or runtime timings for this offline sprint. No FPS claim.
- First compile caught a const-target accessor error in new diagnostics; fixed before the successful build. No class layout changed.

## Policy and controls

Graphics > Projector Shadows now contains maximum shadows (0–8, default 2), resolution ceiling (default 2048), automatic scaling (default on), depth memory allowance (1–1024 MiB, default 64), and actual allocated map count/size/memory/device ceiling. The existing shared preferences tree supplies preset enumeration, Default and Cancel; hardware defaults reset all four controls. All controls are persistent. Existing installations missing the new saved keys receive these defaults; previous explicit zero resolution remains window-relative. MCP changes remain temporary.

For automatic mode, start with the hardware-clamped ceiling R and device-clamped configured shadow limit N. Above two, choose the largest 64-pixel resolution step whose N maps fit two R-sized maps worth of texels, with a 256-pixel floor. Occupied light count and camera movement do not resize the bank. This deliberately exchanges detail for bounded depth texels rather than dynamically chasing scene occupancy or FPS.

| Configured supported count | Default map side | Depth bank at four bytes/texel, excluding 12 neutral bytes |
| --- | ---: | ---: |
| 0 | 0 | 0 MiB |
| 1 | 2048 | 16 MiB |
| 2 | 2048 | 32 MiB |
| 3 | 1664 | 31.6875 MiB |
| 4 | 1408 | 30.25 MiB |
| 5 | 1280 | 31.25 MiB |
| 6 | 1152 | 30.375 MiB |
| 7 | 1088 | 31.609375 MiB |
| 8 | 1024 | 32 MiB |

The memory allowance can reduce this further. It now takes 64-pixel steps rather than halving resolution, preserving monotonic quality as count rises even near memory boundaries. Only after the 256 floor does count fall. Neutral storage and old-plus-new overlap stay bounded; if old storage cannot coexist, it is released before replacement and a failed allocation leaves shadows disabled. A matching bank retains storage/owners. Array failure can retain usable previous storage; no failed candidate is published.

Automatic off retains a fixed ceiling subject to hardware/memory safety. Resolution **0 / Match window (legacy)** restores viewport × celestial resolution scale and bypasses both count scaling and this independent memory allowance. The independent bank no longer follows the celestial scale. Default two stays two; alpha/fog receiver light and cookie limits remain separate. The legacy backend still caps at two and scales for its supported count, not an unsupported request of eight.

The shader binding already uploads the actual allocated projector dimensions independently from celestial dimensions, and content validity includes the actual stored resolution. No shader algorithm changed. Screen-space pair resolve/filter costs are unchanged, so these defaults do not guarantee an FPS recovery.

## Requirement-by-requirement audit

| Requirement | Authoritative evidence | Result |
| --- | --- | --- |
| Variable ordinary shadow count and complete existing receivers | Current source plus [P3 closeout](2026-10-18-lighting-p3-closeout.md); production ownership and opaque scheduling/routing suites rerun this sprint | Core implemented; historical live scope/limits preserved |
| Count-based resolution scaling | `llprojectorshadowbudget.h`, production `allocateShadowBuffer`; native count/memory sweeps and array/legacy/auto/fixed/window transitions | Pass offline |
| Stable quality and safe allocation | Production fixture checks matching-bank retention, probe isolation, bound-target rejection, invalid extremes, release/retention failures, neutral/peak memory and 256 floor | Pass offline |
| User controls and configuration lifecycle | Persistent settings XML; nested XUI controls; generic preference/preset traversal, category and hardware resets; deferred resize callbacks | Implemented; XML/source integration checks pass; live UI/restart remains release validation |
| Diagnostics/MCP integration | Allowlist includes auto Boolean; production serializer reports requested/actual resolution and policy; actual cache/diagnostic types in updated standalone fixture | Pass offline; [raw fixture output](../../output/lighting-resolution-mcp-cpu-2026-10-23.log) |
| Preserve receiver/selection behavior | `test_no_shadow.py`, `test_opaque_shadow_pairs.py`, `test_opaque_shadow_routing.py`; no receiver or shader changes | Pass offline; GPU suites not repeated for unchanged shaders |
| Release build and delivered resources | Build exit 0; SHA above; `test_projector_preferences.py --staged` compares exact settings/XUI bytes | Pass |
| Keep caching parked, preserve failed experiments | Cache default remains 0; prior P4/P5 reports unchanged; current plan lists experimental/conditional work explicitly | Pass |
| Keep implementation/state/review/feature docs current | New delivery checkpoint in all three docs, updated P4/D3 table, FEATURES and MCP guide | Complete |
| Do not launch the game | All validation ran as standalone native/Python processes and CMake; no viewer/MCP/computer-use actions | Followed |

## Standalone validation run

All commands passed:

- `python scripts/tests/test_shadow_storage.py`: actual production allocation extraction; default sizes/counts, 480 monotonic count/ceiling/budget combinations, extremes, transitions, viewport independence, neutral/peak budget, failure atomicity and probe isolation. The 480 combinations comprise 2 modes × 5 budgets × 6 ceilings × 8 counts.
- `python scripts/tests/test_no_shadow.py`: source eligibility, owner/content lifetime, main/auxiliary isolation, 0–8 ownership and time-only fades.
- `python scripts/tests/test_opaque_shadow_pairs.py`: actual 0–8 scheduling, odd masks, invalidation, failure/retry, cleanup and auxiliary isolation.
- `python scripts/tests/test_opaque_shadow_routing.py`: actual pair/channel routing, arbitrary transitions, unavailable/unshadowed fallback.
- `python scripts/tests/test_viewer_mcp_cpu.py`: actual diagnostic serialization including new policy modes, previous frame/capture/replay/transport checks and 100,000 optimized real-clock scopes. Updated stale pre-P4 fixture fields by including production record types, and its outdated validity label.
- `python scripts/tests/test_projector_preferences.py --staged`: defaults/persistence/ranges, unique control bindings, callback/allowlist and shared preset/Default/Cancel traversal wiring, panel bounds and exact Release resource staging. This is structural integration coverage, not actual UI clicking or a persisted user-settings restart.
- `git diff --check`: pass (existing line-ending normalization warnings only).

## Remaining work

Release validation, when launching is allowed: compare new default quality at the platform and skybox; test near/grazing/thin silhouettes at each ceiling, saved preset/Cancel/Default/restart behavior, and another GPU/driver. Take warmed matched captures before quantifying savings. The previously agreed broader P0/P3 device/content checks remain tracked; no universal correctness certification is claimed.

Optimization: reduce additional-pair screen coverage/filter work, investigate actual draw/state grouping where measured useful, tune default ceiling/scaling granularity, and consider mixed per-light quality only if it adds worthwhile quality per cost. Time quotas and cache revival remain optional; never enable the known slower cache as a completion checkbox. No required new core plumbing was identified after the audit. Uncommitted work still needs normal review/integration before release.
