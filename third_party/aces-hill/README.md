# Hill ACES tone mapping

`ACES.hlsl` is the unchanged MIT-licensed Stephen Hill fit from
[BakingLab](https://github.com/TheRealMJP/BakingLab/blob/0f66f50398a372ea27ba0e4d95379d32c83d2e8a/BakingLab/ACES.hlsl).
The upstream license is included in `LICENSE` (Copyright 2016 MJP).

SHA-256 of `ACES.hlsl`: `0dab4dbfbd748dd4d6a3f38cef00155cfa4ffb5f6a8dddf4b3368aff52e4b23f`.

The base Second Life viewer uses the same matrices and rational fit in
[`tonemapUtilF.glsl`](https://github.com/secondlife/viewer/blob/develop/indra/newview/app_settings/shaders/class1/deferred/tonemapUtilF.glsl).
Prism follows its default ACES selection and 0.7 mix: apply exposure, evaluate
and clamp ACES, blend 30% exposed linear color with 70% ACES, then clamp and
convert to sRGB through the render target. The linear branch is not clamped
before blending. Automatic exposure and scene lighting are unchanged.

Renderer goldens (rounded sRGB bytes at exposure 1), evaluated from the upstream fit:

| Linear input | Output |
|---|---|
| (0.04, 0.04, 0.04) | (37, 37, 37) |
| (0.18, 0.18, 0.18) | (100, 100, 100) |
| (1, 1, 1) | (222, 222, 222) |
| (0, 0.5, 0) | (0, 171, 0) |
| (0.2, 0.4, 2) | (124, 157, 255) |
| (4, 0, 0) | (255, 92, 45) |
| (2, 0, 1) | (255, 41, 222) |
