# Hover height from shoes

The hover height window has a shoes section under its slider: pick a worn attachment, optionally add an extra offset (-0.050 to 0.050 m), and press **Set from shoes**. The hover height becomes whatever puts the attachment's lowest visible point on the ground. This is the reference viewer's "Auto from shoes" (`LLFloaterShoeHeight`), rewritten for Prism.

## The list

- `AvatarFrameCoordinator::worn_attachments` lists the player's linkset roots on body attachment points; HUDs are left out. While the window is open, `main.cpp` passes them to `Ui::set_worn_attachments` each frame, between avatar frames.
- Each one is named from the inventory item it was attached from, with its attachment point in brackets.
- `avatar::likely_footwear` (`shoe_height.cpp`) marks names containing an English footwear word, matched as a whole word ("Heels", "mary-jane pumps", not "Bootleg"). These are listed first, in green, and the first is chosen. If none are found, "Choose your shoes" stays selected and the button stays off.

## The measurement

`AvatarFrameCoordinator::measure_sole` runs between frames on the main thread, from the avatar as last evaluated:

1. The avatar must be loaded, not seated, not in the air and not moving (velocity at most 0.1 m/s), and the attachment must still be worn on a body point.
2. It takes a private copy of the skeleton in its shaped rest pose (T-pose): `PoseRig::locals` already holds the shape and the joint offsets of worn rigged meshes. The pelvis is held at the root, as the pelvis-fix animation holds it. The drawn avatar never changes.
3. Every prim of the attachment's linkset is placed on that skeleton:
   - rigid prims from their attachment point, as the outfit-depth job places them;
   - rigged meshes by a palette built from that skeleton.
   Faces that are fully transparent or use the invisible texture are skipped unless a PBR material replaces their alpha (authored visibility, as the reference viewer does). A prim with something to show whose geometry has not arrived fails as "not loaded".
4. The lowest visible vertex is raised by the root placed while standing with no hover height (`place_avatar` with the shape's hover and the rigged pelvis offset). This gives the sole's region height.
5. The ground is the simulator's support plane under the avatar (`collision_plane`), which must be close to level.
6. Hover height = ground - sole + extra. It is rounded to a millimetre, checked against -3 to 3 m, and saved through the same path as the slider.

## The avatar must be at rest

The measurement is relative to the height the simulator reports for the avatar. A simulator places an arriving avatar slightly above where it comes to rest (2.5 cm measured, nearly 10 cm seen once) and leaves it there until its controls change or something touches it; the first HUD click used to drop it, which looked like the hover height changing and made a value measured before the click wrong after it. `session_circuit.cpp` (`settle_due`) sends one stop control 2 s after arriving, after a teleport within the region and after the avatar's size changes, so the avatar is at rest before anything is measured. `hover-trace.log` records each one.

## Differences from the reference

- The reference viewer found the floor with its step-height solver, then a ray against rendered world geometry within 0.25 m of it. Prism keeps no CPU copy of world geometry, so it uses the simulator's support plane instead. On ordinary prim and terrain floors they agree. On a mesh floor whose physics shape differs from what is drawn, the result follows the physics shape.
- A PBR face whose material is blended to zero alpha, or masked below its cutoff, still counts as visible. The material's alpha is not available to the avatar system.
- The reference opened a separate modal window; here the controls sit in the hover height window.

Tests: `shoe_height_fixture` in `tests/avatar_frame_tests.cpp` covers names, the support plane, the lowest-vertex helpers, and a box worn on the left foot through the coordinator. `Ui::test_hover_height` covers the list and failure reporting.
