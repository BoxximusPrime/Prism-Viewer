# Skin shading

Status: built November 11, 2026, in both renderers. Automated checks pass; it has not yet been looked at on live avatars, and its cost has not been captured.

Light that enters skin travels a few millimetres inside it before it leaves, red furthest. Prism shades two consequences of that on avatar skin:

- **Spread under the surface.** Light that lands on skin lights the skin around it. The edge of a shadow or of a projected light softens and turns red on its dark side.
- **Light through thin parts.** Light behind an ear, a nostril or a finger comes out of the near side, redder than it went in.

**Settings → Graphics → Skin** turns it on or off and sets the strength of each, the scatter distance, the range and the sample count, and holds two settings for what an avatar wears over its skin. Values save immediately; Reset restores the defaults.

| Setting | Default | Meaning |
| --- | --- | --- |
| Light scattering in skin | on | The whole feature |
| Spread under the surface | 1 | How much of the spread is applied, 0 to 1 |
| Light through thin parts | 1 | How much of the light through thin parts is applied, 0 to 2 |
| Scatter distance (mm) | 2.5 | How far red light travels in skin; green goes 0.4 and blue 0.24 times as far |
| Range (m) | 24 | Distance from the camera where both have faded out; the fade covers the last quarter |
| Samples | 6 | Samples each side of a pixel in each of the two spreading passes |
| Hair and clothing block light through thin parts | on | Openness is measured against everything the avatar wears, not each mesh alone ([below](#against-the-whole-outfit)) |
| Hair casts shadows | on | Blended faces on avatars, such as hair, cast sun shadows ([dynamic shadows](dynamic-shadows.md)); independent of the first switch |
| Show skin surfaces | off | Tints every face shaded as skin: green where it shows a bake, magenta where it is a layer found over the head's skin, orange where it is skin only because another face of its mesh shows a bake. Blended faces show over their whole face. Works with skin shading off, and is never saved (agents: `graphics.skin.show`) |

## What counts as skin

A face is skin when its base colour is one of the server bakes painted on the body: head, upper body, lower body, left arm, left leg and the three auxiliary bakes. That covers Bakes-on-Mesh bodies and heads and the system body. Eyes, hair and the skirt bake are not skin. Faces with ordinary textures are never skin, so a body textured with appliers gets neither effect. `WorldScene::bind_surfaces` sets `BoundSurface::skin`, which reaches the shader as bit 9 of the material flags.

Painted-on clothing layers are part of the bake and are shaded as skin.

Every other face of a worn mesh that shows one of those bakes is skin too, unless it shows another bake (eyes, hair, skirt). A mesh head keeps its lip, eyeshadow and brow layers among its own faces, and this takes them at once, however far off the skin they lie. Teeth, a tongue, a mouth interior or eyes built into the same mesh are shaded as skin with them, and so are nails or applier layers built into a body's mesh.

### Layers over the head's skin

Some heads keep their layers on meshes of their own, linked to the head, which the rule above does not reach. Mesh heads keep separate layers for what appliers paint on: a lip layer for lipsticks, and layers for eyeshadow, blush or brows. Each is a copy of part of the head lifted a fraction of a millimetre off it, showing an ordinary texture, so by the rule above it was not skin: lipstick on a lip layer was lit hard over lips that scatter light, and looked painted on. These faces are now found by their shape and shaded as skin too.

- **What counts.** A face of a rigged mesh worn by the avatar that is not skin itself, and of whose vertices (up to 512, spread over it) at most one in twenty lies further than 3 mm (`avatar::skin_layer_reach`) from the head's skin, more than 1 mm inside it, or facing more than 60 degrees away from it. Only skin showing the head bake counts as what a layer lies on. Teeth, eyes and lashes come close to the head in places, but not all over, or face elsewhere.
- **When and where.** On the coordinator's outfit thread, in the rest pose, whenever the outfit changes, while skin shading is on (or Show skin surfaces is), whatever the outfit setting. It is a job of its own (`avatar::outfit_depth` with `openness` false), put at the front of the queue and run before that avatar's openness job ([below](#against-the-whole-outfit)): in a crowd the openness jobs back up for many seconds, and the first version, which found layers inside them, showed none on other avatars there. Only the head's skin is placed whole; its triangles go in a 1 cm grid, and up to 512 corners of each other face are placed one at a time and look up their cell, most of them rejected at once for lying outside the head's bounds. A job whose rig has changed stops where it is. Only geometry decides it, so turning a layer on or off in a head's HUD needs no new measurement, and another level of detail of the same mesh keeps the layers until it is measured itself.
- **How it reaches the shader.** A bit per face (`OutfitDepth::layers`, then `SceneChange::skin_layers`); `WorldScene::bind_surfaces` sets `BoundSurface::skin` for those faces as for a bake.

An opaque or masked layer then takes part in the spread like any skin. A blended one, as most lip layers are, is drawn after the spread; it takes the change the spread made to the skin under it ([below](#spread)).

## Thickness

Light through thin parts needs to know how much skin is behind a surface. `mesh::skin_thickness` ([skin_thickness.h](../src/skin_thickness.h)) measures it once per mesh, per vertex, in the bind pose: the length of the mesh crossed by a line leaving the vertex against its normal, up to 6 cm. An ear gets its own thickness where only air is behind it, and close to the full 6 cm where the head is, so a light on the far side of the head does not light the ear. Next to thin parts, where that line runs along the surface instead of through it, four leaning lines are also tried so that the rim of an ear counts as thin. Values are smoothed between neighbours and shared by vertices at one position.

Thin is not enough: there also has to be light behind. A lip is as thin as an ear, but behind it is the inside of the mouth, where almost no light arrives, and treating it like an ear turned lips red. So where the line from a thin vertex comes out of the far side, `mesh::skin_depth` also measures how open the space there is: twelve lines spread over the half of all directions facing away from the surface, weighted towards its middle, and `open` is the share that meets nothing of the same mesh within 30 cm. Behind an ear or a finger most of them escape. Behind a lip they meet the inside of the head, which surrounds the mouth, and inside a nostril the nose. Only vertices thinner than 3.6 cm are measured; the rest are left open, since nothing comes through them anyway. Openness is smoothed like thickness, among measured vertices only.

It runs on the upload thread when a skinned mesh worn by an avatar has a skin face. Thickness and openness are stored after the skin weights in the same buffer, as two half-floats in one word per vertex. The buffer's last word says where they start, zero when there are none. The unit test measures the time on an i9-13900K, during which other uploads wait: about 104 ms for 100,000 vertices and 200,000 triangles of a thick mesh, and about 770 ms for a 100,000-vertex shell in which every vertex is thin and has its openness measured. That shell is a worst case; a head or body is thin only at its ears, lips, nostrils, eyelids and fingers.

The measurement is in the mesh's own units, and the 6 cm has to be converted into them. A skinned mesh reaches its size in metres through its bind shape, each joint's inverse bind matrix and the joint itself, and meshes differ in which of these carries the scale. `WorldScene::apply` therefore takes it from the skin matrices of the pose the mesh arrives with (`skin_palette_scale`), and only falls back to the bind matrices when there is no pose. Taking it from the bind shape alone measured some heads over a fraction of a millimetre, which made the whole head as thin as an ear and visibly brighter than the body.

The vertex shader scales the value by how much the skin matrices stretch the normal, so it comes out in metres and follows the avatar's shape.

## Against the whole outfit

Measured on each mesh alone, openness cannot see hair over an ear, a hood, or teeth and a tongue that are meshes of their own. With **Hair and clothing block light through thin parts** on, each avatar's skin meshes are measured again against everything the avatar wears (`avatar::outfit_depth`, [avatar_outfit_depth.h](../src/avatar_outfit_depth.h)).

- **When.** Whenever an avatar's outfit changes, that is, whenever `AvatarFrameCoordinator` prepares a new rig for it: something worn, taken off, a mesh's level of detail, a shape or a bake that rebuilds the body. Nothing is measured for an avatar with no skin.
- **Where.** On a thread of the coordinator's own, one avatar at a time, so neither pose evaluation nor uploads wait for it. The player's avatar goes to the front of the queue. Until a result arrives, the avatar keeps the openness it had, or its meshes' own.
- **Pose.** In the rest pose (`evaluate_pose` with no animations), so animation does not decide it: hands are away from the body, and an arm lowered for a moment does not close the fingers for good. Rigged meshes are placed by that pose's palettes, and rigid attachments by the rest pose's attachment points, as the scene places them. Everything is in the root's space, in metres.
- **What blocks.** Every face of every non-HUD mesh worn, skin included, except faces that are fully transparent or show the invisible image. Hair cards block as if solid, whatever their texture's alpha.
- **What is measured.** For each skin mesh, `mesh::skin_depth` runs again on the posed mesh with the whole outfit as its surroundings (`mesh::skin_surroundings`): thickness is still the mesh's own, and the openness lines test the outfit's faces. The result is one byte per vertex, 255 open.
- **How it reaches the shader.** The bytes travel with the part's content (`SceneChange::skin_open`, then `Instance::skin_open`). The renderer keeps every avatar's values in one buffer bound with the skin weights, packed again when it fills and grown up to 64 MB. Each instance's offset rides in the skin flag of its object constants (above the low bit) and in `ObjectValues.skin.z` in the indexed-indirect path. `skin_thickness` in [scene.hlsl](../shaders/scene.hlsl) then reads it in place of the mesh's own openness. Values that do not cover every vertex of the instance's mesh are ignored.
- **Off.** No openness is measured, and the renderer ignores what was. None is measured either while skin shading is off or light through thin parts is 0. Layers over the head's skin are still found whenever skin shading is on ([above](#layers-over-the-heads-skin)).
- **Cost.** In the `avatar_frame` test a system head of 1,132 vertices arrives within about 16 to 40 ms of asking, polling included. A mesh body, head and hair together are a few hundred thousand triangles, and building their search structure dominates; the time for a full live outfit has not been measured. One byte per vertex of skin is kept on the GPU per avatar.

## Shading

In `shade()` ([scene.hlsl](../shaders/scene.hlsl)), a skin pixel within range adds, for the sun, each local light and the ambient light, the light that reaches its far side times the share that survives the thickness. That share follows Burley's normalized diffusion profile, `0.25 * (exp(-t/d) + 3 * exp(-t/(3d)))`, with one distance `d` per colour channel. The sun's share is tested against the shadow maps at the far side, so a wall or the head blocks it. Ambient and local light at the far side are multiplied by how open it is. Local lights have no shadows anywhere in Prism, so that and the mesh's own thickness are all that block their light through thin parts.

This term runs wherever skin is lit, including blended faces, reflection captures and impostor captures.

## Spread

While an avatar drawn as geometry is within range, the main view's opaque faces draw into two more targets: the diffuse light on each pixel before the surface's own colour (RGBA16F), and its diffuse colour with the share of the effect that applies there (RGBA8, zero where the face is not skin). Two full-screen passes ([skin_diffusion.hlsl](../shaders/skin_diffusion.hlsl)) then spread the light between skin pixels, across and then down the screen, and the second adds the change, times the pixel's own colour, to the scene. Only the light is spread: textures stay as sharp as they were drawn.

The light in the first target is dimmed by what the haze, fog or water between the surface and the eye let through, and by what the water above took from it (`hazeThrough` in [scene.hlsl](../shaders/scene.hlsl)), as the scene's colour already is. Until 2026-12-23 it was not: under water, which takes most of the red, the passes took more red from lit skin than was left in it, and caustics turned it teal with an orange fringe.

Where the passes take light away, red loses no larger a share than green (`keep_warmth` in [skin_diffusion.hlsl](../shaders/skin_diffusion.hlsl)). Red travels furthest, so lit skin beside a shadow, or in a patch of light a few millimetres wide, otherwise lost its warmth and showed a grey-blue rim just inside the light. This departs from the profile on purpose. The red that shadows gain is as the profile gives it.

The second pass also keeps the change itself, in a third target (RGBA16F, cleared to zero first). Blended faces are drawn after the passes; one shaded as skin, such as a lipstick on a mesh head's lip layer, adds that change at its pixel times its own diffuse colour (`skinChange` in [scene.hlsl](../shaders/scene.hlsl), read while `skinAmount.w` is set, which is only during the main view's blended faces). Blended over the skin, the result is what the spread would have given the two colours mixed. Off skin the change is zero, so a blended face wrongly taken for skin gains nothing there.

A neighbour's share follows the same profile by the distance between the two surfaces in metres, taken from the depth buffer. Skin at another depth is therefore left out, and the effect shrinks under a pixel with distance without a visible step. The passes run after the opaque pass and before ambient occlusion, contact shadows and anything blended.

Cost follows the number of skin pixels on screen, not the number of avatars. When no avatar drawn as geometry is within range, the extra targets and passes are not used at all.

## Limits

- Blended skin faces do not spread light themselves: they take the spread of the opaque skin under them, so one over no skin gets none.
- Layers are only looked for over the head's skin. A body's applier layers (tattoo or nail layers) are not skin.
- A layer further than 3 mm off the head's skin is not found.
- Impostors get no spread; their captures include light through thin parts.
- The two spreading passes use one profile along each screen axis, so a very small bright spot spreads in a slightly diamond shape.
- Without temporal antialiasing the sample positions are fixed per pixel, and a close-up of a hard lighting edge can show grain. More samples reduce it.
- Thickness is measured in the bind pose and within one mesh. Openness is measured in the rest pose, against the outfit (or, with that setting off, within one mesh), so it does not follow animation: a hand held in front of a lamp is not shadowed by the arm behind it.
- With the outfit setting off, teeth, a tongue or a mouth interior that are separate meshes do not count towards a lip's openness; the inside of the head usually still closes the mouth off, but a head mesh that is open behind its mouth lets ambient light through its lips.
- With sun shadows off, the sun is not blocked at the far side of a thin part, so it reaches the inside of a mouth.
- The sun behind an ear is blocked by hair only through the shadow maps, and blended hair casts there only while "Hair casts shadows" is on. Ambient and local light are blocked by hair through the outfit's openness.
- Another avatar, or anything that is not worn, does not block light through thin parts except through sun shadows.
- A mesh first worn without a skin face is uploaded without thickness and keeps none if a face later becomes skin.
- There is no cap on the number of avatars. The range is the only limit.
- Thin system-avatar eyelashes use the head bake and are treated as skin.

## Checks

- `skin_thickness` (unit): a ball, a thin sheet standing off a block, the sheet's rim, open space behind the sheet, a plate given as surroundings closing it without changing its thickness, a whole outfit in a rest pose (a rigged sheet moved by its palette and a rigid plate below it, the plate moved aside or invisible, a mesh its pose cannot place), a thin wall over a closed hollow, thick parts left open, the scale of a set of skin matrices, invalid input, and the timings above.
- `avatar_frame` (unit): a visible system head is measured against its outfit in the rest pose and its openness arrives with its content; a box worn on the skull over the head closes it.
- `skin_shading_renderer` and `skin_shading_renderer_indirect` (graphics): light spreads across a lighting edge on skin with and without temporal antialiasing, not on a surface that is not skin, and not away from the edge; light comes through a 4 mm skinned slab redder than it went in, the same amount when the slab is authored a hundred times larger and shrunk by its skin matrix, and not through a 20 cm block; ambient light alone comes through the open slab but not through a 4 mm wall over a closed hollow, and with shadows on the sun behind that hollow does not come through either; openness given as an outfit's, closed all over, keeps ambient light out of the open slab, and is ignored with the setting off.
- The UI self-test covers the Skin page's sliders and switches, saved values, malformed preferences, reset and keyboard focus.

`gpu_skin_diffusion_ms` in performance captures times the two passes ([captures.md](performance/captures.md)).
