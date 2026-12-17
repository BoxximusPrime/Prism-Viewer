# Avatar physics

Breast, belly and butt movement set by an avatar's Physics wearable. Code: `src/avatar_physics.h/.cpp`, called from `evaluate_pose` (`src/avatar_pose.cpp`) after look-at and constraints. Settings: `src/avatar_physics_settings.h`, **Settings → Graphics → Avatar physics**. Test: `tests/avatar_physics_tests.cpp` (`ctest -R avatar_physics`, label `unit`).

## What arrives from the server

The Physics wearable's sliders are ordinary transmitted (group 0) visual parameters, ids 10000–10032, one byte each in `AvatarAppearance`; `evaluate_shape` already decodes them into `AvatarShape::weights`. No movement state crosses the network: each viewer simulates every avatar from its own animated skeleton. The output is six local controller parameters (1100–1105) whose driven parameters (1200–1207) carry `volume_morph`s on the collision volumes `LEFT_PEC`, `RIGHT_PEC`, `BELLY` and `BUTT`. Rigged mesh bodies are weighted to those volumes, so moving them is what shows.

## The reference viewer's simulation

`llphysicsmotion.cpp` in the reference viewer runs one 1-D spring per motion in a normalised [0,1] parameter space, once per frame:

- Joint velocity is a finite difference over the frame, joint acceleration a difference of those, blended 1/3 new to 2/3 old *per frame*.
- Forces: spring `-k·x`, drive `Gain·Mass·a_joint`, gravity, damping `-c·v`, and drag `½·Drag·v_joint²` on the joint's own world velocity. Sub-steps of at most 0.05 s, semi-implicit Euler, with the drive and drag held constant across them.
- Position is clamped to [0,1] (velocity zeroed at the wall) and mapped to `0.5 + MaxEffect·(x − 0.5)` of the driven range, which `setWeight` clamps again.
- Visuals update only when `x` moves more than `0.4·(1 − physics LOD)`.

Why it behaves badly:

- **Frame rate.** The acceleration blend is per frame (about 25 ms at 120 fps, 150 ms at 20 fps), acceleration is a second difference divided by a small step (noise grows with frame rate), and at the 0.05 s sub-step a stiff spring (ω ≈ 32 rad/s at Spring 100, Mass 0.1) is near the integrator's limit.
- **Small movements do nothing, large ones overshoot.** Max Effect is a *gain*, not a limit; above 1 the output also hits the driven range early (at 3, only the middle third of the simulated travel is visible). Drag grows with speed squared and acts on the joint's world velocity, so walking alone pushes a part against its wall. Mass cancels out of the drive and gravity terms. Below LOD 1, small changes are never drawn.

## Prism's simulation

Each motion is a point mass on an isotropic spring, hung from the mean position of the collision volumes it moves (taken from the pose before physics, in region space). The state is the mass's lag behind that anchor and the lag's velocity.

- **Driven by position, not acceleration.** Between frames the anchor moves in a straight line, so the mass feels nothing from it; each frame's change of anchor velocity is one kick to the lag's velocity. Nothing is differenced twice. A kick that lands between steps is applied with the lag moved back to match, so it acts at its own time.
- **Fixed 240 Hz steps** (semi-implicit Euler, ω·h ≤ 0.13 across the slider ranges), counted as whole steps from a base time so the clock never drifts. The output is carried forward from the last step to the frame's time.
- **Rotation counts.** The anchor is at the volumes, not the joint, so a turning torso or pelvis swings them.
- **Max Effect is a cushion in the simulation.** The lag along the motion's axis (in the axis joint's frame, the reference viewer's joints and axes and sign) becomes a share of the driven range, at most `L = ½·min(MaxEffect, 1)`. Past 60% of the way to `L` the mass is pushed back with a force growing with the square of how far in it is (6 × the spring, at least 40 per s², up to 2.5 deep) and its outward speed is damped, so a large movement slows and turns before the limit; past 1.6 × `L` it stops dead. What is shown follows the mass in full up to 75% of `L`, then eases towards it. Small movements show in full whatever Max Effect is. There is no square-law drag.
  The first version limited only what was shown (`L·tanh(share/L)`) and left the mass linear: a big bounce took the mass to several times `L`, so the part sat at the limit for a stretch and then snapped across to the other side. A 1-D model of a 2 Hz bob at Gain 30, Max Effect 0.5 had the mass reach 3.4 × `L` and the part above 95% of its limit 48% of the time; with the cushion the mass peaks at `L` and never stays there.
