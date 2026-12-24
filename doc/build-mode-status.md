# Build mode: status, gaps and where to start

Keep this file current. At the end of every build-mode turn, add that turn to "What each turn did" and move anything
left undone or uncertain into "Open items". It is the starting point for the next round.

Nothing here has been run against a live grid unless it says so. Unit tests and the renderer/UI smoke tests passed up to
turn 9 (`ctest --preset release`), and they exercise byte layouts and rules, not a simulator's answers. Turn 10 (Contents
tab and script editor) builds and its unit test passes; the full test run and the UI smoke tests were not run for it. The reference viewer is
`E:\BoxxyViewer` (behaviour and protocol reference only; do not copy its code).

## Where the code is

| Area | Files |
|---|---|
| Window (RML/RCSS), build mode flag, tab switching | `ui/build.rml`, `ui/build.rcss`, `src/ui_build.cpp` |
| In-world handles: geometry, hit testing, drag maths | `src/manipulator.{h,cpp}`, `shaders/overlay.hlsl`, `Renderer::set_overlay` |
| Selection, permissions, drag, delete, create | `src/build_editor.{h,cpp}`, `src/world_edit.cpp`, `src/main.cpp` (search `build_editor`) |
| General tab | `src/build_general.{h,cpp}` (pure model), `src/ui_build_general.cpp`, `send_property` in `main.cpp` |
| Object and Features tabs | `src/build_object.{h,cpp}` (pure model and steps), `src/build_shape.{h,cpp}` (shape rows to wire values), `src/ui_build_object.cpp`, `send_object` / `send_transform` in `main.cpp` |
| Messages and readers | `src/session_messages.{h,cpp}` (`ObjectEdit`, `PropertyChange`, `object_property`, `read_object_properties`, ...), `src/session_circuit.cpp` (`outgoing_edit`), `src/session.cpp` |
| What the world worker passes to the main thread | `SceneChange` in `src/world_worker.h`; `WorldScene::edit_target` in `src/world_edit.cpp` |
| Texture picker | `src/texture_picker.{h,cpp}` (the ownership rule, sources, search; pure), `src/local_textures.{h,cpp}` (files on disk), `ui/texture-picker.{rml,rcss}`, `src/ui_texture_picker.cpp`, `texture_request` in `main.cpp`, `encode_texture_entry` in `src/texture_entry.cpp`, `WorldScene::set_local_textures` / `face_texture` / `nearby_textures` |
| Contents tab | `src/task_inventory.{h,cpp}` (messages, Xfer and Transfer downloads, the inventory file, UpdateScriptTask replies; pure), `src/build_contents.{h,cpp}` (the tab's model; pure), `src/build_contents_controller.cpp` (asks the session, feeds the tab and the editor), `src/ui_build_contents.cpp`, `outgoing_task` / `incoming_task` in `src/session_circuit.cpp`, `Session::task_request` / `poll_task_replies` / `save_task_script` |
| Script editor | `ui/script-editor.{rml,rcss}`, `src/ui_script_editor.{h,cpp}` (the window), `src/ui_code_editor.{h,cpp}` (`<prism-code-editor>`), `src/lsl_syntax.{h,cpp}` (words and colouring; pure), `ui/lsl-keywords.txt` (made by `tools/lsl_keywords.py`) |
| Tests | `tests/build_tool_tests.cpp` (pure rules and layouts), `tests/script_tests.cpp` (LSL colouring, the inventory file, task inventory messages and downloads, script saving replies, the Contents model), `Ui::test_build` in `src/ui_build.cpp` and `Ui::test_texture_picker` in `src/ui_texture_picker.cpp` (window behaviour), `tests/local_textures_tests.cpp`, `local_texture_smoke` in `main.cpp` |

How an edit travels: the window builds a request, `main.cpp` re-checks it against the model (rights), the pure code turns
it into steps, each step becomes an `ObjectEdit`, the session queues it, and the circuit sends it. The window shows the
simulator's answer, not a guess: after a change the viewer re-selects the object (400 ms) and forces the tabs to
re-apply the real values (1.5 s), so a refused change reverts on its own.

## What each turn did

1. **Build window and build mode.** Window with tool row, per-tool options, selection line and five tabs; build mode is
   exactly "window open"; Edit in the object menu (world and HUD objects) opens it; Escape and the close button leave.
2. **Move/rotate/stretch handles.** Axis-coloured handles drawn over the scene, hit testing, snapping, local or world axes,
   drags previewed locally and sent as MultipleObjectUpdate on release; gated by the simulator's move/modify flags.
   ObjectSelect/ObjectDeselect follow the selection. Server UpdateFlags are carried from object updates and cache probes.
3. **Delete, outline, camera.** Delete key and menu entry (Trash via DeRezObject, confirmation for locked / no-copy /
   not-yours). Selection outline traces whole geometry and tolerates TAA jitter. Starting a drag unhooks the free camera.
4. **Create (Ctrl+B).** Create tool on Cube with its cursor, click sends ObjectAdd, switches to Move, selects the new prim.
5. **General tab.** Name, description, UUID (Copy), creator, owner, group (Set, Deed), permissions, click action, sale terms,
   Show in search, all enabled by rights; ObjectProperties, group list and group names read from the simulator.
6. **Object and Features tabs, transform fields.** See below.
7. **Texture picker.** A floating window for the Texture tab's diffuse texture, the sculpt map and the projector image.
   See below.
8. **Colours through the colour picker.** The light's colour swatch and the Texture tab's face colour swatch open the
   shared colour picker (`ui_color_picker.h`, made in another session). Edits preview on the object as the colour changes,
   at most ten a second (`preview_build_color`); OK keeps the last colour; Cancel, the close button, picking another swatch
   or leaving build mode put back what was there. The light's colour still travels through the hidden `build-light-hex`
   field and the Features steps. Face colour and the typed Transparency field are `ObjectEditRequest::Kind::surface`
   (`build::SurfaceEdit`, `surface_entry`): each prim of the linkset the agent may modify, without media, gets its faces
   re-sent by ObjectImage with only colour or alpha changed. While a colour is picked the faces remembered when the picker
   opened are the base, so Cancel restores every face's own colour. Faces of several colours show the first face's colour
   (the swatch's tooltip says so) and an empty transparency. Specular colour is disabled (legacy materials are not built).
9. **Lights follow a drag.** A light or reflection probe is placed with its prim by the drag preview (`WorldScene::place_part`
   in `world_edit.cpp`), so moving, rotating or stretching a light caster moves its light every frame instead of when the
   simulator answers. A cancelled drag puts it back; a released one keeps it at the previewed place until the simulator's
   update arrives. Checked in `light_bridge_smoke` (`main.cpp`). Not checked on a live grid.
10. **Contents tab and the script editor.** Builds; `tests/script_tests.cpp` passes (it caught a Transfer packet that
   came before TransferInfo being dropped). First in-game try: the editor opened with no text and the target not on Mono.
   See below.
11. **New script, drops, inventory scripts, Luau targets.** After the first try: the Running reply's `Luau` /
   `LuauLanguage` are read (a region with the Luau compiler reports `Mono` false, which showed as LSL2), and the target list
   has LSL (Luau) and Luau. "New script" in the Contents tab sends RezScript. Inventory items dragged onto the Contents list
   go in (RezScript for scripts, UpdateTaskInventory for the rest; Ctrl held adds scripts not running). Double-clicking a
   script in the inventory window opens it in the editor (Transfer with no prim) and saves through `UpdateScriptAgent`.
   `Ui::test_script_editor` (in the UI smoke) checks that the editor lays out and colours text, takes typing, shows the Luau
   target and lists a compile error. The empty editor was the prim's inventory listing the script with a **null asset id**
   (the simulator hides it), which the controller took as "nothing saved yet". The reference viewer asks for the text with
   whatever id it has and the simulator finds it from the prim and item, so the text is now always requested.
12. **Rez from inventory.** An object item dragged out of the inventory window and let go over the world (`Ui::scene_at`)
   is rezzed with RezObject (Low 293) where the pointer meets land or an object (the Create tool's camera pick): on land the
   simulator's ray is bypassed and the point used; on an object the ray runs on past the hit and names that object, as the
   reference viewer does. In build mode the new object comes selected; a no-copy object is removed from the inventory.
   Up to 8 dragged objects are rezzed at the same point; other item types are ignored there.
13. **Indents in the editor, rez marker.** Not built or run yet. RmlUi drops a text node that is only whitespace (whatever
   `white-space` says), so an indent followed by a coloured word vanished and clicks landed beside the letters; the editor
   now draws spaces and tabs as no-break spaces. While inventory holding an object is dragged over the world, a target is
   drawn on the surface under the pointer (`build::draw_rez_marker` in `manipulator.cpp`, through the build overlay):
   green where it can be rezzed, red where it cannot (another region, an avatar). It is placed by the same camera pick
   the drop uses, taken again when the pointer moves or every 250 ms (a camera pick waits for the GPU). The target lies
   flat whatever the surface: the pick gives no normal. Seen in-game: indents line up, the target works.
14. **Create tool preview; comments drawn.** With the Create tool on, the same target follows the pointer over the world,
   with a translucent ghost of the prim it would make standing on it (`src/build_ghost.{h,cpp}`: the prim's own mesh from
   `world::make_geometry`, made once per shape, sized and turned as `new_prim` makes it, its lowest point on the surface).
   Red where the click would make nothing (another region, an avatar, more than 127 m from the camera). Picks are taken
   at most about 30 times a second while the pointer moves. The UI smoke captures both (`ui-build-ghost-*.bmp`).
   Comments in the editor were drawn italic, and only the upright Consolas face is loaded, so comment lines were blank;
   they are upright now, and `Ui::test_script_editor` checks a comment line has width.
15. **Edit linked parts, worn attachments, Select face.** Built; not yet seen in-game.
   - *Edit linked parts* (the checkbox): the prim clicked (`Renderer::selected_part`) is edited alone.
     `WorldScene::edit_target(key,part)` gives that prim's own box, shape, light and properties, and its object becomes
     what every tab addresses. A drag or typed value moves it without the linked flag. A child is sent relative to its
     root's frame (`build::local_placement`); the root alone is sent in region coordinates and its children stay put.
     Only that prim is outlined (`Renderer::set_selection_filter`). Every prim's shape is now kept, not only roots'.
   - *Worn attachments*: the agent's own (not HUDs, not other avatars') are selected and edited. The avatar frame
     passes each worn prim's object, rights and (for the root) its offset from the attachment point
     (`SceneChange::attachment_offset`). The edit target recovers the attachment point's frame from where the root is
     drawn, and a drag or typed value sends the new offset, as the reference viewer does. The avatar's frame places worn
     prims every frame, so `WorldScene::follow_edit` keeps a dragged one where the drag puts it, and ends the hold once it
     is drawn where it was sent. The transform rows show a worn root's offset and turn on its point. A rigged root has no
     place of its own and is refused ("This attachment can't be moved").
   - *Select face*: in the edit tool's Select face mode a click picks a face (any world prim's, or the agent's own
     attachment's) with the eyedropper's face pick; Shift+click adds or removes faces. Only the picked faces are outlined,
     the selection line counts them, and the Texture tab shows and changes only them: colour, transparency and the
     diffuse texture (`surface_entry` and `with_texture` take the faces; `own_face` gives a face its own copy of the
     base). A click on nothing clears them; leaving the mode or selecting something else forgets them.
16. **HUD objects, Shift+click, link and unlink.** Built; unit tests pass; not yet seen in-game. The UI smoke stops early on
   another session's inventory menu check, so it did not reach build mode.
   - *HUD objects*: the avatar frame now gives HUD prims a selection and their object, rights and offset like worn prims.
     In build mode a click on the HUD selects (or with Select face, picks a face of) the HUD prim under it instead of
     touching it (`Window::select_hud`, `Renderer::pick_hud`). The handles' `Lens` has an orthographic mode
     (`View::hud`: X is depth, screen right is -Y, up is Z, the height spans 1/zoom, rays start at the near plane under the
     pointer), and a HUD object's handles go to `Renderer::set_hud_overlay`, drawn after the HUD pass with its projection
     and dimmed behind HUD prims through the HUD's depth. Moves send the offset on the HUD point, as for worn prims; the
     grid snap is off on the HUD. HUD prims get no outline (the outline is a world pass). A right-click on a HUD prim
     selects it before the object menu opens (`Window::select_hud_part`), as a right-click on a world object does, so the
     menu's Edit opens build mode on it.
   - *Crash fixed (2026-11-14)*: editing a HUD object before any world object crashed in
     `nvrhi::d3d12::BindingSet::createDescriptors` (a read at 0x108). The HUD overlay built its binding set from
     `overlay_layout_` before `prepare_overlay` had made it; only the world overlay had made it until then. The HUD path
     now calls `prepare_overlay` first.
   - *Unexplained exit (2026-11-14 14:50, open)*: about four seconds after a teleport the viewer left through `main`'s
     `catch` (an orderly logout in `build/session-evidence.jsonl`, no crash dump, no Application Error event), so one of
     its own checks threw; the message went only to a console that had closed. Not known to be build mode: that build
     also carried another session's cloud work. `main` now appends every fatal message to `build/fatal-errors.log`
     (UTC time, pid, arguments), and the renderer's "validation reported an error" messages carry the NVRHI or D3D12
     error behind them. Read that file first if it happens again.
17. **Editing a worn attachment holds the avatar still.** Built; not yet seen in-game; no test added. While build mode
   has one of the agent's own worn attachments selected (not a HUD), `AvatarFrameCoordinator::set_frozen` names the
   agent's avatar: its animation clock stops (`Actor::pause` grows by each frozen frame, so `Actor::target` stands
   still), which holds the pose, head look, face, body physics and spinning attachments. The avatar still moves and
   turns as a whole. Motion commands that arrive meanwhile are stamped on the stopped clock, so on leaving the selection
   or build mode the animations go on from where they stopped (new ones start then), as in the reference viewer. The
   flag is `editing_worn` in `main.cpp`, set where the build window's `shown` target is worked out, so it follows the
   selection one frame late. Other people see the avatar animate as usual; nothing is sent.
18. **The rez target and Create ghost glide.** Built; not yet seen in-game. `RezMarker::shown` eases toward the last
   picked point each frame (time constant about 15 ms, frame steps capped at 0.1 s; 50 ms felt floaty), since a camera pick lands only
   every few frames. It appears where it first lands and jumps across anything over 30 m. Only the drawing is eased:
   a drop or Create click still rezzes at the point under the pointer.
19. **Grid reference follows the selection.** Not yet built. When the selection moves onto one of the agent's own
   attachments (worn or HUD) the Grid select turns to Local; when it moves onto a world object, back to World
   (`Ui::build_reference_attachment_`, in `Ui::set_build_selection`). Between selections of the same kind it is left
   as chosen (Reference included); selecting nothing changes nothing.
20. **Surface snap and vertex snap (from the previous Prism).** Built; not
   seen in-game; no test added. Both are for world objects with the move tool; attachments and HUDs keep the old behaviour.
   - *Surface snap*: dragging the move tool's centre square sets the object down on the surface under the pointer, the
     side facing it against it along the surface normal's strongest axis (bottom on a floor, top under a ceiling, a side
     against a wall), centred on the other two axes. It starts once the pointer has moved 3 pixels, so a click on the
     centre does nothing. The surface comes from a camera pick that skips the selection's prims, avatars and the HUD
     (`Renderer::queue_surface_pick`); the pick shader (`ps_world_pointer`) now writes the surface normal, facing the
     eye, to a second target that is read back only for these picks. One pick is in flight at a time. A yellow marker
     shows the contact point, a green one the surface point reached. Moves over 48 m are ignored. The selection's
     extent comes from `WorldScene::prim_vertices`, so a mesh or sculpt sits by its box, not its true shape. This
     replaces the centre square's old screen-plane drag on world objects.
   - *Vertex snap (hold V)*: the handles move onto the selection's vertex nearest the pointer, within 16 pixels (yellow
     marker). A press on an arrow or plane drags along it from that vertex; a press anywhere else drags the vertex
     freely in the screen's plane. While V stays held, the dragged vertex snaps to the nearest vertex of other world
     prims within 16 pixels (green marker), along the arrow or within the plane when one is dragged. Grid snap, when
     on, snaps the vertex rather than the centre. Candidates are the world prims whose bounds pass near the pointer's
     ray (`WorldScene::prims_along`, nearest 64), so a vertex hidden behind a wall can be chosen.
     Vertices are the prim shape's own (`make_geometry`, deduplicated, cached by geometry key); meshes, sculpts and
     flexible prims give only their box's eight corners, since their geometry is not kept on the CPU.
