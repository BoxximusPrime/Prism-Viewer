# Test scenes

Offline worlds of flat-coloured prims and terrain, each built to show a few rendering features plainly, for a person
tuning settings and for an agent checking a change. No login, no assets from the grid.

## Opening one

- Login screen, with Settings > Interface > Overlays > Show Dev menu on: the Test scenes strip at the top right. It
  starts a viewer in the scene in place of this one.
- In a scene: Dev > Test scenes lists every scene and its views; picking one changes scene or view in place. Back to
  login starts a viewer at the login screen.
- Command line: `prism.exe --test-scene shadows [--test-view lab]`. With `--frames N --capture x.bmp` it renders
  headless, as `--world-replay` does. `--set key=value` holds a Graphics setting by its agent key
  (`graphics.ssgi.enabled`, `graphics.sun_elevation`...), `--fov <deg>` sets the lens.
- MCP: `scene_list`, `scene_open {name, view}`, and `replay_render {scene, view, settings, fov_deg}`.

A view is a camera (position and point to face), an optional lens, and optional settings. A scene's and a view's
settings are held every frame until the person changes that setting in Settings; the next view drops the last view's.

A scene opens under its own sky: the time of day goes to World > Region environment for the run, without saving it, and
any other time of day can be picked from there.

## Sun

`graphics.sun_heading` (0 north, 90 east) and `graphics.sun_elevation` (degrees) pin the sun under any sky; set both
or neither. Agent and `--set` only, not saved. A scene's `sun` sets them as its own default when the person has picked no
time of day; Second Life's default day otherwise only moves the sun east to west.

## Sky textures

Offline there is no asset server, so a sun, moon, star or cloud texture a sky names comes from
`data/scenes/textures/<asset id>.tga` (uncompressed 32-bit; `src/test_scenes.cpp`), and is left out when there is none.
`tools/sky_textures.py` draws the ones there now, stand-ins under the ids of Second Life's default sky. A sky from a file
(`--environment-local day.llsd`) opens over any scene; `--set graphics.day_position=0.5` then picks its moment.

## Scenes

**shadows** (512 m). The station at (150, 20) faces north over eight charts at 2.5, 5, 10, 22, 45, 90, 180 and 320 m,
each scaled with its distance, so a shadow map whose texels grew in step with distance draws them all alike from the
station. Each chart has slat groups from 0.25% to 4% of its size, a cube and post touching the ground, and a ball; its
foot band is coloured by the map expected to shade it: cyan detail (to 1.5 m), red cascade 0 (16 m), orange cascade 1
(64 m), yellow ring 1 (128 m), green ring 2 (256 m), grey unshadowed. The `chart-<d>` views look at one through an 8°
lens from the station. Also: posts every 4 m to 300 m on the same colour bands, a lab of turned walls, ramps, balls,
thin sheds (5 cm and 1 cm walls), a thin table and a fence for acne and leaks, a bench for the detail map, and rolling
hills to the east with poles and cubes on the slopes for terrain shadow contact (`hills-grazing` drops the sun to 8°).
Its water, and the lighting scene's, is at 0 m, out of sight: a scene without a water height drew no sky.

**lighting** (256 m). A Cornell box with a roof hole, gaps from 2 cm to 80 cm, corners and steps, balls on the floor,
posts at distances from a wall, tables at heights, shapes in front of a wall for haloes, coloured panels and balls on
white for bounce, a dark room lit by a glowing panel and a point light, and mirrors (shiny balls and a cylinder on a
striped floor). For ambient occlusion, screen-space GI and reflections. Faces have flat colours only: no normal maps.

**ocean** (512 m, water at 20 m). An island with beach, cliffs, a lagoon and an islet; a pier; seabed blocks coloured by
depth; haze gauge towers at 40 to 480 m; a lighthouse, sea stacks, buoys, shiny and matte balls, trees and rocks. Late
afternoon by default. For sky, water, haze and fog.

## Making them

`python tools/test_scenes.py` writes `data/scenes/<name>.events` (a world replay, `src/world_replay.cpp`) and
`<name>.json` (title, order, sun, settings, views with a note on what each shows). Faces name no texture or a colour
texture `0xC0RRGGBB`, which the viewer makes itself (`test_scenes::sources`). Prims under 1 mm are refused by the replay, so the generator
makes them 1 mm. Terrain heights and the four terrain
layers are in the replay's `terrain` and `land` records. `stage.bat` packages `data/`, so a staged viewer has them.