- **Resets.** A gap over 0.25 s, time running backwards, an anchor moving faster than 50 m/s (teleport or re-placement), a changed number of motions, or physics turned off starts the masses at rest, sagging under their gravity.

### Slider mapping

Chosen so a wearable's steady response matches the reference viewer's (it drove Gain × a/9 parameter units per s² for a in m/s²):

| Slider | Prism |
|---|---|
| Spring, Mass | stiffness `k = max(Spring/Mass, 1)` per s²: how fast the part jiggles, and with Damping how long |
| Damping, Drag | damping `(Damping + 0.05·Drag)/Mass` per s, on the lag's velocity |
| Gain | `Gain/9 × max(k, 40)/100` parameter shares per metre of lag |
| Gravity | a downward pull on the mass giving the reference viewer's sag, `Gravity/k` |
| Max Effect | the cushion's limit `L` above; 0 turns the motion off |

Consequences: with Max Effect 1 small movements look as before; below 1 they are larger than before (the reference viewer scaled them down), above 1 smaller (it scaled them up). Gain alone sets how far a part moves.

Spring does not: a stiffer spring lags less, which on its own (as in the reference viewer) made higher Spring shrink the movement into small fast wobbles. The lag is scaled back up by `k` against the default wearable's (Spring 10, Mass 0.1, `k = 100`), so higher Spring jiggles faster and, because Damping is a fixed rate, for longer, at the same size. Below `k = 40` the scale stops falling so a loose spring still shows. At the default wearable nothing changes.

### Settings

`enabled`, `others` (also simulate other people's avatars, not only the player's), `strength` (0–2, multiplies the share before the limit) and `reach` (0–1.5, multiplies `L`). Picture copies of the player's avatar and Animesh are never simulated. Captures record them as `avatar_physics`, `avatar_physics_others`, `avatar_physics_strength` and `avatar_physics_reach`.

### Cost

An avatar without a Physics wearable (every Max Effect 0) has no motions and costs nothing. With all six, a frame at 60 fps is four steps of six small 3-D updates plus a handful of volume offsets; the time is inside the pose's procedural timing (`PoseTimings::procedural_ms`). Impostor poses refresh every 0.2 s, so far avatars step in larger frames; the result is the same, only coarser in time.

## Verification

`avatar_physics_tests` bobs the avatar 3 cm at 2 Hz and compares `LEFT_PEC`'s offset at fixed times against 144 fps: 40, 48, 60, 240 and 1200 fps agree within 1% (measured: within 0.05% for 60, 144 and 1200, 0.4% for 240); 20 fps within 5% (3% measured, because a 2 Hz movement sampled ten times a cycle is a different path). It also checks that Max Effect does not scale a 2 mm movement, that it bounds a 30 cm one, that strength 0 or physics off changes nothing, and that standing still stays still.

## Editor

Right-click your own avatar > **Edit Physics** (`src/ui_physics_editor.cpp`, `src/physics_editor.h`, `ui/physics-editor.rml`). The reference viewer has no editor of its own for physics: its generic wearable editor (`LLPanelEditWearable`) shows the Physics wearable with `panel_edit_physics.xml`, an accordion of seven sections, each the `physics_*` edit group's parameters as plain 0–100 sliders without the shape editor's pictures, named from `strings.xml` ("Max Effect", "Spring", "Gain", "Damping"; "Breast Mass" and so on under Advanced). Prism shows the same sections as buttons over one slider list, in the shape editor's style, with a line on what the sliders do in this simulation. The breast sections are for female shapes only.

Edits show live on your own avatar only. The shape and physics editors share the one override of the own avatar's visual parameters (`Ui::apply_self_parameters`): the shape editor's edit with the physics editor's physics parameters over it, so both can be open at once. The status line says when every Max Effect is 0 (nothing moves) or physics are off in Settings. Saving to inventory is not available yet, as for shapes: closing the window reverts.

## Not done

- The system (non-mesh) body's physics morphs (`Breast_Gravity`, `Breast_Female_Cleavage`, `Big_Belly_*`, `Small_Butt`) are not moved: they are baked into the system mesh at shape time, and moving them per frame needs per-frame morph weights. Only collision volumes move, which is what mesh bodies use.
- Not yet checked in-world against the reference viewer or with a capture.
- Saving the editor's changes is written (`wearable_save.h`: the worn physics, or a new "New Physics" in Clothing when none is worn) but not yet checked in-world: whether the server rebakes when only a worn item's asset changed (the Current Outfit folder's version may not move) is the open question. Avatar physics reads the parameters from the appearance, so a saved physics animates once the server sends it back.