21. **Handles over everything; the selection's arrival.** Built; not yet seen in-game.
   - The build handles (`shaders/overlay.hlsl`) now draw at full strength over every object, instead of faint where
     something is in front of them.
   - When what is outlined changes (a click on another object or prim, Shift+click, Select face, or the same object
     again after nothing was selected), the selection plays a 0.8 s arrival in the outline pass
     (`shaders/selection_outline.hlsl`), after the rez effect's band of split light but not a copy of it: a shell of
     spectral light (strength .38) swells out through the selected prims from the point under the pointer (their middle when it was not on them) and leaves at their edges, over a short,
     soft white flash (.065), while the outline starts up to 9 pixels wide in colours running round the selection and draws in to
     its usual width and yellow or blue. The pass now blends, takes 96 bytes of push constants (the inverse
     eye-relative view projection, the outlined prims' bounding sphere, progress, a clock and the selection's centre on
     screen), and its scissor reaches 9 pixels past the outlined prims. Not in Settings; Shift+click's other objects
     only get the outline.
   - *Shift+click* in build mode adds an object to the selection (it takes the handles; the others stay outlined,
     `Renderer::set_more_selected`), takes away one already selected, and does nothing on empty space. With Edit linked
     parts each is one prim. The selection line counts them. Only the last clicked is selected at the simulator and moved
     by the handles.
   - *Link (Ctrl+L, or the Link button)* sends ObjectLink with the last clicked linkset's root first (it becomes the
     root), then the others' roots. *Unlink (Ctrl+Shift+L, or Unlink)* sends ObjectDelink for every prim of each selected
     linkset, or with Edit linked parts the prims picked. Refused, with a message on the selection line: attachments,
     anything the agent may not modify or outside the region, linking with Edit linked parts on or fewer than two
     objects, more than 256 prims.
21. **Right click while placing, and on own attachments.** Built; not seen in-game. With the Create tool armed (its
   ghost showing), a right press on the world puts the tool away (`Ui::use_edit_tool`: Edit, Move) instead of turning
   the camera or opening a menu. A right press on one of the agent's own attachments opens its object menu at once, to be
   released on an option, and the camera does not turn: a HUD prim straight away (`pick_hud`), a worn attachment once the
   next frame's pick finds it (`Window::attachment_probe` in `main.cpp`, a `queue_world_touch` with `any_face` and `worn`,
   given up after 750 ms; nothing is touched). Anything else keeps the old behaviour (drag turns the camera, release
   opens the menu).
15. **Edit from the inventory.** The inventory menu of a worn attachment has Edit: it selects the attachment in the
   world (`WorldScene::worn_selection`, by the inventory item its parts carry) and opens build mode on it, as Edit in
   the object menu does after a click. Added to look at a worn particle emitter that is hard to click on. Not offered
   for HUD attachments (they have no world selection); an attachment with nothing drawn reports that it cannot be
   edited. `Ui::test_inventory` checks the menu entry and both outcomes with a made-up handler.
22. **Duplicate, and moving several objects (2026-11-27).** Compiled (a syntax-only `cl /Zs` of the changed files;
   the full build and link were left to another session's build); not seen in-game.
   - *Ctrl+D* (build mode, not while typing; once per press) sends ObjectDuplicate (Low 90, zero-coded: agent, session,
     the agent's active group, offset, flags, root locals) for every selected linkset, 0.5 m east and north with
     `create_selected_flag`, as the reference viewer's Duplicate. The originals stay selected until the first copy
     arrives; it then takes the handles and later copies join the selection as Shift+click would add them
     (`duplicate_awaited` in `main.cpp`, through `WorldScene::take_created`, given up after 15 s).
   - *Shift+drag with the move tool* (any handle, centre square included) leaves a copy where the selection stood once
     the pointer has moved 3 pixels (`Editor::take_copy`), sent with offset zero and not selected; the originals go on
     moving and are sent on release. The reference viewer copies at the same moment. Note the previous Prism viewer
     (`E:\BoxxyViewer`) made Shift on an arrow or plane invert grid snap and copied only from the centre; this
     follows stock behaviour, where Shift on any move handle copies.
   - *Rights*, checked in the viewer before anything is sent: whole linksets (Edit linked parts still copies the
     linkset), never attachments, all in the agent's region, and the copy flag on the root and on every prim of each
     linkset; otherwise nothing is sent and the selection line says why ("You can't copy all of these objects.").
     A Shift+drag that is refused still moves the originals, as in the reference viewer.
   - *Several selected, move tool*: the objects Shift+clicked move with the one that has the handles, by the same
     translation (grid, surface and vertex snap work out the move from the handled one; the snaps see through every
     moving prim). As in the reference viewer the move tool needs to be able to move every one: an attachment, an
     object in another region or one without move rights hides the handles and the selection line reads "You can't
     move all of these objects" (`Selection::several`). The scene previews them all (`WorldScene::begin_edit` takes
     `others`; each held part keeps its own selection key), and each is sent as its own MultipleObjectUpdate on
     release; the queue of unsent edits grew from 64 to 320 for it.
23. **Rotating and stretching several objects (2026-11-28).** Compiled (`cl /Zs` of the changed files); not built or
   seen in-game.
   - With others Shift+clicked, every tool's handles stand on one box around them all (`around` in
     `build_editor.cpp`): the union of each object's box, turned as the last clicked one is (the reference viewer's
     selection box, there turned as its first root). Move, rotate and stretch take every selected object along.
   - *Rotate* turns them all about that box's centre (the reference viewer's `getPivotPoint` for more than one object);
     each is sent with its new position and rotation.
   - *Stretch* has only the corner handles, scaling everything evenly from the opposite corner (or from the centre with
     Stretch both sides), as the reference viewer hides the face handles for more than one object. Each object's root is
     sent with `update_linked|update_uniform`, so its linkset scales with it; the factor is kept so no object's root
     goes below 1 cm or above 64 m on any side. It needs modify and move rights on every one ("You can't modify all of
     these objects" otherwise).
   - While dragging, the box follows the drag itself (`dragged`) rather than being rebuilt from the scene. Surface and
     vertex snap now measure from every moving prim, so surface snap sets the whole group down.
24. **Texture tab wired (2026-11-28).** Built (release, no warnings); not seen in-game or on a grid. The rules
   follow the reference viewer's `LLPanelFace` and `LLSelectMgr` (read in `E:\BoxxyViewer`). The tab shows the first face
   of the selection (Select face's faces when picked); a typed row whose faces differ shows empty.
   - *Faces' own values*, one ObjectImage per prim as colour already was (`build::surface_entry`): Glow (0..1, U8),
     Full bright (bump byte 0x20; turning it off also turns a "light" material into glass), Bumpiness (bump byte low 5
     bits, the 18 presets in wire order), Shininess (bits 6-7), Mapping Default/Planar (media byte bits 1-2), and the
     diffuse layer's Scale U/V, Offset U/V (S16 of ±1), Rotation (degrees; S16 of a turn) and Repeats per metre (each
     face's repeats from its prim's size along `face_axes`, the reference viewer's getTESTAxes; off for planar faces).
     Planar faces show twice the repeats they hold and take half of what is typed, as in the reference viewer.
   - *Legacy materials* (normal map, specular map, Alpha mode and Mask cutoff, Glossiness, Environment, Specular colour,
     and the Normal and Specular layers' mapping) go by RenderMaterials PUT (`legacy::make_put`: zipped binary LLSD
     `FullMaterialsPerFace` of `{ID: local id, Face, Material}`, no `Material` to take it off), at most 50 faces a request
     and about one request a second (`Session::put_legacy_materials`, a queue on its own thread). Each face keeps the rest
     of its material (`build::material_edit`); a result with no maps and alpha blending takes the material off. A face
     whose material has not arrived is left alone (the selection line says so). The new material ids come back in
     ObjectUpdate. Normal and specular maps are chosen in the texture picker (targets `normal`, `specular`; None takes
     the map off); choosing "Use texture" in Bumpiness or Shininess opens it. A preset replaces the map and a map sets
     the preset to none, as in the reference viewer. The specular colour is sent on OK only.
   - *Lock* (the reference viewer's Lock repeat, `SyncMaterialSettings`): a mapping row typed on one layer goes to all
     three. *Align layers* gives the normal and specular maps the diffuse texture's mapping. The Diffuse, Normal and
     Specular switch chooses which layer the mapping rows show.
   - *Hide water* asks first, then makes the faces the alpha gradient texture (`e97cf410-…`), opaque, with no
     bumpiness, shininess or maps; unticking puts plywood back at two repeats a metre. A face counts as hiding water when
     it matches that, and nothing else on the tab can be changed while it does.
   - *Copy and Paste* keep the first face's Surface (colour, transparency, glow, full bright), Material (diffuse texture,
     bumpiness, shininess, maps and material values) or Mapping (mapping, scale, offset, rotation) and give it to every
     face selected. Textures go only where the agent holds them (the picker's rule); material values only where the
     region takes them. The reference viewer pastes face by face when the face counts match; this pastes one face's
     values everywhere.
   - *Media*: the Media page has the Home URL and Auto play; Set (or Enter) gives the faces that media through the
     `ObjectMedia` capability (now asked for in the seed request): a GET of the object's media, then an UPDATE with the
     reference viewer's LLMediaEntry defaults on the faces chosen and the rest kept as they were, with the faces' media
     bits by ObjectImage. The URL shown is the first media face's home URL, read once per object
     (`Session::object_media`). Remove takes media off when no face of the prim keeps any (an ObjectImage).
     The material page switches to Media, PBR or Textures to fit the faces when the selection changes.
   - *PBR*: the material button and Choose from inventory open the texture picker as a material picker (target
     `material`: the agent's material items and the library's, by the picker's rule, no local files, scene or eyedropper;
     None and Blank material as quick picks). The choice goes by `ModifyMaterialParams`, one entry per face
     (`{object_id, side, asset_id, gltf_json: ""}`, which also clears the face's overrides), at most 255 a request.
     With a PBR material, the colour, diffuse texture and legacy material are disabled, as in the reference viewer.
   - *Align planar faces* (ticked, with planar mapping on the first face): ticking it, and every diffuse mapping row
     typed while it is ticked, lines every other planar face of the linkset up with the first face shown (with Lock, the
     normal and specular maps too). *Align* beside it does the same for the faces of the other objects selected
     (Shift+click). The maths is the reference viewer's `LLFace::getPlanarProjectedParams` and `calcAlignedPlanarTE`
     (`build::planar_face`, `build::aligned_planar`); each face's normal and binormal come from the first triangle of its
     section in this viewer's own prim geometry (`WorldScene::face_frame`), the tangent from that triangle's UVs.
   - The queue behind all three HTTP edits is one thread (`Session::object_job`), in order, at most 64 waiting.
25. **Material balls (2026-11-28).** Built; checked offline (`material::draw_ball` drew plastic, gold, rough steel,
   emissive, blended and textured balls as expected), not seen in the viewer.
   - `src/matball.{h,cpp}`: a sphere drawn on the CPU from a PBR material and its decoded textures (base colour, normal,
     metallic-roughness, emissive, occlusion, with their texture transforms): a key and a fill light (GGX), a studio sky
     and floor for reflections that soften with roughness, Karis's split-sum fit, the ACES fit, four samples a pixel.
     Masked and blended materials show over a checker. It is a preview: no reflection probes, sky or shadows of the
     world.
   - `Ui::matball` asks for a material (and its textures at 256 px) through the asset client; `update_matballs` draws
     each on a thread of its own once they have arrived, two at a time, and keeps at most 192 (least recently asked for
     go first). The picture is a UI image named `matball-<id>.png`.
   - Shown in the material picker (the texture picker's material target: tiles and the preview) and on the Texture tab's
     PBR material button (an image in the button, with the material's name as its tooltip). The picture is premultiplied,
     as the UI takes its images.
26. **Texture tab layout and fixes (2026-11-28).** Built; layout seen in the viewer.
   - One setting a row on the label column; number fields sized to what they hold (`build-num-s`, 52 dp, for percent,
     glow and 0..255 values; `build-num`, 70 dp, for the mapping's five decimals); selects at fixed widths
     (`build-select-m`, `build-select-l`) instead of filling the row; Align planar faces on a row of its own; Lock (now
     "Lock layers") beside Align layers. Static hint tooltips went.
   - Rows whose every control is off are dimmed, label and all (`Ui::dim_build_rows`, class `build-off`), and a note at
     the top of the tab says why when it is the faces' PBR material or hidden water (`ObjectModel::texture_note`).
   - Fixed: a select set by the model (Type, Mapping, Alpha mode, and the Object tab's shape) never switched the rows
     under it, because `build_general_event` swallows every change event while the model is applied; the pages now
     follow each select's value after every model (`Ui::show_build_choice`). The PBR material button showed nothing once a
     ball was drawn (an image decorator); it now holds an image and the name.
   - Fixed after the first look: Full bright and Hide water stayed bright when off. RmlUi's `opacity` is inherited, not
     multiplied, so the rule meant to stop a dimmed check in a dimmed row going darker put it back to full; it went.
     A disabled checkbox now reads as off anywhere (`theme.rcss`: dimmed, no hover border).
27. **Copy/Paste, part counter, Create options, trees, Stretch textures (2026-11-28).** Built; not seen in the viewer or
   on a grid.
   - Copy/Paste on Transform (Paste opens Position, Size, Rotation, All, each sent as if typed), Shape (the whole shape:
     type, rows, and a sculpt's stitching and map, `ObjectSection::paste`), Physics (shape type, gravity, friction,
     density, restitution, then the material unless it is Light) and Light (on or off with its values, and the projector,
     `FeatureSection::light_paste`). A sculpt map or projector image is copied only when the agent may use it (the
     texture picker's rule), as the reference viewer copies only textures the agent may copy. Flexible and the reflection
     probe have no Copy/Paste (the reference viewer puts flexible under Features and the probe under Light).
   - The part counter: with Edit linked parts and one object selected, "Link N of M" (was "Part N") as scripts count (0 alone, 1 the root, 2
     on), and its arrows step through the linkset (`WorldScene::link_order`: the root, then children by arrival, the
     reference viewer's order; the simulator's link order is not sent, so it can differ, most likely just after linking).
     Hidden otherwise.
   - Create tool: Copy selection sends ObjectDuplicateOnRay (Low 91) for the selected linksets where the click lands
     (same ray as a new prim, copies not selected, the same copy checks as Ctrl+D), with Center copy and Rotate copy; the
     two are off unless Copy selection is ticked, and no ghost is drawn while copying. Tree and Grass send ObjectAdd with
     pcode 255 or 95, a random species (21 trees, 6 grasses) in State, not selected, a grass patch 10-30 m by 10-30 m by
     1-3 m, as the reference viewer does. **Prism draws neither** (only volumes have geometry), so a tree made here is
     invisible here and can't be selected or deleted from Prism.
   - Stretch textures (`build::stretch_entry`, the reference viewer's adjustTexturesByScale): after a stretch is let go
     (sizes from `WorldScene::edit_starts`) or a size typed (once the new size shows, within 4 s), ticked gives planar
     faces repeats that stretch with the prim, unticked gives default faces repeats that keep the texture's size; legacy
     normal and specular maps take the same factors (RenderMaterials). PBR faces' texture transforms are not changed;
     faces with media and prims the agent can't modify are left alone.
28. **Build keys rebindable (2026-11-30).** Built; Settings page seen offline, keys not pressed in the viewer.
   Ctrl+B, Ctrl+L, Ctrl+Shift+L, Ctrl+D, Delete and V (held, vertex snap) are keymap actions (`doc/keybindings.md`),
   rebindable in Settings > General > Keybindings with the same defaults. Ctrl+B and Ctrl+L no longer repeat while held;
   Delete and Ctrl+B need no other modifier now (Shift+Delete and Ctrl+Shift+B did the same before). Ctrl+Shift+Z in the
   script and notecard editors reaches their redo: Midnight's key no longer fires while typing. Escape is unchanged.
29. **Contents tab completed (2026-12-23).** Built. Offline, `dev_run contents_sample` (each run: the list, the
   Permissions panel, a rename) showed the layout, and a click and a right click on a row worked. **No drag, message or
   server answer has been run on a grid**, nor Shift/Ctrl selection, Delete, F2 or saving a rename. The rules are the
   reference viewer's.
   - Into the list: every type but links and calling cards, all of what is dragged or none (`build::plan_drop`, asked on
     hover too; the tab says why it refused). Folders give everything below them that may be given away, once loaded.
     Nothing worn; into a worn object only unrestricted items and no folders. No-copy items leave the inventory at once
     (`Inventory::item_left`). Requests go through an outbox, four every 100 ms.
   - Onto an object in the world (`contents_drops` in `main.cpp`): scripts, notecards, sounds, animations, gestures,
     landmarks, clothing, body parts and settings go into the root prim (Ctrl: scripts not running); with Ctrl held objects,
     textures, materials, meshes and folders go into the prim under the pointer. The object is outlined while it accepts.
     Without Ctrl an object is rezzed, as before.
   - Out of the list: onto an inventory folder or the pane (MoveTaskInventory; `Inventory::can_receive`). Items that can't
     be copied ask first, as they are moved. Objects that can be copied and transferred can be dropped in the world
     (RezObject with FromTaskID).
   - Selection with Ctrl and Shift; right-click menu (Open or Play, Rename, Delete); Delete and F2 are keymap actions in the new
     scope `contents`, which wins over deleting the object. The Edit and Delete buttons on each row went: double-click
     opens. Textures, sounds, animations and landmarks open when the simulator names their asset.
   - Rename and Permissions send UpdateTaskInventory (`TaskRequest::Kind::update_item`; scripts too). Permissions works on
     every prim being edited, four at a time. New notecard POSTs to `CreateTaskInventoryItem`, off where the region has none.

### Turn 10 in detail

- **Contents.** Selecting a prim in build mode sends RequestTaskInventory (Low 289); ReplyTaskInventory (Low 290) names a
  file, which comes by Xfer (RequestXfer Low 156, SendXferPacket High 18 with packet 0 starting with the size,
  ConfirmXferPacket High 19 per packet, AbortXfer Low 157). An empty name means no items. The file's `inv_object` and
  `inv_item` blocks are read by `parse_task_inventory` (permissions, sale info, `shadow_id` unscrambled, multi-line
  descriptions). A prim asked about in the last ten minutes is fetched again when the simulator sends a new
  ReplyTaskInventory on its own (it does when the contents change while selected). Downloads with no news for 30 s fail.
  All of this lives in `TaskDownloads`, one per circuit; only the agent's region is asked.
- **The tab** lists items by name with type icons and what the agent may not do ("no copy, no modify"). Edit opens a script
  when the agent may modify the prim and may copy and modify the script (the reference viewer's rule); a double click does
  the same. Delete (any item, when the prim is modifiable) asks first, sends RemoveTaskInventory (Low 287) and refreshes.
  The filter box narrows by name. (Turn 29 replaced the row buttons and added New notecard and Permissions.)
- **Opening a script.** The text comes by Transfer: TransferRequest (Low 153, channel 2 = asset, source 3 = simulator
  inventory item, priority 101, 100 bytes of params: agent, session, item owner, prim, item, asset, type 10), TransferInfo
  (Low 154) and TransferPacket (High 17). Packets that come before the info, or out of order, wait (up to 100). The text ends
  at its first NUL. Refusals show the reference viewer's reasons (missing from the database, no permission, try again).
  GetScriptRunning (Low 243) asks for the running state; ScriptRunningReply comes on the event queue
  (`capability_message` in `session.cpp`) and sets Running and Mono/LSL2.
- **Saving.** `Session::save_task_script` (on a thread owned by the controller) POSTs `{task_id, item_id, is_script_running,
  target}` to the region's `UpdateScriptTask` capability (now in the seed request, per region, like the other services),
  then POSTs the text plus a NUL to the `uploader` URL it returns. The reply's `compiled`, `errors` and `new_asset` are
  shown: errors are listed under the code, `(line, column)` is read as 0-based (as the reference viewer does for LSL),
  each error marks its line and gutter number, clicking one jumps there, and a failed compile jumps to the first. After a
  save the contents are fetched again and the running state asked again. Running sends SetScriptRunning (Low 245); Reset
  sends ScriptReset (Low 246).
- **The editor element** `<prism-code-editor>` (`ui_code_editor.cpp`) keeps the text as lines and lays out only the lines in
  view as absolutely placed rows of coloured spans; it draws its own caret, selection, current line and gutter. It assumes a
  monospaced font: Consolas (or Cascadia Mono) is loaded as `PrismCode` when Windows has it. Keys: arrows, Ctrl+arrows by
  word, Home (first non-blank, then column 0), End, Page Up/Down, Ctrl+Home/End, Backspace/Delete (Ctrl: by word), Enter
  keeps the indent (one more after `{`, and `{|}` splits into three lines), Tab inserts spaces to the next multiple of four
  or indents the selected lines, Shift+Tab outdents, `}` on a blank line steps back, Ctrl+A/C/X/V/Z/Y (and Ctrl+Shift+Z),
  Ctrl+S saves, Ctrl+F finds (Enter for next, Escape closes), Escape leaves the editor. Mouse: click, Shift+click,
  drag-select, double-click selects a word. Undo groups typing within a second, up to 300 steps. 256 KB limit (the reference
  viewer's). While the editor has focus the world's keys are off (`keyboard_captured`).
- **Colours** come from RCSS: `lsl-comment`, `lsl-string`, `lsl-number`, `lsl-control`, `lsl-type`, `lsl-constant`,
  `lsl-event`, `lsl-function`, `lsl-deprecated`, each from a variable on `#script-editor` in `ui/script-editor.rcss`.
  The word list is generated (`python tools/lsl_keywords.py <keywords_lsl_default.xml> ui/lsl-keywords.txt`; 1595 words).
- **One script at a time.** Opening another with unsaved changes, or closing the window, asks first.

### Turn 7 in detail

- **The ownership rule** (`picker::Holdings`, `held_entry`). Anything that comes from outside the agent's own lists (a face
  in the scene, the eyedropper, a typed UUID, the Recent list) is offered only when the agent already holds it: a built-in
  texture, a library texture, or a texture item they own and may copy. Anything else is left out with no picture, name or
  UUID; the scene source only counts the hidden faces. `main.cpp` checks the same rule again before sending. This follows the
  reference viewer's eyedropper (`onPipetteSelect` accepts a face only when a copyable inventory item has its asset). It is a
  viewer-side rule: the simulator accepts any texture UUID in ObjectImage.
- **Sources.** Recent (this session, re-checked each time), Inventory and Library (every texture item, with folder paths;
  no-copy items listed but not usable), Local files, In the scene (faces within 32 m of the camera, selected linkset first;
  avatars, attachments and HUDs are never read). Avatar bakes were dropped on purpose: a bake is built from other creators'
  layers. Quick picks: Default, Blank, Transparent (diffuse), Default (sculpt), None and Blank (projector). Search matches
  name and folder; a pasted UUID is offered only when held.
- **Applying.** Diffuse: one ObjectImage (Low 96) per prim of the linkset the agent can modify, each prim's whole texture
  entry re-encoded with only the texture changed (`encode_texture_entry`, round-trip tested). Sculpt map: ObjectExtraParams
  keeping the stitching. Projector: ObjectExtraParams keeping fov, focus and ambiance (defaults for a new one), None switches
  it off; needs Light on. "Preview on object" applies as you click; Revert and Cancel re-send what the object had when the
  window opened; leaving build mode cancels. Use remembers the texture in Recent.
- **Eyedropper.** "Pick from world" makes the next world click pick any world object's face (a new `any_face` pick in the
  renderer, touchable or not) and hands its texture to the rule.
- **Local files.** Added with a file dialog, decoded with WIC (scaled to fit 2048, 128 px thumbnail), each given a random id.
  Applied to faces, the id goes to the simulator and this viewer draws the file for it (`WorldScene::set_local_textures`; never
  fetched). Saving the file again reloads it within a second and every face showing it updates. Everyone else sees a texture
  they cannot load.
- **Build window.** The diffuse, sculpt map and projector buttons open the picker and show the texture's name when the agent
  holds it ("In use" otherwise), never its UUID. Normal, specular and PBR material buttons are disabled.

### Turn 6 in detail

- **Transform fields.** They were display-only before this turn (typing did nothing). Now typed position, size and rotation
  are sent as a MultipleObjectUpdate for the linkset root (position needs move rights, size needs modify as well), with
  "Size to 1 m" and "Zero rotation". Position is limited to the current region; size to 0.01..64 m.
- **Object tab flags.** Locked clears or restores the owner's move and modify bits (ObjectPermissions); Physical,
  Temporary, Phantom are ObjectFlagUpdate to the root prim, enabled by the reference viewer's rules (see `describe_object`).
- **Shape rows.** Every shape (box, cylinder, prism, sphere, torus, tube, ring) edits through ObjectShape using the
  reference quantization and limits (`build_shape.cpp`). Sculpted shows stitching, mirror, inside-out. Mesh is read-only.
- **Features tab.** Physics (shape type, gravity, friction, density, restitution), material, flexible path, light with
  projector values, reflection probe, animated mesh.

## Open items

Unfinished or uncertain, grouped. "Verify" means it needs a live-grid check before anyone relies on it.

### Verify on a live grid first
- **Turn 10 on a grid:** the inventory file's real format and the Xfer exchange
  (written from the reference viewer's code, never seen live), whether a filename needs the reference viewer's cache path
  handling, the Transfer of a script's text (and whether a no-copy script is refused or just never answered), and the
  UpdateScriptTask round trip, including how the compiler words its errors and whether its columns are bytes. The uploader
  POST uses `application/octet-stream` (as the notecard upload in `ao_inventory.cpp` does); the reference viewer labels it
  `application/llsd+xml`.
- **Turn 11 on a grid:** RezScript without the `NewScriptInfo` block (the reference reader takes a missing trailing variable
  block as none), UpdateTaskInventory's checksum (a sum as the reference makes it; whether the simulator checks it is not
  known), and dropping no-copy items (the simulator moves them; the inventory window is not told to drop its copy).
- **Turn 12 on a grid:** RezObject's layout (group id blank, `FromTaskID` null), the item's checksum now including its
  thumbnail, and whether the inventory window drops a no-copy object once it is rezzed (it is not told to).
- **Turn 21 in-game:** the attachment pick takes a frame or two; a press that starts dragging before it answers turns the
  camera as before (by design). Whether the pick can miss thin or alpha attachments that a release-click would select
  (the release uses `select_object` with the transparent setting, the probe the face pick) is not known.
- **Turn 24 on a grid:** the RenderMaterials PUT layout (`ID`, `Face`, `Material`), ModifyMaterialParams' entries, the
  ObjectMedia GET and UPDATE (and whether an ObjectImage with an empty media URL beside it is enough), whether the
  planar alignment lines up as the reference viewer's does (Prism's prim UVs and first triangles are its own), and how a
  simulator treats a material id echoed in an ObjectImage sent while a PUT is on its way.
- **Turn 22 on a grid:** ObjectDuplicate's layout and that copies made with `create_selected_flag` come back with it in
  their first update (only roots are taken, and only while build mode is on); whether a parcel that refuses building
  answers with an alert nobody shows; whether the copies of a Shift+drag land where the originals were (the simulator
  still has them there when the copy is asked for).
- **Create ghost placement** assumes the simulator rests a new prim with its lowest point on the surface (the point
  under the pointer); on a wall or the side of an object it will not match where the prim appears.
- **Script editor look.** Never seen: row heights against the font's line height, the caret's place on lines with tabs or
  non-ASCII text, scrolling while drag-selecting past the edge (not built: a drag does not scroll the view), the
  `pointer-events` set-up that sends clicks on the code to the editor and wheel and scrollbar to the view.
- Every message layout was checked against the reference viewer's template and tested as bytes, never against a simulator.
- ObjectProperties arrives after ObjectSelect; the General and Object tabs depend on it. A repeat ObjectSelect is assumed to
  make the simulator send it again (the reference viewer's comment says it does).
- The group list comes from the event-queue message `AgentGroupDataUpdate`. If a simulator only sends it over UDP, Set offers
  only "None".
- Physics values come from the event-queue message `ObjectPhysicsProperties`, assumed to be sent when the agent selects
  an object. There is no fallback to the `GetObjectPhysicsData` capability the reference viewer uses. Until the values
  arrive the physics controls stay disabled (an edit would send zeros for the rest).
- A refused change reverts after 1.5 s because the model is re-applied; nothing reports *why* it was refused.
- **ObjectImage** is sent with an empty legacy media URL, as the reference viewer does for a prim without media. A prim with
  media on any face is skipped (the picker says so when every prim is skipped), so no media should be lost; unchecked.
- **Local files on faces**: what other viewers show for an unknown texture id (grey, blank or loading) has not been seen.

### Not built
- **Texture picker gaps.** Textures go on every face of the linkset (no "Select face" yet). No-copy textures cannot be
  applied (the reference viewer moves the item into the object). Local files work on faces only, not sculpt maps or
  projectors, and cannot be uploaded from the picker. PBR materials have no picker. The build window's texture labels
  refresh only when the object model changes, so a
  name can lag behind an inventory that is still loading. Removing a local file while it is loading waits for that load.
- **Colours.** Face colour goes on every face (no "Select face" yet). A face colour preview is sent from the faces remembered when the
  picker opened, so a texture changed on the same object during that time would be put back by the next preview.
- **Copy/Paste** (turn 27): Transform pastes on the main selection only; Flexible and Reflection probe have none.
- **Several selected objects** are outlined, linked, duplicated, moved, rotated and stretched together (turns 22 and
  23); the tabs and Delete act on the last clicked one alone, and only that one is selected at the simulator (the
  reference viewer selects them all). A stretch keeps roots within prim limits but not their children (the simulator
  decides those). Each moved object is its own MultipleObjectUpdate, so a big group may land over
  several simulator frames (the reference viewer packs many into one message). With Edit linked parts, moving a
  linkset's root together with one of its children sends the child relative to the root's old place, so the child
  ends up moved twice. Delete still takes the whole linkset, even with Edit linked parts. Unlink does not turn a prim's physics
  shape "None" into a convex hull as the reference viewer does. HUDs cannot be Shift+clicked into a selection.
- **Pathfinding row** on the General tab was removed (needs a capability request).
- **Physics section visibility.** The reference viewer hides it unless the region's simulator features include
  `PhysicsShapeTypes`; we always show it.
- **Other avatars' attachments** cannot be edited, nor objects in neighbouring regions. HUD objects have no outline. Worn prims
  carry no shape (the avatar frame does not pass it), so the Object tab's shape rows show a box for them. A drag of a
  worn prim holds it still in the world while the avatar animates under it, until it is let go.
- **Texture tab gaps** (turn 24): PBR Channel, Edit and Save to inventory (a material editor); PBR overrides are
  cleared, not kept, when a material is chosen; no-copy material items can't be used (the reference viewer drops them
  into the object). Media settings beyond the URL and Auto play, Media Align (needs media playback for the page size),
  and removing media from some faces of a prim while others keep theirs. Planar alignment of meshes and sculpts (no
  face geometry here), and the reference face is the first face shown, not the last one clicked. Alpha mode is not
  forced to None for textures without alpha (the texture's alpha is not known here). A material that failed to load
  is treated as none when edited. Paste gives one face's values to every face selected (the reference viewer pastes
  face by face when the counts match).
- **Focus tool and Move (grab) tool** are markup only and hidden (2026-12-24, `gone` on their buttons in
  `ui/build.rml`) while the user asks creators whether anyone uses them; remove them, or build the grab tool, on the answer. Select face has no handles for moving a face's texture.
- **Edit tool options** (checked 2026-11-28): no grid is drawn, so Extents, Opacity and Snap to sub-units do nothing
  (Units sets the snap step); the Reference grid acts as World. Snap to grid, Stretch both sides, Stretch textures, Keep
  tool selected, Lock layers and Units are kept in the preferences (`saved_options` in `ui_build.cpp`, 2026-12-23). Stretch textures works since turn 27, except on PBR
  faces.
- **Linked part counter** (turn 27): link order is by arrival, not the simulator's (which no message carries).
- **Contents tab gaps.** Turn 29 needs a login to check. Dropping a texture or material on an object without Ctrl does
  nothing (the reference viewer puts it on the face). No Properties window for an item in an object; gestures, materials
  and settings don't open from there. The Permissions choices are not kept.
  New scripts are made with RezScript, not the `CreateTaskInventoryItem` capability, and always as LSL with the default
  next-owner rights (move and transfer); the description is the reference viewer's ("<local time> lsl2 script"). The `RequestTaskInventory` capability some grids offer is
  not used; only UDP. Folders inside a prim are not shown. No running/not-running mark per script in the list.
- **Script editor gaps.** Experiences (the experience chooser and `GetMetadata`), Luau targets, the "Insert" keyword menu,
  tooltips and completion (the word list carries each function's signature for it), a drag that scrolls, word wrap,
  search and replace, Luau colouring (Luau source is coloured as LSL), library scripts, and more than one editor window. The editor
  keeps no draft: unsaved text is lost if the interface reloads. A prim script with a null asset opens empty.

- **Create tool** (turn 27): trees and grass are made but not drawn by Prism. The ObjectAdd group id is blank (no
  active group yet); ObjectDuplicateOnRay sends the active group.
- **Top of the window (2026-12-24).** The tools are one joined strip, the only green one; a tool's modes are a second strip,
  grey when chosen. In Edit, Link and Unlink stand beside Edit linked parts, and the grid's choice and Options beside Snap to
  grid, its panel opening under that row. The hint lines are gone. The part arrows are hidden for a prim on its own.
- **Aim at cursor (2026-12-24, from the previous Prism).** Built; the turn checked by numbers, not seen in-game. In a drag of the
  Rotate tool's free sphere, Ctrl+Shift points the selection's -Z (the way a projector shines) at the surface under the
  pointer, with a dotted line to it; letting go of the keys goes on turning freely from there. `Editor` asks for the point every
  frame through surface snap's pick (`take_surface_pick`), and `Manipulator::aim` turns to it. Not on the HUD.
- **Land tool (2026-12-24).** Built; the layout and the brush's arrows seen offline, nothing sent to a simulator yet, the drag
  rectangle not seen. `src/land_tool.{h,cpp}` (drags, brush, Apply), `src/ui_build_land.cpp` (the window), `draw_land_owners` in
  `main.cpp`. Protocol as the reference viewer: ModifyLand (Low 124), UndoLand (77), ParcelDivide (211), ParcelJoin (210), and
  ParcelPropertiesRequest without SnapSelection for a rectangle (`Session::select_land`). Brush messages go about 30 a second with
  the time since the last one, not one a frame; Apply is sent reliably. To check in-world: each brush and its speed, Undo, Apply on
  a rectangle and on a parcel, Subdivide and Join and the parcel reselected after, the messages where land can't be changed.
  Not done: brushing or selecting in a neighbouring region (the reference viewer brushes across the border).
- **Shortcuts button (2026-12-24).** The Build title bar's Prism button shows surface snap, vertex snap and aim at cursor
  while the pointer is on it (`#build-tips` in `ui/build.rml`); add new build shortcuts of Prism's own there.
- **Texture tab layout (2026-12-24).** Surface is two columns (values, then Full bright and Hide water); the map switch is a
  grey joined strip; selects, U/V fields and buttons run to the right edge; Rotation and Repeats / m share a row. Lock layers and
  Align layers are now the Layers row's Lock and Align.
- **Probes and light icons (2026-12-24).** Probe prims are kept in the scene (`Instance::probe`; they used to be dropped) with
  one invisible surface (`BoundSurface::probe_volume`), drawn blue and picked only under Build > Show Transparent. Build-mode
  left clicks take transparent faces while it is on. Show Lights and Show Probes draw `build::draw_source_icon`. Checked in an
  offline replay: volumes, icons, right-click selection on and off. Icons take clicks (`Window::pick_source_icon`,
  `Ui::edit_linked_part`); built, the clicks themselves not tried yet. Not seen with a login: a build-mode left click on a probe,
  moving and editing one, and ticking Reflection probe with Show Transparent off (it stays selected until deselected).
- **Reflection probe.** Enabling one also sets phantom and a sphere shape, but not the reference viewer's "all faces fully
  transparent" and "clear the GLTF material" steps (they need texture-entry editing). The confirmation text is ours. The
  four "Update" choices map to flags static 0, dynamic 2, mirror 4, mirror + dynamic 6; the last pairing is a guess.
- **Animated mesh** offers the checkbox for any mesh the agent can modify. The reference viewer also checks the region's
  triangle limit and the agent's attachment limit; the simulator decides here.
- **Changing shape type** keeps cuts, hollow, hole shape, twist and shear and resets the rest. The reference viewer
  reinterprets the held spinner values instead, which can give odd results.
- **Sit-on check for stretch.** The reference viewer refuses to scale an object someone sits on; we leave it to the simulator.
- **HUD handles past the edge** (2026-12-23, not seen with a login): Move and Rotate handles are brought inside the window
  (`on_screen` in `build_editor.cpp`) when the centre of the selection's box would leave them off it, as with HUDs that park
  most of themselves past the edge. A turn is still about the box's centre. Stretch handles stay on the box.
- **HUD outline.** Selecting a HUD object for edit draws no outline.
- **Share with group** shows ticked if any of its three permission bits is set; the reference viewer has a mixed state.

- **Land impact (2026-12-23).** On the selection line: `Session::request_land_impact` asks the agent's region's
  `GetObjectCost` for the selected roots and adds up `linked_set_resource_cost`, cut to a whole number, as the reference
  viewer does. Asked again a second after a selected prim is resized, reshaped, linked, or its flags or physics shape
  change (`WorldScene::cost_roots`). Nothing shows for worn objects, another region's, or when the region would not answer.
  Built; not seen with a login. The reference viewer's Details window (download, physics and server weights, the parcel's
  remaining capacity) is not there.

### Small things worth knowing
- Edit from the inventory (turn 15) has not been tried in the viewer: whether the Build window's tabs fill in for a
  worn attachment, and whether the handles sit on it, is unchecked.
- The earlier `avatar_frame` unit test failed once mid-run and passed on rerun and alone; cause not found.
- The tests that drove the tabs and checked byte layouts (`Ui::test_build`, `tests/build_tool_tests.cpp`) went with the
  test suite on 2026-11-19.
- The Material list has a "Light (fullbright)" entry that only shows a fullbright material; choosing it does nothing.
