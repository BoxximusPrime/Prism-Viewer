# Rendering performance review and work log (started 2026-11-10)

Handoff document. It merges the code review, the crowd captures and the state of the first change. Read this first; nothing else is needed to continue.

## Where things stand

- **Stutter with a direct message window open: every change anywhere in the interface laid out the whole interface, and the conversation's text 30 times over (2026-12-20, the person's capture `20261220-230747`; four changes, built, checked offline, the style change seen live, the rest not yet run in the person's viewer).** 25 frames of 373 spent 38 to 42 ms in `ui_context_ms` (median 2.24), four a second. Changes: (1) RmlUi is patched so that a window, nameplate or menu with nothing changed inside it is not laid out again (`third_party/rmlui/layout-reuse.patch`); (2) the DM window's styles format each row about 5 times less; (3) three searches that ran on every frame with a DM window open are gone; (4) a new message's bubble is measured before its first layout, which was one character wide and cost four layouts a message. Design, what was measured and what was not: [UI layout](#ui-layout-one-change-laid-out-every-window-2026-12-20). Next: run the new build with a long conversation open and capture; then the walk over hidden elements (not done, described there).
- **A busy region at 20 frames a second in stretches and 65 otherwise, with six avatars in view (2026-12-19, the person's captures `20261219-235021` and `235100`, 3440x1417 at 0.5, DLSS, frame generation 2x, VSync off): two causes, neither of them the scene; both changed in the source and compiled, neither yet run in the viewer.** (1) Chat translation ran on the graphics card (`llama-server -ngl auto`, the Vulkan build). Every chat line is at least a language detection, and while a request ran the frame's GPU time went from 10.3 to 43 ms (`gpu_opaque_ms` 6.1 to 23.8, `gpu_transparent_ms` 1.1 to 4.7, `gpu_taa_resolve_ms` 0.83 to 3.5) with no workload counter moving; the short passes kept their medians and had maxima of 1 to 6 ms, which is another process's turn on the card. The engine's log put on the wall clock has a request over every slow stretch: requests back to back from 16:50:18.7 to 16:50:30.4 local cover all of `235021`, and one from 16:51:01.6 to 16:51:02.8 is the slow second of `235100`. The engine got little for it: 1.2 s for a 35-token detection, 2.3 to 6.7 s for a translation. It now runs on the processor only, below Prism's priority, with two slots (detection, translation) and `--swa-full`, so a request reads only what follows the prompt its slot read last (`Engine::start` and `Service::answer` in `src/translate.cpp`). Run beside the viewer with the same model and those options: 0.3 to 0.4 s to detect and about 1 s to translate a line (2.2 s the first time for a pair of languages), on four threads of an i9-13900K. It holds 2.3 GB of private memory, 0.3 GB more than one slot without the full cache, and no video memory. (2) With the card free, the frame was the interface's layout: `ui_context_ms` 9.8 ms on every frame (9.5 at the 5th percentile), and the draw waits for it (`record_segment_passes_ms` 5.6), which makes 12.2 ms of `cpu_record_ms`. A sample of the running viewer (`build\agent\samples\20261219-235900-21324.txt`): the application thread 74% in `Ui::update_layout`, 46% in `LayoutEngine::FormatElement`; the render thread 44% waiting for the interface's lock. The Animation window was playing an animation, and the time beside its seek bar changed its text on every frame; any change of text lays the whole HUD out again (the entry of 2026-11-27 below). The readout now puts its new text where the laid-out line stands (`live_text` in `src/ui_texture_viewer.cpp`: `SuppressAutoLayout`, `ClearLines`, `AddLine`), which lays nothing out. The slider's bar never did (RmlUi moves it by offset), and neither do nameplates or hover text (`left` and `bottom` alone are not layout in RmlUi). **Not done:** what one layout costs here (10 ms, and 42 ms on each capture's first frame), since which windows hold the elements could not be looked at with the viewer's agent pipe off; the walk over every element that each frame makes with nothing changed (`Element::Update`, a quarter of the application thread's samples, some 3.7 ms); and `GetElementById` under `dm_control` and `kept_element` (6% of its samples). By arithmetic only, the render thread should be near 9.7 ms with the layout out of its way; a capture has to say.
- **Loading with memory short, and the scene's texture policy rewritten on the old viewer's model (2026-12-19; built, the offline replay's capture unchanged and a test scene's colour texture loads; not exercised on fetched textures, not seen in the viewer, nothing measured).** Reported with 1.8 GB of RAM free and commit at its limit: two or three of sixteen fetchers busy, `Capacity (retryable)` texture failures, the player's avatar untextured. Two gates sized from free RAM were the cause: each fetch reserved 16 MiB against a pool of under 100 MB, and OpenJPEG's allocator refused blocks over another such pool. A fetch now reserves nothing, and decodes wait their turn by size rather than fail. The scene's texture state is one record with a size held and a size wanted, one request at a time, and one pressure number that takes levels off (`WorldScene::press_textures`), in place of `trim_textures`, the detail cap, the first-paint request and the scan's own requests; every texture, the player's own included, starts at a 128-pixel first image. [asset-streaming.md](../asset-streaming.md), "Loading with memory short, and one state for a texture". To check in the viewer: loading with memory short; a crowd over the texture budget (`pressure_x100`, `short.no_room`, `short.idle.*` and `step_downs` in `metrics`); and the application thread's frame time while a region loads, since the texture batch is now 256 a frame within the same 2 ms, where it was 64.
- **First report from an 8 GB card (2026-12-17, a tester's RTX 3070 Ti, read from their Resource monitor and reproduced in the person's viewer through the agent pipe; nothing changed in the code): 8 to 10 frames a second in a crowd is mostly a first run's settings on that card, and video memory is over the card's budget as well.** The tester (84 avatars, 24,000 objects, a first run's settings but for sun shadows, contact shadows and GI off; their resolution not known): frame 124 ms, GPU 132, objects and avatars 80.9, blended 29.9, water 19.5; a second reading GPU 272 and objects 172; video memory 7.59 GB, 105% of its budget; 7,321 assets pending; object detail lowered took 10 frames a second to 13. **The person's viewer** (RTX 5090, 3440x1417, Nitida Nova, 94 to 96 avatars, 28,000 instances, taken to be the same place; monitor readings of 5 s, not captures; the camera was not held and the person turned it between readings; the window partly behind another): their own settings (`user-prefs.json`: scale 0.5 with DLSS, frame generation 2x, object detail 0.5, avatar detail 2, sun shadows off) GPU 8.9 ms, objects and avatars 4.53, 5.4 M triangles in view; resolution scaling and frame generation off, the same view, 16.0 and 10.3; object and avatar detail 4 as well, as a first run has them, and the camera now on the crowd (17 to 31 M triangles), 30.0 to 32.0 and 22.3 to 23.6, which is 27 to 32 frames a second on the 5090; scaling back on at 0.5 with detail still 4 (14.3 M triangles), 14.4 and 8.0. A first run is the Ultra preset at the window's full resolution on any card (`resolution_scaling` false, DLSS as DLAA, `graphics_presets.cpp`), and the only other preset, High, does not touch the resolution. A 3070 Ti is taken to be 3.5 to 4 times slower than a 5090 (general benchmarks, not measured here), which puts those 30 ms at 105 to 120: the tester's frame, with no fault needed. **Video memory.** With the person's settings the viewer held 20.9 GB there: textures 14.1, meshes and skin weights 3.2, render targets 0.46, shadow maps 0.2, and 3.0 the monitor does not itemise ("Other": 1.03 GB in the empty replay at 2560x1440). Without scaling the render targets are 1.73 GB (the blended faces' fragment pool follows the pixels). So what is not texture is 8.0 GB at that resolution, over an 8 GB card's whole budget (7.30 GB under `--vram-limit 8`) before any texture: `texture_budget_target` is 0, the mesh budget is under what is held (new meshes are refused, `Admission::memory_pressure`, which may be the tester's pending count; not confirmed), and usage stays over the budget, as the tester's 105% says. With Dev > VRAM limit at 8 GB for about 100 s in the person's viewer: 774 textures stepped down and 367 given up of 15,000, textures 14.2 to 14.0 GB, usage 22.2 to 21.7 GB against the budget of 7.3. A budget far under what is held is not reached in any useful time. One cause read and not confirmed by a sample: `Renderer::try_remove_texture` lets `texture_budget_/8` wait in retirement, which is one texture at a budget of 0, and returns false beside a draw. A simulated limit demotes nothing, so what being over its budget costs the tester's GPU is not measured: their frame swung between 124 and 338 ms, and 34 of their 53 long frames were put down to nothing the viewer times. **The tester with resolution scaling at 50% (the same day, as the person reports it; no reading of theirs seen): about 45 frames a second where they had 10.** That is more than the halving the 5090 showed (30.0 to 14.4 ms), which fits video memory easing as well at the smaller targets, or another view; not established. Their method is taken to be DLSS, the default on any NVIDIA card (Settings > Antialiasing > Method; About's Graphics rows say what runs). **Aurora on the same card** (its source read the same day, branch `main`; nothing of it built or run; the tester had about 45 frames a second in it, at what is taken to be full resolution): a first launch gives any discrete card with 2 GB or more its High level (`Preset::for_machine`, `crates/aurora-viewer/src/graphics_presets.rs`), and High is 11 avatars in full, any avatar over 300,000 complexity or 1,000 m2 of attachments drawn as a grey silhouette without its attachments (`scene/complexity.rs`), 128 m, level-of-detail factor 2, three 2048 cascades to 96 m with plain PCF, SMAA, and no soft shadows, projector shadows, screen-space reflections, volumetric clouds or fog. Its render scale is 100% and its auto-tuner is off by default (it moves only avatars in full and draw distance, towards 15 frames a second). By design it has a depth pass in two phases with Hi-Z occlusion before the lit pass, leaves out objects under 1.5 pixels, asks for an impostor's textures at the picture's size, and keeps a texture budget of 70% of the card that lowers textures on the GPU under pressure. Prism draws about as many in full (12) and has no complexity limit, which the old viewer has (`RenderAvatarMaxComplexity`); a first run here has on every feature Aurora's High leaves off, and draws to 192 m at detail 4. Which of these carries the difference is not measured: the test is Prism at full resolution with those features off, in the same crowd. **Resolution scaling on by default where DLSS runs** (the same day, after 0.2.2; not committed): scaling nobody has chosen is on at 50% while DLSS is the method and runs, and off elsewhere and in bounded runs (`Ui::set_graphics_support`; choosing either scaling control or a method saves the choice, which then stays). Checked from default settings in the lighting test scene, a 1600x900 window on the RTX 5090: the log reads `DLSS: Performance, 800x450 to 1600x900`, and with `nvngx_dlss.dll` taken away scaling is off at 75% under temporal antialiasing. `--default-settings` is new with it: a launch from a first run's settings that saves nothing. No capture was taken: what the default gains is the scaling figures above (30 to 14.4 ms here, 10 to about 45 frames a second for the tester). Photo mode has a Full resolution chip with it (bottom strip, lit by default, saved as `photo.full_resolution`, shown only with scaling on): the scene is drawn at the window's size while the mode is open and antialiasing runs as it did, so a lens or a cut-out, which resolve with the viewer's own temporal antialiasing and not DLSS, no longer start from half size. Checked the same way: the log reads `DLSS: DLAA, 1600x900 to 1600x900` on opening the mode, `Performance, 800x450` with the chip off or the mode left. Its cost in a crowd is the full-size frame above; not captured. `--default-settings` shows any old crash notice again, since what has been seen is a saved preference. **Next**: from the tester, their resolution, the Memory page (its breakdown and Shared GPU memory) and their frame rate with resolution scaling at 50%. Then, none of it started: a first run's settings chosen by the card (scaling with DLSS, a preset) and presets below High; what "Other" holds; render targets and the fragment pool sized to the budget; shedding that reaches a lowered budget.
- **The avatar outfit thread held 0.95 of a core in a settled crowd because one avatar's rig was replaced about three times a second with nothing in it changed (2026-12-13, Templemore City, 37 avatars; fixed, and the thread seen waiting in the crowd after a restart, though that avatar was no longer there).** The sample (`build\agent\samples\20261213-210807-9888.txt`): the thread 95% busy 40 minutes after the scene had arrived, 94% in `avatar::outfit_depth`, 60% building the outfit's spatial tree (`mesh::build`). `tools/outfit_jobs.py` (new) reads which job the thread holds, sample by sample, from the running viewer without changing it. 30 s with the thread at 91% of a core beforehand: 128 jobs, 4.3 a second, **all for one avatar** of 404 meshes (366 rigged, 38 rigid, 267 with skin faces): 93 layer jobs of a median 47 ms and 35 openness jobs of a median 1.1 s as sampled, and 87 rigs and 94 attachment revisions of that avatar in the 30 s. A second 30 s: 79 jobs, 75 of them that avatar's, with 58 rigs; two other avatars had one layer and one openness job each. A third, 40 s (the viewer's decoders then held 15 of 24 cores, so the thread ran less): 119 jobs, all that avatar's, 99 rigs, and of 117 jobs compared with the one before of the same kind, **117 had the same meshes, weights, places in the rig, part ids, skin faces and hidden faces**; 20 of the 119 were seen cancelled while still running. Sampling suspends the thread for each walk, so the counts are low if anything. So it is not a queue that never empties (every other avatar was done; the thread waited 1 to 5% of the time, between that avatar's jobs) and not arrival. Something updates that avatar's attachments about three times a second (a script, by the rate; which attachment was not looked for); each update rebuilds its parts (`Actor::evaluate`, `same_outfit` false), and the rebuild made a new rig whenever it met a worn prim that becomes no part (nothing to draw, a mesh that failed, worn Animesh) or made a part again, whether or not anything came out different. Which of the two it was for this avatar was not found: both are gone. A new rig has its layers found again, then its openness measured (`request_outfit_depth`), and cancels the job in flight. With a rig every 0.3 to 0.4 s and an openness job of about a second, few of those can have finished (how many did was not counted), and one that did published the same values as new ones, a scene change for each of that avatar's 267 skin parts. **Fix** (`src/avatar_frame.cpp`, `Actor::evaluate`): the rig is replaced only when the rebuild's result differs from the last: the shape, a part's id, skin, rigid mesh, place in the rig or HUD flag, a binding's skin, system part or rank, a geometry or its binding. The old viewer does the same for its rigging tables (`LLVOAvatar::updateRiggingInfo` returns when the hash of its rigged meshes' ids and levels of detail is unchanged). The spatial tree is one tree over the whole outfit placed in its rest pose, built once for a job, so there is none per mesh to keep: it was built again because the job was. **After** (the rebuilt viewer, pid 19688, the same place 7 minutes after login: 21 to 23 avatars, every mesh arrived, about 6,000 textures still on the way): 40 s of `tools/outfit_jobs.py`, 19,105 samples, **no job at all, the thread waiting in every sample**, 1% of a core; the four busiest threads of a 15 s sample then were all texture decoders (`build\agent\samples\20261213-215310-19688.txt`). Read from the viewer's memory over 30 s a few minutes later (18 avatars): three avatars had their attachments updated 43, 124 and 161 times and their parts rebuilt at least 19, 36 and 11 times, and each kept the one rig; a fourth, updated 596 times, kept its one; one avatar changed rig twice with two updates, so a real change still makes one; and every avatar's rig had its layers and its openness measured, nothing owed. A 10 s capture while the textures streamed (`20261213-215313-103-19688-0`): `avatar_preparation_ms` 0.88 ms at most and over 1 ms on none of 572 frames, against over 1 ms on 27 of 238 and 5.5 ms at most before (`20261213-210630-600-9888-0`). **Not controlled:** the avatar that caused it was not there after the restart, and there were 23 avatars against 37. So this shows a settled crowd now costs the thread nothing and that updated attachments leave a rig alone, not that avatar's own case, and the two captures are no measured gain. The old code also kept a rig unless one of its two flags fired, and what in that avatar fired one is still not known: if the thread is found busy in a settled crowd again, `python tools/outfit_jobs.py <pid>` names the avatar. Before the restart: it compiled, and a test copy played `m6-avatar.events` to the same picture as before (no offline replay holds a dressed avatar). Not done: that avatar's parts are still rebuilt on every update, a search of its parts for each of its attachments. **Seen again that night in a larger crowd** (Mystic Harbor, 86 avatars, pid 29252, the build that also has the next entry's change): in 40 s, 27 settled avatars had their attachments updated 2,308 times in all, ten of them 100 times or more and one 299 times, and every one kept its one rig; the thread waited 67.6% of the 40 s, and its 21 jobs were all for three avatars that arrived in them (29, 48 and 58 rigs, no job the same as the one before). What the thread does while a crowd arrives is the next entry.
- **While a crowd arrives, a rig is measured only once it has stood half a second: about 4,000 job requests fewer in 44 s of one arrival, and the outfit thread still works through an arrival, because nearly all of that work is needed (2026-12-13, Mystic Harbor, 68 to 86 avatars on a cold cache).** The entry above first supposed that arriving meshes kept cancelling the openness job in flight. Split by job, the arrival measured on the build before this change (Templemore, 22 avatars, the 75 s from login, `tools/outfit_jobs.py --save`) says otherwise: of 64.1 s in jobs as sampled, 55.3 s were openness jobs that finished for a rig that stayed; 0.8 s of openness was overtaken, and 4.1 s went to 175 of 197 layer jobs whose rig was replaced after (44 seen cancelled while running). 7.6% thrown away. What there was to cut was the request: every new rig asked for a layer job at once, built inside the frame's avatar evaluation from all of the avatar's parts and faces, and cancelled the one before. **Change** (`src/avatar_frame.cpp`, `outfit_settle_ms` = 500; `src/skin_thickness.cpp`, `src/avatar_outfit_depth.cpp`): a job for a replaced rig is cancelled at once; a rig asks for its layers and its openness only when it has stood 500 ms (a part that is in both rigs keeps its values meanwhile); and the tree builds and the per-vertex loops of `skin_depth` look at the stop token, so a cancelled openness job no longer finishes the outfit's tree first. **Measured** in the rebuilt viewer as it arrived in the crowd, the tracer and a 10 ms reader of every avatar's rig pointer running together for 44 s: 78 avatars, **4,150 rig changes** (14 ms the median gap, 585 in the busiest second, 3,872 of them under half a second after the one before) and **146 jobs** (96 layer, 50 openness): a median of one layer job for an avatar against 39 rigs, where the trace before the change had a median of 8 layer jobs for an avatar. The 75 s after that (tracer alone): 130 jobs for 57 avatars, no layer job cancelled while running, the thread never waiting, 57.1 of 73.6 s in openness; 7.8 s (10.6%) thrown away, 6.0 s of it 54 layer jobs for rigs that stood half a second and were replaced as more meshes downloaded. Later two avatars arriving in one 40 s window had 50 and 58 rigs in about 3.5 s each and 3 and 2 jobs. Every avatar ended with its layers and openness measured (86 of 86 at the last look). **Not shown:** any gain in frame time (no capture pair, and what a request cost was not measured); a smaller thrown-away share (the two arrivals differ in place, crowd and cache, so 7.6% and 10.6% do not compare); and what the stop check saves (2 to 4 jobs were cancelled while running in each trace). The thread is busy through an arrival because each avatar needs one openness measurement, about a second of a core for an outfit of 400 meshes: 53% of the thread's samples were in `skin_depth` and 32% in the outfit's tree. A shorter arrival means making that measurement cheaper; not started. Not tried: a longer wait before openness. Of 29.2 s of openness in the 44 s, 9.9 s was for rigs replaced later, but only 1.4 s for rigs replaced within 5 s of the job's end.
- **A 40 ms frame twice a second in a full scene was the texture scan's result being let go on the application thread (2026-12-13, Templemore City, capture `20261213-210630-600-9888-0`; a fix compiled and replay-checked, not yet seen in the viewer).** Frame generation on (DLSS 2x), 38 avatars, the texture budget full. Median frame interval 17.3 ms, and a frame of 52 to 58 ms every 0.42 to 0.53 s, the scan's period. On those frames `texture_visibility_ms` was 38 to 45 ms against a median of 1.0, and nothing else moved (`overlap_world_ms` and `overlap_ms` hold it). `fetch_queued` fell by about 430 on each of them. Sampled, the application thread was in the scan result's destructor: each request in it that nothing had adopted was let go there, one lock of the texture cache and one cancelled job apiece, and about half of that time was spent waiting for the lock, which eight decoders and the fetch workers were taking. There were 1,200 such requests a scan, because textures stepped down for room were asked for again on every scan (`doc/asset-streaming.md`, "A full budget"): 4,273 fetch jobs completed in the 4.6 s of the capture against 13 network requests. Two changes: such a texture is no longer asked for until there is room for it, and the scene hands a spent result back to the scan's worker, which lets it go (`SceneStreaming::retire`), so a camera turn that asks for hundreds of textures does not pay for those not taken in a frame either. Not controlled: the capture is 4.6 s by hand with the camera free, and the frame after a long one echoes with frame generation, so the smaller spikes of 33 to 43 ms are not accounted for. Also seen and not looked into: the avatar outfit thread held a core throughout, in `avatar::outfit_depth` (`mesh::build`, 60% of it).
- **Shadow edges no longer crawl under a day cycle's sun (2026-12-13, built, uncommitted, measured offline only): a map's texels hold still about a point by its receivers while the sun turns.** A map's grid was snapped whole texels from the world's origin in the light's plane, which turns with the sun about that origin, so the sun's movement in one frame slid the grid by that turn times each point's depth from the origin: several texels a second 200 m out. `shadows::Grid` carries each map's grid from one light view to the next about the middle of its slice (a ring's about its eye); the sun still moves on every frame. Test scene `shadows`, chart 5 through a 20° lens, contact shadows off, share of the fin shadows' pixels changed by a sun moved 0.004°: 5.80% before, 0.54% now, against 0.46% with the sun still; it takes about 0.1° now to change as much. `gpu_shadow_depth_ms` 0.116 ms either way, same casters and triangles. `debug.shadow_grid_hold` false is the old snap. **Sun step** (Settings > Shadows, `graphics.shadows.sun_step`, off by default) holds the maps' sun until it has turned that far: nothing moves between steps and every shadow moves at once at one. **Found on the way:** the reworked contact shadows (the entry below) shimmer where they now draw thin shadows apart, 2.13% of those pixels between two still pictures against 0.50% with the old shader, through a 20° lens at 5 m; on the ground the same. Not addressed. Design and numbers: [dynamic shadows](../dynamic-shadows.md), "A moving sun". **Not checked in world**, where the day cycle runs: that is the check to make.
- **Sun and contact shadows looked over in the shadow test scene (2026-12-13, built, uncommitted, checked and measured offline only): contact shadows no longer draw shadows that are not there and their pass costs less (`gpu_contact_shadows_ms` 0.037 to 0.023 ms at 2560 by 1440 scaled 0.5, 0.128 to 0.105 ms unscaled), and the near shadow maps follow the camera's lens.** Design, what was checked and what was not: [dynamic shadows](../dynamic-shadows.md), "Contact shadows" and "Detail map" (Lens). **Contact shadows** (`shaders/contact_shadows.hlsl`; a sampler in `Renderer::make_contact_shadows`): what is seen is as thick as Contact thickness plus two pixels, where it was the setting plus 2 cm for every metre from the eye (fins 3 cm apart cast one shadow, a ball off a wall had a ring, posts had bands on the slope behind them); a sample takes the depth at its own place from the four pixels about it, so the slope bias that passed over thin things on slanted ground is gone; and a march takes a sample a pixel, Contact steps at most. A thickness saved against the old rule is thinner now: the person's 0.02 was about 8 cm at 3 m, so avatars in world are the thing to look at. **Lens** (`shadows::fit`, `src/shadows.cpp`): through a lens longer than 60° (photo mode) the detail map reaches as much further as the lens magnifies and cascade 0 further by the root of that, 48 m at most; at 60° the fit, the casters and the triangles are as they were. **Looked at and left:** with Detail range short (the person's is 2 m) cascade 0's 2 cm texels show as steps on shadow edges 5 to 12 m away, which Detail range, a larger map or one more cascade would each pay for; the 128 m ring's 16 cm texels show as a comb on terrain at a low sun, through a 7° lens only; no sunlight comes through walls 1 cm and 5 cm thick, and turned walls and ramps show no acne. **Still unmeasured in world:** all of the above, and whether the rings go idle since the 2026-12-06 change below (in the test scene they are idle on every frame: `shadow_rings_idle` 7, `shadow_ring_drawn` 0). No lit shader was edited (`gpu_opaque_ms` 0.211 and 0.210 in the test scene), so the speed steps of `sun_cascades` are not in play. Not controlled: window not in the foreground, one to three runs a side, a scene of flat ground and boxes with no avatars.
- **Held at 92 frames a second with the GPU a third used (2026-12-07, found through the agent pipe; a fix written and compiled, not yet linked or tried): DLSS frame generation at 3x had been turned off while it was generating, and the driver went on pacing the window as if it still were.** A quiet place (Shark Bait, 388 instances in view, draw distance 32, DLSS, TAA and frame generation off, HDR on, foreground): `20261207-054818` frame 10.87 ms on every frame (p95 10.98), `cpu_pre_present_ms` 2.06, `gpu_renderer_ms` 3.47, `cpu_present_ms` 8.66: the wait is inside `Present` on the window's own DXGI swap chain, no timer of the viewer's. 10.87 ms is three periods of 3.623 ms, and 3.623 ms (276 a second) is what this machine's driver holds any Prism window to: the offline replay viewer runs at exactly that, and so did this viewer once the state was cleared. The limit is not the viewer's (`graphics.foreground_fps` is 0); the display is 280 Hz, so it is taken to be a frame-rate limit set in the driver at 276 (not confirmed in NVIDIA's settings). The person's generator was DLSS 3x. HDR off made no difference (92). Turning DLSS, TAA and frame generation on (2x; 210 drawn a second with the viewer behind another window, where nothing generated is presented) and off again cleared it: 276 a second with the person's own settings and HDR on. Turning 3x on and off behind another window did not bring it back, so it is taken to need generated frames reaching the screen when the swap chain goes. **Fix written** (`Renderer::set_frame_generation`, `dlssg_closing_`): DLSS's swap chain now presents four frames with generation off (as a game that only switches it off does) before it is replaced. **To try once built**: in front, DLSS on, frame generation 3x on (expect 92 drawn, 276 shown, the driver's limit), then off (expect 276, not 92). If it still sticks, the next guess is Reflex's sleep mode. Until then, turning frame generation on and off again with the viewer behind another window clears it.
- **A crowd of 102 to 107 avatars with the fixes below in the build (2026-12-07, Lights of Hope, spot `lights-of-hope-stress`, measured through the agent pipe): 60 drawn frames a second, 16.7 ms in the foreground, which is 14.1 ms of scene on the GPU and 2.6 of DLSS frame generation, with the CPU at 11.2 to 11.5 ms behind it.** 3440x1417 at 0.5, DLSS, frame generation 2x, VSync off, Freeze world on, the camera held, 12 avatars in full and 2 drawn as their parts for want of a capture, 67 to 72 impostors, 45,400 instances of which 10,300 to 10,900 in view, 15.5 to 17.4 M main-view triangles, 1,500 to 2,300 skinned draws; 4 to 5 s runs, medians. The person's own capture a few minutes before (`20261207-004454`, another angle, unfrozen): frame 15.82, `gpu_renderer_ms` 13.30, `cpu_record_ms` 9.90, texture budget not full (15.7 of 18.5 GB, the ready count still at 14,081), `ui_context_ms` median 1.43, p95 4.7, one frame of 26.7. **What was confirmed**: `graphics.shadows.cache_middle` off against on (`004950` against `005001`, the same scene counts): `gpu_renderer_ms` 14.70 against 14.09, frame 17.18 against 16.71, `gpu_shadow_depth_ms` 2.14 against 1.41 (cascade 1 was 6.8 M triangles a frame): on stays the default. **What did nothing**: `debug.shadow_ring_avatars` (`004938` false, 14.00; `005001` true, 14.09). A ring is drawn on every frame either way and with the world frozen: the 64 m ring on a quarter of frames, the 128 m on a quarter, the 256 m on half, `shadow_rings_idle` never set. So something other than avatars' poses has the outer rings due at every interval; not found (the rule reaches `settle_caster` only for casters that are not capture-only, `shadow_missing_masks` did not change, `impostor_fallbacks` was a steady 2). A count of what sets `ring_far` and of key changes, by kind of caster, is the next thing to build. With Cache 16 to 64 m on the gain left is small in any case: the 64 m ring is rightly drawn again while avatars dance in it (11.5 M triangles and 1.0 ms on its frames) and the rings are 0.67 ms a frame here. **The GPU's 14.05 ms** (`005232`): opaque 6.31, of which geometry 0.93 (`debug.opaque_shading` false, `005146`), lighting what shows 4.30 and lighting what is later covered 1.08 (`debug.opaque_hidden` false, `005157`: 5.23): 3.5 ns for each of 1.2 M pixels where Templemore had 2.3, not explained (skin shading off `005352` -0.13, hair off `005402` -0.21 of opaque; the local lights were not tried); blended faces 1.81 (hair shading 0.18 of it); the sun's shadows 3.45 in all (`005220` off: 10.60; depth 1.37 with 8.4 M triangles in cascade 0 and 4.85 M in the detail map, rings 0.67, 0.67 of opaque, the lists); DLSS 0.83; clouds 0.37; impostor captures 0.31; probe capture 0.37 on the 63 frames in 100 that have one; hair depth maps 0.19. Frame generation off (`005209`): frame 13.47 = `gpu_renderer_ms` 13.47. Detail range 0 (`005243` against `005308`): 12.10 against 12.39, depth 1.34 to 0.94. **Avatars in full are the largest lever a setting has**: 4 in full (`005123`) `gpu_renderer_ms` 11.77 against 14.09, opaque 6.64 to 4.77, blended 1.89 to 1.40, 17.4 M to 10.4 M triangles, `cpu_record_ms` 9.28 to 8.18, `avatar_worker_ms` 4.99 to 2.31. And which twelve they are moves the frame as much: after the count went to 1 and back to 12 another twelve were in full and the baseline was 12.39, not 14.05 (skinned draws 2,180 to 1,560). **Not measured here**: the probe changes (not alternated), the texture budget and trim (the budget is not full here), the loading fixes (no arrival capture). Not controlled: the person was using the machine, so the `foreground` column is 1, 0 or between from run to run (the frame differs by 2 ms with it; `gpu_renderer_ms` and the stage timers are what is compared); avatars came and went (102 to 107); single runs but for the baseline (14.09, 14.05 before the count of avatars in full was changed, 12.39 after); `005134` (1 in full) and `004926` were taken while the scene settled and are not used; `005256` (avatar detail 1) showed no change of counts in 4 s and is not a measurement of it.
- **Fixes from the day's findings, built while the person was away (2026-12-06, built, checked offline only, none of it measured in-world yet): the shadow rings, the probes' shadow map, the texture budget, two interface layouts and four causes of long frames while loading.** Each is a change of what is done, not a tuning, and none is a win until a capture at `templemore-stress` says so. **Shadow rings** (`settle_caster`, `src/renderer.cpp`): an avatar's parts are posed on every frame, so one avatar past the first ring's radius had the second and third rings drawn again at every interval (the `small_casters` 16 run above: 0.67 ms of the frame when no ring is redrawn). Past the first ring an avatar now gives the ring its place, a cell of one metre in the second ring and two in the third, as part of the ring's key: the ring is drawn again when an avatar leaves its cell, and for a pose alone only at the eight-interval refresh. `debug.shadow_ring_avatars` false is the old rule. To measure: alternating runs of the switch, `shadow_ring_drawn`, `gpu_shadow_rings_ms`, `gpu_shadow_depth_ms`; to look at: a dancer's shadow 64 m and more away holds its pose for up to eight intervals. **The probes' shadow map** (the caster loop in `Renderer::draw`): it was 18.8 M triangles on one frame of each capture, 1.4 ms on that frame. A caster is left out when it is under `graphics.probes.small_objects` texels of a face at the distance of its shadow's line from the probe, and a static probe's map leaves out what moves (skinned, animated, avatars' parts), which its faces already did not draw. To measure: `shadow_2_triangles` on capture frames, the frame's p95. **The texture budget** (`src/texture_budget.h`, `WorldScene::trim_textures` and `update_texture_visibility`, `src/asset_cache.h`): with the budget full the ready count never held still (41,024 then 35,916). Four causes found by reading: the budget took every step down of what the adapter offers at once and none back up short of a thirty-second of itself, so it settled on the lowest value seen and gave up resident textures for it (now it comes down under what is held only when the target is a thirty-second under that); an evicted texture out of view was fetched again as soon as its own bytes fitted, taking the room the trim had just made (now it waits for a sixteenth of the budget or 256 MiB spare); `trim_textures` walked and sorted every texture on every frame at a full budget (11.4% of the application thread: now the candidates are listed once, a partial sort, and it runs again after 100 ms unless it freed something or a refusal asks for room); and entries still loading sat at the front of the cache's least-recently-used list, where every eviction walked past all of them (now they join the list when published). To measure: budget less live bytes off zero, `settle` no longer timing out, the ready count still, `trim_textures` gone from `sample_threads`. **A risk to check**: turning round in a crowded place now decodes what was evicted when it comes into view, not before. **Interface layout** (`ui_context_ms` median 1.4, p95 5.7 with nothing open): the voice meter's fill wrote a width on every frame the microphone's level changed, a quarter to six in ten of all frames, each a layout of the whole HUD, with Settings closed (`Ui::set_voice` now meters only while Settings > Voice shows); every chat line rebuilt the transcript of a closed chat history window (`render_chat` marks it stale and it is rebuilt when opened). Left for a look in the viewer first: the minimap's dots (made again each update; a patch that keeps and moves them exists) and the nameplates' attribute writes. **Long frames while loading** (`213827` above; all four from reading and one sampled thread, the estimates the reader's): (1) a mesh's rank, which orders skin overrides, was its place among every avatar's meshes, so each mesh that arrived or left changed the rank of all after it and every avatar wearing one rebuilt its parts: an arrival rebuilt everyone present (`avatar_preparation_ms`, `avatar_worker_ms`, `overlap_avatar_wait_ms`). The rank is now a mesh's place among its own avatar's (`src/avatar_frame.cpp`; same order within an avatar, which is all `apply_skin_overrides` reads; replays keep `asset_order`). (2) `Cache::evict` started its walk again for each victim, under the lock every snapshot takes: a publish that evicted a hundred images past thousands in use held it for tens of milliseconds, which is what `ParticleTextures::update` (70 ms twice) and the texture batch waited on. One walk now. (3) The texture batch (64 a frame in `WorldScene::update`) scans each arrived image and starts its upload on the application thread; it now stops after 2 ms (never before four) and the rest go back to the head of the queue. (4) A fetch worker woken with the reservation full walked the whole fetch queue, thousands long, under the pipeline's lock that every request and cancel takes; it now looks only when the smallest queued fetch would fit (`fetch_floor_`, `src/asset_pipeline.cpp`). To measure: an arrival capture as `213827`, frames over 25 and 40 ms, `particles_ms` and `overlap_world_ms` maxima, and that textures arrive no slower (time to an empty queue). **Also**: the agent pipe's number check compares as the setting holds it, so 0.1 is accepted where a range starts at 0.1f (`src/agent_settings.cpp`). **Offline**: the build links with no errors; the replay's last frame (`m3.events`, 240 frames, 1280x720) is within 1 of 255 of the frame the build before these changes made; a replay viewer with the HUD (`--fps-hud`) runs at 3.62 ms a frame (`20261206-230340`), its log clean, and exits 0; `--probe-benchmark 6` draws 6,698 of its 9,000 cubes into the probe's shadow map; `graphics.probes.dynamic_interval` takes 0.1. The replay has no avatars, no full budget and no arrival, so the rings, the avatar rank, the budget and the loading changes are not exercised by anything offline: they are read and built, no more. **Not built**: simplified shadow meshes for world objects (the largest shadow cost left, about 17.5 M triangles a frame; an estimate of 0.5 ms), the impostor captures (two a frame, 0.65 ms of the render thread and 0.24 of GPU, and they run with Freeze world on) and the static probes' ten-second recapture as a setting. **`graphics.shadows.cache_middle` is now on by default** (the person asked for the better of the two to be set: 0.75 ms of GPU measured below, for shadows of what moves 16 to 64 m away lagging four frames; `ShadowSettings`, the Settings toggle's default, and the person's saved preference, which held false). Its measurement was one pair in the background; repeat it with the other pairs.
- **Reflection probes draw less (2026-12-06, built and measured in-world: probe triangles 5.7 to 5.95 M a frame down to 0.85 to 1.0 M, a face on 28 to 40 frames in 100 where it was every frame, about half a millisecond of GPU a frame): a probe's faces reach 64 m and not the draw distance, leave out what is under 2 texels of a face, and the probes that hold avatars are captured one at a time, half a second from the start of one capture to the start of the next.** `ProbeSettings` (`src/probe_settings.h`), keys `graphics.probes.distance` (16 to 256 m, 64), `graphics.probes.small_objects` (0 to 8 texels of the 128 across a face, 2), `graphics.probes.dynamic_interval` (0.1 to 2 s, 0.5; a gap between captures among all such probes, the one nearest the camera soonest, `ReflectionProbes::begin`), three sliders under Settings > Reflections, the manifest's `probe_settings`; 256 / 0 / 0.1 is what was drawn before. The probe's shadow map covers the same range as its faces (`shadows::fit_probe`), a change of any of the three has the static probes captured again, and Reset on the Reflections page puts them back. Why these: at `templemore-stress` the faces were 5.5 M triangles a frame and 1.19 ms of the frame (the bullet below), each face drew the whole 256 m of the scene into 128 texels, and the dynamic probe had a face drawn on nine frames in ten. **Offline** (`--probe-benchmark 6` on the replay, the new build against the one before): a face draws 571 objects where it drew 1,376, 0.007 M triangles where it drew 0.017 M; the three settings list and set through the agent pipe and the sliders load. **In-world, first build** (the interval still one for each probe; `templemore-stress`, frozen, foreground, 29 avatars; old `214804`, new `214739`, `214948`): probe triangles 5.92 M to 2.15 to 2.29 M a frame, `gpu_probe_capture_ms` mean 0.70 to 0.42 to 0.44, `gpu_scene_ms` mean 11.73 to 11.44 to 11.54, but a face still on every frame at 0.5 s as at 0.1: about six of the sixteen probes there hold avatars, a capture is twelve frames (0.165 s), so they ran back to back whatever the interval; at 2.0 s for each (`215012`) a face on 64 frames in 100. **So the interval became a gap between such captures** (second build, after a restart: 45 avatars, the viewer in the background throughout, alternating 8 s runs): the full old behaviour (`221324`) 5.95 M probe triangles, a face on every frame, `gpu_probe_capture_ms` mean 0.69, `shadow_2` 1.55 M, `gpu_scene_ms` mean 11.06, frame median 11.85; 64 m and 2 texels with the gap at 0.1, which is back to back (`221138`, `221206`) 2.7 M, 0.42 to 0.44, 1.48 M, `gpu_scene_ms` 10.73 in the quieter run; the defaults (`221151`, `221248`, `221344`) 0.85 to 0.99 M, a face on 28 to 40 frames in 100, 0.13 to 0.16, `shadow_2` 0.40 to 0.59 M, `gpu_scene_ms` 10.49, 10.53 and 10.99, frame median 11.20, 11.38 and 11.73. The probe passes' own timers fall by 0.56 ms of capture and 0.07 of visibility lists; the frame's fall is 0.1 to 0.6 ms from run to run, because the person was using the machine: runs differ by 0.3 to 0.5 ms with nothing changed (`221344` has one slow second and an opaque pass 0.3 ms over the others), `221227` (old) changed focus part way and is not used, `221122` was taken while textures were still settling. Call it half a millisecond until a quiet machine says otherwise. **Focus, with DLSS frame generation**: `frames.csv` has a `foreground` column; with the viewer in the background the frame is `gpu_renderer_ms` plus 0.6 ms (12.6 to 12.7 ms at 29 avatars), in the foreground plus 1.9 (13.7 to 14.0), the reverse of the 2026-12-04 finding without frame generation, so pairs are compared only within one state. **To look at**: reflections on shiny surfaces more than 64 m from their probe's contents now show sky where they showed far buildings, and an avatar's reflection in a dynamic probe follows it at two captures a second. **Shadows, sized and not built** (same spot and state as the bullet below, single runs against baseline `211033`, 13.98 ms): `graphics.shadows.small_casters` 4 to 16 (`211043`) 13.30 ms (-0.67), GPU 11.85 to 11.26, because no ring is then redrawn (`shadow_ring_drawn` 2 to 0, `gpu_shadow_rings_ms` 0.54 to 0.23, `gpu_shadow_depth_ms` 1.80 to 1.61): the ring redraw is set off by any skinned instance past the ring's core, and at 16 texels none is left; detail range 1.5 to 0 (`211054`) 13.63 (-0.34), `gpu_shadow_depth_ms` 1.54. **Avatars' share**: all in full (`211251`, `max_full_avatars` 0) 14.81 ms, one in full (`211304`) 11.89 ms, GPU 12.54 to 9.85; the twelve in full at the default are 9.5 M of the 24.7 M main-view triangles and 3.8 M of cascade 0's 12.2 M, so about 17.5 M of the 24 M shadow triangles a frame are static world objects. **What is left for shadows** is those static casters: a second, simplified index range for each world mesh that only the shadow passes draw (an estimate of 0.5 ms, more fields in the 112-byte `indirect::Draw`, and more index pages where 4,515 meshes already wait for one), proposed and not started; **`graphics.shadows.cache_middle` on** (the 16 to 64 m cascade from a cached ring; background, frozen, 29 avatars, `215224` off, `215312` on, `215332` off again in mixed focus): frame 12.72 to 11.90 ms, `gpu_renderer_ms` 12.06 to 11.32 (and 12.10 off again), `gpu_shadow_depth_ms` 1.81 to 1.20, `gpu_shadow_rings_ms` 0.34 to 0.55, cascade 1's 6.93 M triangles a frame gone: 0.75 ms of GPU for shadows of what moves 16 to 64 m away being as old as the ring's last drawing (four frames at the default interval). It is the largest shadow saving found that needs no code; whether it becomes the default is the person's to say after looking at it. **Hitches while loading** (`213827`, 12 s on arrival with 28,000 textures queued): 60 of 681 frames over 25 ms, 16 over 40, the worst 100 ms, 2.2 s of the 12 over the median; none of it the renderer's. On the long frames the excess is `overlap_world_ms` (the world update beside the draw, 20 to 60 ms at a time), `avatar_preparation_ms` and `avatar_worker_ms` (42 ms when an outfit lands), `overlap_avatar_wait_ms`, and `particles_ms`, which twice took 70 ms on the application thread (`ParticleTextures::update` or the placing before it; not sampled, the sampler's four busiest threads were the outfit thread at 97% of a core in `mesh::skin_depth` and three texture decoders). After loading the ready count never holds still (41,024 then 35,916 with empty queues): the texture budget is full and textures are evicted and fetched again, so `settle` times out there. Not looked into further. Not controlled: single runs; `211251` and `211304` are a pair of their own, not against `211033`.
- **The same place, one feature off at a time (2026-12-06, measured through the agent pipe, nothing changed in the code): the 13.65 ms frame is 11.55 ms of scene on the GPU and 1.93 ms of frame generation, with the CPU 2.5 ms behind at about 11.** Spot `templemore-stress` (Templemore City, the person's own stress view, 3 m from the captures in the bullet below), 3440x1417 at 0.5, DLSS, DLSS frame generation 2x, VSync off, foreground, loading settled, Freeze world on, the camera held, 33 avatars, 12 in full, 18,580 instances in view, 24.7 M main-view triangles, 23.2 M shadow triangles, 5.5 M probe triangles a frame; alternating runs of 4 to 5 s, medians. **Baselines** 13.68, 13.65, 13.62, 13.77 ms (`210110`, `210135`, `210222`, `210258`): `gpu_renderer_ms` 11.51 to 11.65, `cpu_record_ms` 9.6 to 10.1, `cpu_app_prepare_ms` 1.1, 1.1 to 1.6 ms waited after Present. **Frame generation off** (`210123`): 11.74 ms, 85 a second, the GPU's 11.59 with nothing waited, so the gap `gpu_renderer_ms` does not count is frame generation's, 1.93 ms a drawn frame. **Reflection probes off** (`210210`): 12.46 ms (-1.19), GPU 10.61 (the capture 0.70, opaque -0.23, the rest its lists), `cpu_record_ms` -0.45, and the frame's p95 12.9 where the baselines have 14.5 to 15.1: 16 probes, a dynamic probe's face on nine frames in ten. **Sun shadows off** (`210245`): 10.99 ms, GPU 8.82 (-2.7: depth 1.71, rings 0.38, opaque -0.37, the lists), `cpu_record_ms` -0.6 to -1.0, and the frame is then the CPU's. **Shadow Distance 64** (`210234`): 13.19 (-0.43, the rings and their list). **DLSS off, the viewer's own resolve** (`210311`): 13.02 (-0.65), `gpu_taa_resolve_ms` 0.84 to 0.23. **Object detail 4 to 2** (`210340`): 12.12 ms, GPU 10.23 (-1.3: opaque -0.63, shadow depth -0.40, rings -0.11, probes -0.10), main-view triangles 24.7 M to 16.1 M, shadow 23.2 M to 14.2 M; **to 1** (`210422`): 11.53 ms, GPU 9.29, 12.2 M and 9.3 M; both then CPU-bound (nothing waited). **The opaque pass, 4.94 ms** (`debug.opaque_shading` and `debug.opaque_hidden` false, `210146`, `210157`; only `gpu_opaque_ms` means anything in those): geometry alone 1.61 ms for the 24.7 M triangles, lighting what shows 2.79 (2.3 ns for each of 1.2 M pixels, as at Mindful Cove), lighting what is later covered 0.54. So the guess in the bullet below that the pass is bound by triangles is a third right: a depth pass is still not worth building, and geometry is 1.6 ms of 4.9. **What it says**: no one thing holds the frame. The GPU's side is the sun's shadows (2.7 ms, 23 M triangles a frame, 9 M of them in cascade 0), frame generation (1.9), the lighting of what shows (2.8), the opaque geometry (1.6), the probes (1.2 of frame), blended faces (0.95), DLSS over the resolve (0.6); and any 2.5 ms off the GPU meets the render thread at 9.6 to 10 ms plus 1.1 of application preparation. **Likely gains, not built**: shadow casters and probe faces drawn from a lower level of detail or with a size cull (object detail 2 alone took a quarter off shadow depth and a seventh off the probes), fewer dynamic probe faces a second, and level of detail that follows the render scale. Not controlled: single runs of each feature, only the baseline repeated; after the object detail runs the meshes had not all come back (`210442`: 13.21 ms with 21.5 M triangles; unfrozen `210640`: 13.51 with 22.3 M and 26 avatars), so those two are not baselines; with Freeze world on, 2 impostors were still captured on every frame, 14 avatar jobs ran and a shadow ring was redrawn on every frame, which the freeze was expected to stop (not looked into; the same in every run).
- **A busy place at 60 to 70 drawn frames a second with DLSS and DLSS frame generation 2x (2026-12-06, the person's two captures, read only, nothing changed): while it loads the frame is the render thread's, once loaded it is the GPU's, and nothing found is one regression.** RTX 5090, i9-13900K (24 cores, no hyper-threading), 3440x1417 at scale 0.5, VSync off, foreground, 31 to 33 avatars, 12 in full, 27,000 to 30,000 instances of which 17,000 to 19,000 are in view, 19.4 M main-view triangles, 21.6 M shadow triangles, 6.3 M probe triangles a frame on average. **Loading** (`20261206-204016`, 538 frames; 10,600 fetches queued and growing, 8 decoders busy, `world_iteration_ms` 40): frame 15.96 ms, `cpu_record_ms` 11.97, `cpu_app_prepare_ms` 2.23, `gpu_renderer_ms` 12.21, nothing waited for after Present (0.06 ms): CPU-bound. **Loaded** (`20261206-205019`, 393 frames, the camera 3 m away; nothing queued): frame 14.17 ms (70.6 a second), `cpu_record_ms` 9.44, `cpu_app_prepare_ms` 1.18, `gpu_renderer_ms` 12.10, and 2.7 ms waited: `cpu_present_ms` 0.84 and 1.84 after Present that no timer covers, which is where `begin_latency_frame` (Reflex's sleep) runs at the top of the loop. So loaded it is GPU-bound: the scene's 12.1 ms and about 2 ms a drawn frame that `gpu_renderer_ms` does not count, taken to be frame generation (the morning's lighter capture `111320` has the same gap: frame 7.36, GPU 5.68, 1.8 waited). Not confirmed with frame generation off. **The render thread is not slower per instance than before**: 0.42 us a prepared instance loaded (9.44 ms for 22,268) against 0.52 at Christmas Expo (`20261129-225803`: 5.92 ms for 11,467, 7,487 in view); this view simply holds 2.5 times the instances in view. Loading costs it 2.5 ms and the application's preparation 1.0 with a tenth fewer instances. **GPU, loaded, means a frame**: opaque 5.66, sun shadow depth 2.03, blended 0.98, DLSS 0.84 (the resolve was 0.19 to 0.44), probe capture 0.77 (16 probes; a dynamic probe's face on nine frames in ten), shadow rings 0.42, five visibility lists 0.1 each, tone map 0.24, hair depth maps 0.21. At 16 triangles a pixel (19.4 M on 1.2 M pixels, object detail 4, avatar detail 2) the opaque pass is taken to be bound by triangles, not pixels; not measured (`debug.opaque_shading` false gives the geometry alone). **Memory**: the texture budget is full in both (19.2 of 19.2 GB loaded, 22,534 textures, `detail_cap` fallen to 256, 3,970 textures in view that want 2048 hold less) and the index pages are over theirs (649 MB held against 613: 4,515 meshes wait for a page, 6,133 instances in a view have none; no direct fallbacks but 148 in the projector tiles; what that costs is not established). **Thread samples of the same viewer while loading** (15 s, `tools/sample_threads.py`): the application thread spends 11.4% in `WorldScene::trim_textures`, which walks every texture on every frame while the budget is full (its skip needs room), 10.4% in `update_texture_visibility` and 19.8% in `Ui::update_layout`; the render thread 10.4% in `prepare_impostors` (`impostor_prepare_ms` 1.3 to 1.6: every part of every posed avatar examined each frame, 18 to 20 avatars' bounds rebuilt, a `shared_ptr` copy of each part's skin), 21% inside `ForkJoin::finish` of which about 5% asleep or spinning for the workers, 4% in `Ui::render`, and 14% waiting for the application thread between draws; the outfit thread is at 99% of a core (below normal priority). **Spikes loaded**: 3 frames of 392 over 20 ms, the worst 30.6 ms with `overlap_layout_ms` 21.5 (`ui_context_ms` median 1.4, p95 5.7). **Next, in order of likely gain**: (1) at this spot, alternating captures of frame generation off/on, object detail 4/2, probes off/on, sun shadow Distance 256/64 and `debug.opaque_shading`, to say which of opaque geometry, shadow triangles and frame generation the 14.2 ms is; (2) level of detail that follows the pixels a mesh covers at the render scale; (3) on the CPU for when the GPU is no longer the limit or the place is loading: `trim_textures` at a full budget, the impostor examine for avatars in full, the interface's layout every frame. Not controlled: the two captures are 10 minutes and 3 m apart, single runs; the samples were taken some minutes after the first capture.
- **NVIDIA DLSS frame generation beside AMD FSR (2026-12-06, built, uncommitted, checked offline only, not measured).** Settings > Resolution > Generator (`graphics.frame_generator`, `--frame-generator`): AMD FSR or NVIDIA DLSS 2x/3x/4x/6x through Streamline with Reflex, falling back to FSR where DLSS-G cannot run. Design and what was checked: [DLSS](../dlss.md#frame-generation). Next: look at it in-world, then measure drawn and shown rates against FSR.
- **NVIDIA DLSS in place of the TAA resolve (2026-12-06, built, uncommitted, checked offline only, not measured).** Settings > Antialiasing > NVIDIA DLSS (`graphics.dlss`, `--dlss`): DLAA without resolution scaling, otherwise the render scale picks the mode (new choices 67% and 58% for Quality and Balanced). One input pass (`shaders/dlss.hlsl`) turns what the resolve reads into DLSS's motion (sky and leading blended layers included), depth, bias mask and exposure; DLSS writes the resolved image where the resolve did, in `taa_resolve`. Photo mode's cut-out and lens keep the resolve. Offline replay (`m3.events`, 1280×720, RTX 5090): it starts, runs every frame at 67% (Quality) and 100% (DLAA), and its still image is sharper than the resolve's at the same scale. Owed: a look in motion where the resolve ghosts (hair, blended faces, water), and alternating captures against the resolve. [dlss.md](../dlss.md). The other GPU ideas after it are in [gpu-ideas.md](gpu-ideas.md).
- **Variable-rate shading of the opaque faces: built, a setting, not yet measured in-world (2026-12-06).** **Second version, same day, after the person saw it in-world ("some things render at what looks like lower resolution"), written and not yet built:** (1) the first version measured only within 2 x 2 blocks, which come out flat once shaded 2 x 2, so a tile once coarse stayed coarse; the pass now also measures between neighbouring blocks (halved to a pixel's step) and takes the larger. (2) The temporal opaque shaders (`ps_temporal`, `ps_temporal_skin`) sample material maps a mip step sharper in a coarse pixel (`materialBias` from `coarse_bias`: the derivative of `SV_Position` is 2 there, so no shader model 6.4 or VRS tier is needed), so the TAA jitter can bring the detail back. (3) Tiles with skin in the last frame (`SkinShading::surface` alpha) stay per pixel; a per-triangle rate for rigged meshes (`SV_ShadingRate` from the vertex shader) was not used, as it needs tier 2 in every pipeline that shares those vertex shaders. (4) With the setting on the scene draws at full resolution though resolution scaling is on (TAA still runs), unless DLSS is on. First version follows. The opaque pass is almost all per-pixel lighting (5.48 of 6.59 ms at Mindful Cove, 2026-12-04), which is what VRS cuts. Settings > Graphics > Resolution > Variable rate shading (`graphics.variable_rate_shading`, off by default) and Coarse below (`graphics.shading_rate_threshold`, 0.01 to 0.1, default 0.02). At the end of `transparent`, `shaders/opaque_rate.hlsl` reads the scene as drawn and, per tile of the shading rate image (16 px here), sets half rate across where pixels side by side differed on average by less than the threshold, half rate down likewise, in shown brightness (luminance times the exposure, `l/(1+l)`, square root). The next frame's main-view opaque faces (indirect and direct, skin targets included) draw into copies of their framebuffers with the image attached (`Renderer::ShadingRates`), image combiner on Override. Rates lag a frame; no reprojection. Not for blended faces (they keep `debug.blend_coarse`), shadow maps, probes or a cut-out avatar. Masked cut-outs and avatars are not kept at full rate: a coarse pixel's discard drops its whole block. **Offline check** (replay, 1280x720, unfocused, 76 frames each): `gpu_opaque_ms` 0.041 off, 0.029 on at threshold 0.1; the rate pass about 0.004 ms. Without TAA, 94% of the terrain's 2x2 blocks are uniform on against 70% off, and the picture differs by 0.22 of 255. **Estimate in-world**: 0.5 to 1.5 ms at Mindful Cove. **Next**: alternating captures at `mindful-cove-stress` off/on at 0.02 and 0.05, and look at faces, foliage cut-outs and text on prims.
- **Infinity View, a frozen lake among trees (2026-12-05): the blended cost is sheets of falling snow and light, not foliage. Far cutouts were built, moved almost nothing here or at Mindful Cove, and were taken out again; nothing tried made the sheets cheaper.** Spot `infinity-view-ice`, 3440×1417 at 0.75, VSync off, live, world frozen, the viewer in the foreground, single runs of 3 to 6 s. Baseline (`105134`): frame 11.56 ms, blended 5.88 (composite 0.48), opaque 3.31; 66.6 M fragments offered (24 a pixel), 22.3 M stored (8 a pixel: the half of the 16 layers that faint fragments may take), 425 blended faces and 228 k triangles in view.
  - **Far cutouts: built, measured, no gain, removed (2026-12-05).** A blended face in the world with no transparency of its own and no glow, whose map was clear or solid nearly everywhere, on an object wholly past a distance, was put by `visibility.hlsl` in a fourth list drawn with the opaque faces; each texel was kept or dropped against a threshold that changed by pixel and by frame, which temporal antialiasing averaged. It had a Settings page (Graphics > Transparency) with the distance and how soft a map might be. Here, off / 48 m and 25% / 4 m and 100% (`103111`, `103120`, `103137`): frame 11.35 / 11.21 / 11.26, blended 5.77 / 5.37 / 5.28, opaque 3.29 / 3.58 / 3.71, faces taken 0 / 57 / 108, fragments 66.6 / 65.6 / 65.2 M. The opaque lit shader kept its speed with the test in it (replay, 0.322 ms with, 0.327 without). Most of the region's foliage is cut out already (2,293 authored masks, 395 automatic). How it looked in motion was never checked. **At Mindful Cove it was no gain at any setting** (the person's view, live, not frozen, alternating 4 s runs, `115256` to `115423`): off 10.14 to 10.53 ms over four runs (opaque 5.53 to 5.78, blended 2.21 to 2.33, 3.65 M fragments, 1,101 blended faces); 48 m and 25% 10.20 and 10.61 (opaque 6.02 and 6.16, blended 1.96 and 1.99; 493 faces and 289 k triangles taken, which held only 0.15 M of the fragments); 16 m and 25% 10.70 (opaque 6.44, blended 1.73); 4 m and 100% 10.43 (opaque 7.24, blended 0.68, 0.41 M fragments left). What it took off the blended faces it added to the opaque pass, about one for one: a fragment that shows is lit either way, and far foliage is many triangles on few pixels, which neither pass avoids. No fault was found in it. **Neither Aurora nor Firestorm does anything of the kind** (their source read the same day; nothing built or run). Firestorm draws blended faces as Linden Lab's viewer does, almost line for line: octree groups sorted back to front, lit forward with one sun-shadow sample, a fragment under 0.004 alpha discarded, impostors for avatars only, nothing that changes with distance. Aurora sorts faces into opaque, cutout and blended as Linden Lab does and blends through per-pixel lists like these, again with nothing that changes with distance. What Aurora adds is here already or was measured as not worth building: depth that rejects what lies behind near-opaque cover (the cover pass and the hidden exit do it), a depth pass before the cutouts so that each is lit once (the opaque pass's overdraw is 0.89 ms of 6.59 at Mindful Cove), and faint fragments summed unstored into one layer, which lights every one of them where the tail lights none. What they have and Prism does not: tiny objects left out of the main view by their size on screen (Aurora under 1.5 pixels, any object; Linden Lab under 16, moving or attached linksets), found here only for shadow casters and not measured; mip levels that keep a cutout map's cover, so far foliage does not thin (Aurora; looks, not speed); and the glow of a face too faint to see (below, "Not done"). The code is gone; the diagnostic below and the `blended_faces` and `blended_triangles` capture fields stay. After it the opaque lit shader is still on its fast step (replay, 0.30 ms, `124046`); the blended shaders compile from the same source as before, the test having been outside them.
  - **What the fragments are** (`graphics.transparency.skip_classes` and `skip_range`; [captures](captures.md), "Exact transparency"). Leaving out the glowing faces takes the fragments to 3.0 M and blended to 1.21 ms (`105148`); the faces see-through as a whole, 2.2 M and 1.05 ms (`105144`); those with no soft base map, 4.1 M and 1.39 ms (`105157`). They are largely the same faces: 180 of them, 8.4 k triangles. Worn faces: no change (199 k of the triangles, next to no fragments). Soft-edged maps on things in the world, what far cutouts took: 1.1 M and 0.5 ms (`105206`). Of the glowing ones, 14 faces on objects that come within 1 m of the camera make 39 M (`105329`) and those wholly past 24 m make 19.6 M (`105322`). In a picture they are the falling snow's flecks, the halo round a lantern, and a haze of about one level in 255.
  - **Tried.** A blended fragment under 0.004 alpha treated as clear, as the old viewer discards it (`MINIMUM_ALPHA`, `lldrawpoolalpha.cpp`): stored 22.3 M to 4.3 M and the composite 0.48 to 0.22 ms, but blended 5.88 to 7.70 and the frame 13.15 (`105919`), because the 2 by 2 shading of deep, even tiles stopped applying; taken out again. That shading is worth 4.2 ms here (`debug.blend_coarse` false: frame 15.54, blended 9.92, `112037`). A face whose own alpha is under 0.004 drawn as nothing (`material::clear_alpha`, `WorldScene::bind_surfaces`; kept, it is what the old viewer's colour pass shows): 133 fewer blended faces in view, the same fragments, frame 11.41 (`111728`), so the sheets are faint through their maps, not their own alpha. Without the cover pass (`--no-oit-cover`): blended 4.90, frame 10.47 (`111903`), so 0.9 ms is that pass, which these faces can never pass; leaving it before the map is read (`ps_oit_depth`) moved 0.6 ms from blended to opaque and nothing off the frame (`112617`), so the cost is the rasterising, not the map; taken out. The offered count's atomic add costs nothing (`112317`).
  - **Not done.** Keeping faces that are see-through as a whole out of the cover pass's lists (up to 0.9 ms here). The old viewer draws the glow of a face too faint to see (its emissive pass, `renderEmissives`); Prism draws nothing for such a face, before and after this. The planar reflection is as measured: off / on / off 12.11 / 15.38 / 11.97 ms (`095036`, `095053`, `095108`), `gpu_water_reflection_ms` 3.38; a switch that leaves the blended faces out of the mirrored view, and not drawing the reflection for water under near-opaque cover, are still to do.
  - Not controlled: single runs; each relaunch is a new login (the baseline was 11.35 to 11.59 ms over five launches).
- **Sun shadows: casters whose shadow the view cannot receive are left out of its maps, and shadows reach 256 m from maps drawn a part a frame (2026-12-04, built, uncommitted; measured: 0.32 ms off a 14.5 ms frame at Mindful Cove with nothing moving, 0.22 with the world live, and shadows to 256 m where they ended at 64).** **The view cull.** Each sun map took every caster inside its whole stable square (cascade 1's is 202 m across at 21:9), though the view receives on a fraction of it. `shadows::Receivers` now holds the outline, seen from the sun, of where shadows are received (the view frustum to 64 m of depth, and the water's mirrored view when its reflection is drawn), and a caster outside it by more than a penumbra and four texels, or farther from the sun than the lowest receiver, leaves the cascades and the detail map (`settle_caster` in `Renderer::draw`). At `mindful-cove-stress`, world frozen (`231144` against `231148`, the agent switch `debug.shadow_reach` false): cascade 0 975 casters and 1.04 M triangles to 561 and 0.62 M, cascade 1 5,727 and 3.47 M to 1,514 and 1.00 M, the detail map 212 and 0.92 M to 163 and 0.87 M; 5.43 M triangles to 2.48 M, 5,483 casters left out (`shadow_reach_culled`). Those counts were taken while another game used the GPU; the timings below were taken alone. The visibility lists do not change (0.07 each: they walk the whole object table). The picture is the same pixel for pixel in the offline replay at three poses, one with a caster out of view and its shadow in it; with the scene behind the camera all 8 casters are left out. **Cached rings.** Past the view's own maps the shadows come from squares centred on the camera, 128 and 256 m in radius (`shadows::ring_radius`, 2048 texels each: 16 and 31 cm), which are not drawn every frame: a ring is drawn again when the camera has moved half its slack (an eighth of its radius), the sun a quarter of a degree, or, its interval passed (Settings > Shadows > Distant update interval, 4 frames, doubled each ring out), when its casters changed or one moved; and then into a spare layer, a part of its casters a frame (half the interval's frames, 16 at most), swapped in when complete. So the sun's shadows reach 256 m where they ended at 64 (Shadows > Distance, 64 to 256). At the spot with avatars moving (`231242`): the 128 m ring holds 5,944 casters and 3.65 M triangles and is drawn in 4 parts in 4 of every 8 frames, 0.45 M triangles a frame, `gpu_shadow_rings_ms` 0.15 a part and 0.11 a frame of the capture, its list 0.055; the 256 m ring was left alone (its movers are near the camera, where the view's own maps serve). With the world frozen neither ring is drawn at all (`231144`). In one frame instead (`debug.shadow_ring_parts` false, `231251`) the ring is 3.65 M triangles and 1.12 ms in that frame. No capacity failures. **Caching 16 to 64 m as well** (Shadows > Cache 16 to 64 m, off by default; `231246`): cascade 1 is not drawn and a 64 m ring (8 cm a texel against 2.5) of 5,015 casters and 3.27 M triangles takes its place, in 2 parts every 4 frames: 0.82 M triangles a frame against the 1.00 M the culled cascade draws each frame. Little to gain while anything moves, for shadows that lag by up to four frames; it is there to measure. **Timings, the viewer alone on the GPU and in the foreground** (`mindful-cove-stress`, the person's settings of the day: 6 search samples, smallest caster 16; alternating 4 s captures `004047` to `004305` of 2026-12-05 UTC, medians). World frozen: 14.50 ms a frame with the old behaviour (`debug.shadow_reach` false, Distance 64; 14.50 and 14.49) and 14.18 with the defaults (14.16, 14.19, 14.18): 0.32 ms less, with shadows to 256 m. World live: 14.50 against 14.28 (two pairs, each within 0.01). By feature, world frozen: the view cull is 0.39 ms (Distance 256 with the cull off 14.57; `gpu_shadow_depth_ms` 1.137 to 0.734; 5.61 M shadow triangles a frame to 2.46 M, 5,255 casters left out). The rings to 256 m cost 0.06 ms while nothing moves (Distance 64 14.12, 128 14.17, 256 14.18: the far receivers' lookups, `gpu_opaque_ms` 6.84 to 6.90) and 0.16 with the world live, where the 128 m ring is redrawn in half the frames (`gpu_shadow_rings_ms` 0.073 a frame of the capture, its list 0.036, 0.030 of CPU recording; 0.48 M triangles a frame). Every ring every interval though nothing changed (`debug.shadow_ring_idle` false): +0.10 ms (0.100 drawing, 0.058 lists). Whole in one frame (`debug.shadow_ring_parts` false): the same median, but the frames that draw a ring carry 0.56 ms and 3.83 M triangles where a part is 0.15 ms and 0.98 M, and the parts cost more in all (0.100 a frame against 0.065: each has its own list and pass). Interval 1: +0.29. Cache 16 to 64 m: 14.07 frozen (cascade 1 not drawn, `gpu_shadow_depth_ms` 0.573) and 14.21 with every ring every interval, so it gains 0.11 ms only while nothing near the camera moves: still off by default. At this afternoon's settings (4 search samples, smallest caster 4) the defaults are 13.90 ms and the old behaviour 14.25, where this afternoon's captures have 14.08 to 14.19 (`215601`). **The lit shader's speed.** The first versions of the rings' lookup made the whole opaque pass a third slower, with shadows on or off (`gpu_opaque_ms` 6.53 to 8.2-8.6; everything else off, the frame went from 8.2 ms to 10.1-10.6), which more than undid the cull, and the next made the transparent pass a tenth slower (4.37 to 4.79). It is not the work done: the driver's compiled shader changes speed in steps with how `sun_cascades` is written (`doc/dynamic-shadows.md`, What the lit shader's speed hangs on). As it is written now the frame with everything else off is 8.08 ms where this afternoon's lookups give 8.21 to 8.35 (`gpu_opaque_ms` 3.14 against 3.20 to 3.28, `gpu_transparent_ms` 3.81 against 3.88): the lit shader is a little faster than before the rings. **Window focus.** A viewer that is not the foreground window runs about 1.1 ms a frame slower in world (16.98 ms focused, 18.07 not, same build and spot), and the offline replay is held to 15 frames a second. A viewer the MCP server launches starts unfocused: bring it forward before a capture, and compare only captures taken in the same state. **Against the old viewer**: four splits to 128 m, each refitted to what is visible and all redrawn every frame, nothing cached. Its refit is why it draws few casters and also why its shadows shimmer as the camera turns; here the maps stay stable and the outline does the culling, and the far range is drawn a part a frame, which is the client performance reason to differ. **Cost in memory**: the sun's array is 8 layers, 128 MiB, where it was 4 and 64. **To compare** (alternating captures): `debug.shadow_reach`; `graphics.shadows.distance` 64, 128, 256; `graphics.shadows.cache_middle`; `graphics.shadows.ring_interval`; `debug.shadow_ring_parts`; `debug.shadow_ring_idle` (false: every ring every interval). The fields are in `captures.md`; the design in `doc/dynamic-shadows.md`. Not controlled in the timings: the feature switches are single 4 s runs (only the old and new behaviour were repeated); the day position was not pinned (it did not change the caster counts here); the avatars present changed between this afternoon and the evening (3.05 M candidate triangles to 3.13 M). Not looked at in world: the rings' borders, a moving sun, shadows in the water's reflection (the replay's water moves, so its pictures cannot be compared); no picture was taken in world, the spot being a club, so the loop's picture was compared in the offline replay only.
- **Where 120 frames a second went at Mindful Cove: the features added since are 5.85 ms of the 13.9, and the blended faces are the largest part of what is left (2026-12-04, measured, one run each; the person remembers a near steady 120 here in the first versions and has 65 to 71 now).** With sun shadows, contact shadows, ambient occlusion, screen-space GI and reflections, skin, hair, the fog volume, the physical sky, the clouds and the water's reflections all off (agent overrides, world frozen), the frame is 8.21 ms, 122 a second, at the person's resolution scale of 0.75 (`215132`, against 14.04 and 14.07, `215126` and `215147`; by stage, lower quartiles): opaque −3.32, shadow depth −1.10, blended −0.48, cloud march −0.22, the three shadow visibility lists −0.21, ambient occlusion −0.14, contact shadows −0.13, hair depth maps −0.08, fog −0.07, GI −0.07. What is left: blended faces 3.87 ms (their composite 0.59 of it), opaque 3.19, antialiasing resolve 0.42, tone map and bloom 0.27, water 0.2. Without resolution scaling and temporal antialiasing as well (scaling came on 2026-11-19), 11.92 ms, 84 a second (`215139`): blended 6.34 (composite 0.90; 39.2 M fragments offered, 16.4 M to the tail), opaque 4.92. So in the bare viewer the blended faces cost more than the opaque pass, and the lighting features hardly touch them (4.36 to 3.87). **Against per-face sorted blending**, which is what ran before exact transparency (2026-11-11; the agent switch `debug.exact_transparency` false, or `--no-oit`), alternating runs of 4 s. With the person's settings the lists 14.08, 14.08 and sorted blending 13.44, 13.45 (`215601`, `215613` against `215607`, `215619`): the lists cost 0.64 ms here (blended −0.42 with the composite's 0.59 in it, antialiasing resolve −0.22). With the features off at scale 0.75, 8.25 against 7.03, 142 a second (`215632`, `215638`): 1.22 (blended −0.99, resolve −0.23; sorted: opaque 3.23, blended 2.90). With the features off, no scaling and no temporal antialiasing, 11.98 against 10.09, 99 a second (`215651`, `215644`): 1.89, all of it in blended (sorted: opaque 4.97, blended 4.49). So exact transparency does add GPU time, most where there is little else in the frame, but it is not where the frames went: the lighting features are nine times it with the person's settings. And the viewer with none of the features and the old blending is 99 a second at the window's full resolution, not 120: lighting each pixel that shows and each blended fragment costs that with no feature on (39.2 M blended fragments on 4.87 M pixels, eight to a pixel). The 120 remembered is the bare frame at scale 0.75 (122), or a lighter scene, or the display's refresh rate with VSync on; no build of that time has been run here to say which. **Which faces blend follows the old viewer** (`LLFace::canRenderAsMask` and `LLImageGL::analyzeAlphaData` there, `material::apply_texture_alpha` and `texture::alpha_is_mask` here): the same test of the image and of the face (no face alpha, no glow, no authored blend mode), and Prism cuts out rigged faces too, which the old viewer always blends. Nothing blends here that would be cut out there. **Smaller things in the bare frame** (single runs at scale 0.75, each added to the one before): reflection probes off 8.12 against 8.25 (`215751` against `215632`: the probe's capture 0.07 and its visibility list 0.04, nothing in opaque, though the lights chosen fall from 23 to 8); the rez effect off 8.02 (`215757`); draw distance lowered to 128 m 7.94 (`215805`; 5,625 draws to 4,261, 3.05 M candidate triangles to 2.67 M). A run of the bare frame before them measured 9.02 (`215745`: opaque 3.77 where `215632` and `215751` both have 3.23, the pose and the draws the same) and is left out as disturbed. **So no single piece of needless work was found**: the frame is the features' sum, and the largest are the sun's shadows (3.25 ms, two bullets below) and whatever else lights the opaque pass. Not controlled: the features-off runs are single runs of 4 s; the blending comparison is two pairs with the person's settings and one pair in each bare setting; the region's day; other programs on the GPU.
- **The opaque pass's overdraw, measured: 0.89 ms of its 6.59 at Mindful Cove, so a depth pass before it is not worth building for the overdraw (2026-12-04).** Two agent switches time the `opaque` stage in other ways and leave the picture and the depth as they were (`renderer.cpp`, the opaque stage in `Renderer::draw`; the retained faces only). `debug.opaque_hidden` false draws the opaque faces once before the timed pass with the depth range's floor raised (2.5 mm further off for each metre from the eye), so the timed pass finds every hidden fragment behind something and lights only what shows: the pass as it would be after a depth pass. `debug.opaque_shading` false runs the timed pass against a depth buffer at the near plane, where no fragment passes, and draws the faces as usual afterwards: the pass's geometry alone. In those runs only `gpu_opaque_ms` means anything; the frame is longer by the untimed draw. **Measured** at the spot `mindful-cove-stress`, world frozen, two rounds of 4 s, medians of `gpu_opaque_ms` (the quartiles within 0.02 of them): as usual 6.59, 6.59, 6.59, 6.60 ms (`213551`, `213600`, `213609`, `213623`); no hidden fragment lit 5.70, 5.70 (`213556`, `213614`); geometry alone 0.221, 0.221 (`213605`, `213619`). **So**: the geometry of the pass, 3.05 M candidate triangles in 5,750 draws, is 0.22 ms (and the depth test does reject before the shader runs, though the shader discards); lighting what shows is 5.48 ms, 2 ns for each of the scene's 2.74 M pixels (resolution scale 0.75), with the cut-outs' and back faces' way to their rejection in it; lighting what something later covers is 0.89 ms, 16 % on top. The near-first order of the draws leaves that little. **A depth pass** would cost the 0.22 ms again and the masked faces' alpha read, and save the 0.89: 0.6 ms at most, 4 % of this frame, for a depth-only variant of every opaque pipeline (rigid, rigged, masked) and positions that must come out the same in both passes. Not built. A shadow mask worked out once per pixel behind such a pass would gain no more: with 16 % overdraw, the sun's shadow is looked for almost only where it shows. **What is left in the opaque pass is the cost of lighting each pixel that shows**, and the number of them: the soft shadow's gathers (about 1.2 ms), the plain shadow (about 0.5), the haze and fog reads (the haze bullet below), the rest of `shade`. Limits: the raised floor lets a hidden fragment through that lies within 2.5 mm a metre behind what shows, so the hidden share is a little over 0.89; this is one view, foliage outdoors; a room of avatars in layered clothes may be otherwise, and the switches stay for measuring it there. Not controlled: 4 s runs; loading had not settled when the runs began (six world outputs queued; 5,745 to 5,751 draws between runs); other programs on the GPU.
- **Rejected fragments leave before the lighting, and legacy faces turned from the sun do not look for its shadow: about 0.83 ms off a 14.9 ms frame at Mindful Cove, the picture unchanged (2026-12-04, measured).** Looking for what soft sun shadows cost showed two things `shade` did for nothing. The main view's opaque pipelines rasterize both sides of every face (no culling), and a rejected fragment (the back of a single-sided face, the cut-out part of a masked one) was dropped only after all of its lighting had run, the soft shadow's gathers included. And every lit fragment looked for the sun's shadow, though on a legacy material whose shading normal is turned from the sun nothing uses it: the diffuse term is the smaller of the cosine and the shadow, and the highlight is zero there. Now (`scene.hlsl`, `shade`) a rejected back face leaves at the top in every view, as the lists' faces already did; a quad whose four fragments are all rejected leaves before the lighting (quad reads, as `quad_all`; a quad that is partly kept goes on, so the derivatives stay sound); and a legacy face turned from the sun does not call `sun_light` (hair still does, for the light through it). The agent switches `debug.reject_early` and `debug.sun_skip` false put back what ran before. **Measured** at the spot `mindful-cove-stress`, world frozen, alternating runs of 4 s over three logins, medians of the GPU frame: before 14.88, 14.89, 14.90, 15.06, 15.07 ms (`205624`, `210425`, `210435`, `211313`, `211322`); after 14.07, 14.07, 14.06, 14.05, 14.23, 14.21 (`205619`, `205629`, `210416`, `210430`, `211309`, `211318`); by pair, on the stages' lower quartiles, −0.79, −0.83, −0.83, −0.82, −0.83 (opaque −0.66 to −0.68, blended −0.14 to −0.15). By switch: the sun skip 0.61 (opaque 0.49, blended 0.13; `205642`), leaving early 0.15 (opaque 0.16; `205633`). The sun skip saves with hard shadows too (softness 0: 13.43 before, 12.84 after; `205804`, `205742`): most of what it catches the soft path could not drop itself, faces toward the sun whose shading normal is not, and foliage, whose bent normals it keeps on the near filter. **What sun shadows cost here now: 3.25 ms** (off 10.83, `205753`, against 14.08, `205747`; the split is of the stages' lower quartiles): opaque 1.69, of which soft shadows are about 1.2 (softness 0, `205742` and `210444`; 1.45 before this change), the depth passes 1.13 (4.9 M triangles in the two cascades), blended 0.13, contact shadows 0.12, hair depth maps 0.08, the three visibility lists 0.07 each, fog 0.06. **What the soft path's parts cost** (before this change, `204027` to `204109`, each against the runs either side; softness 0 then took opaque −1.38, `204032`): one more gather in the search 0.14 ms (8 instead of 4: opaque +0.57), the wide filter at 16 gathers instead of 4 +0.71, the detail map 0.22 in opaque and 0.25 in the depth passes, the far cascade's soft filter nothing measurable (0.14 the wrong way). So the search of four was about 0.55 of the 1.38, the near filter's four gathers about 0.5 and the wide filter the rest. **Tried and taken out**: the same skip for PBR materials. It is not exact there (`pbr_terms` floors the cosine at a thousandth, so a face turned from the sun keeps a thousandth of it), and it saved nothing: 14.06 with it against 14.04 without, twice (`210407`, `210416` against `210412`, `210421`). **Not done**: a lit pixel facing the sun still pays the search and the near filter, eight gathers, to learn that nothing shadows it. A min/max pyramid of the maps would answer that in one read only for receivers square to the sun (up a slope the receiver's own surface is nearer the sun than it is, which the per-texel plane test allows for and a pyramid cannot); a shadow mask worked out once per pixel needs the depth before the lighting, which the main view does not have (no depth pass; the overdraw left after the near-first order is 0.89 ms of the opaque pass, as the bullet above measures). **Picture**: in the offline replay without temporal antialiasing (`--time-of-day sunset`, 1280 × 720) pictures with the switches on and off are the same in every pixel below the sky; in-world they differ by a mean of 1.36 and 1.16 of 255 a channel where two pictures of the same setting differ by 1.42 and 1.43 (foliage under the jitter), signed means within 0.004. **Also fixed**: the agent's `graphics.sun_shadows` override reached the settings but not the renderer, which took the shadow mode from the Settings checkbox (`main.cpp`); it now takes it from the settings in effect, so sun shadows can be switched off for a capture. Not controlled: 4 s runs; other programs on the GPU (one pair ran with p95 at 17.7 and 18.4 ms where the others have 14.6 to 15.7, `205647` and `205651`, and is left out; it pointed the same way, −0.85; the person reports 2 to 3 frames a second lost while the viewer is in the background, which alternating runs share between both sides but the frame times above include); the scene differs from login to login (14.07, 14.06 and 14.22 after), and the last login's captures began before loading had settled (two world outputs still queued).
- **The physical sky's haze reads a table built once a frame: about 0.65 ms off a 15.5 ms frame at Mindful Cove (2026-12-04, measured).** `physical_haze` ran at every lit pixel and blended fragment and read the sky tables up to 32 times (the sky toward the surface and the sky level with the eye, six slices and the sun's core each, the part shadows take away, two whole-ray transmittances), with the inverse trigonometry that finds the place in them and the phase functions' powers; all of it depends only on the direction from the camera. A compute pass (`physical_sky.hlsl`, `haze`, inside the `physical_sky` stage, which stays at 0.03 ms) now writes it for every direction into a 256 × 128 table of five slices, and the pixel reads that two to five times (`scene.hlsl`, `physical_haze_light`; `doc/environment-settings.md`, Haze on surfaces). The agent switch `debug.haze_table` false puts the old reads back. **Measured** at the spot `mindful-cove-stress`, world frozen, four alternating pairs of 4 s, medians of the GPU frame: old 15.94, 15.58, 15.51, 15.33 ms (`124140`, `124150`, `124203`, `124212`); table 14.94, 14.99, 14.74, 14.71 (`124145`, `124154`, `124208`, `124217`); by pair, on the stages' lower quartiles, −0.86, −0.65, −0.62, −0.61 ms (opaque −0.45 to −0.48, blended −0.13 to −0.14). **The physical sky now costs 0.83 ms here against Second Life's sky** (off 13.92 and 13.91, on 14.71 and 14.73; opaque −0.42, blended −0.35; `124221` and `124231` against `124217` and `124226`), where it was about 1.45 in this session. **What is left of the haze, by shader variants switched by the camera's height in one hot reload** (two rounds of 4 s, each stage's lower quartile against the table's, `124903` to `125008`): Second Life's haze in its place −0.83 ms (opaque −0.53, blended −0.30); the table's reads and the level sky's share taken out −0.55 (opaque −0.30, blended −0.25); the fog volume's two reads as well a further −0.38 (opaque −0.21, blended −0.17); no haze at all −1.2 (opaque −0.72, blended −0.47). So with some 26 M blended fragments a frame on top of the opaque pass, **one texture read in the shading of every fragment costs 0.1 to 0.2 ms here**: the table's two to five reads 0.55 ms, the fog volume's two 0.38, the old path's dozen or more about 1.2. Not done, in order of likely gain: the haze, the fog's shadowed share and the mist from one volume read instead of four to seven reads (up to about 1 ms, and a change to how haze past the volume's reach is found); the haze table in half floats; the per-frame exponentials of the camera's height as constants. **Reflection probes off being slower (the bullet below) is the physical sky read as every pixel's reflection**, six table reads and the angles: with probes off the sky costs 1.4 to 1.5 ms (15.17 and 15.23 against 13.76 and 13.79 on the lower quartiles; `124329`, `124338`, `124333`, `124342`), with them on 0.83, and under Second Life's sky probes on and off cost the same (13.78). It only matters with probes off; the same kind of table would remove it. **Picture**: with the day position held at 0.21, pictures with the table and with the old reads differ by a mean of 1.22 and 1.30 of 255 a channel, two pictures of the same setting by 1.44 and 1.52 (foliage under the antialiasing's jitter), and the signed means are within 0.005: no shift in brightness or colour, a fine local difference would not show at that noise. In the offline replay (`--physical-sky --time-of-day sunset`, 1280 × 720), where two pictures of the same setting are identical over the ground, the table and the old reads differ by one step of 255 on 0.02 % of the ground's pixels and by nothing elsewhere. Not controlled: the scene differs from login to login (the same spot gave 15.2 ms with the old reads in the session of the bullet below, 15.5 in this one, and 14.1 with the table after a third login, in which the person's own avatar was not drawn); 4 s runs; the first two pairs of this session ran at 20.4 to 21.1 ms with something else loading the GPU (the frame fell by 5 ms between two runs with nothing changed in the viewer, which for one run looked like a 5.3 ms physical sky) and are left out, though they pointed the same way (−0.5 and −0.7). **Seen on the way, not looked into**: the hot reload of `scene.hlsl` took 46 s to swap its 29 pipelines, in which the viewer stood still and the region dropped the session (login state failed, timeout; the reload's log line says `swap 46048 ms`); and after logging in again in the same process the person's own avatar was counted (`avatars` 1, none held, 352 attachments) but not drawn.
- **Where the GPU frame goes, by feature (2026-12-04, measured, nothing changed): 15.2 ms at Mindful Cove, the person's stress spot (RTX 5090, 3440×1417 at 0.75, VSync off, 7 avatars, 10,149 instances, 2.9 M main-view triangles), GPU-bound with 4.2 ms of CPU work.** By pass: opaque 6.5 ms, blended faces 5.4 (their composite 0.68 of it), sun shadow depth 1.0, antialiasing resolve 0.44, fog volume 0.24, cloud march 0.22, tone map with bloom 0.17, everything else under 0.15 each. The blended faces: 26 M fragments offered a frame (9.6 a pixel), 11.7 M of them to the tail, 16 layers, a 927 MB fragment pool; 5,609 of the world's blended faces are blended by their texture's soft alpha and 168 by authoring (`alpha_faces`). **One feature off at a time** (5 s runs, world frozen, each stage's lower quartile, against `20261204-121053`): soft sun shadows with the detail map 2.1 ms (softness 0, far softness off, detail range 0: opaque −1.54, shadow depth −0.23, blended −0.21; `121516`), physical sky 1.2 (opaque −0.64, blended −0.53, its own tables 0.03; `121140` less `121152`), skin and hair 0.9 (opaque −0.74; `121116`), volumetric fog 0.6 (`121128`), screen-space GI and reflections 0.6 (opaque −0.42; `121105`), volumetric clouds at High 0.5 (0.17 of it in the fog volume; `121152`), ambient occlusion 0.45 (opaque −0.34; `120948`), contact shadows 0.3 (`120936`). All of those but the shadows' softness off together: 4.1 ms, leaving 11.1 (blended 4.8, opaque 4.15, shadow depth 1.0; `121410`). Culling the back faces of single-sided blended faces is worth 2.05 ms here (`debug.blend_cull` false: 54 M fragments; `121355`); shading deep lists once per 2 × 2 nothing (`121344`); projector shadows nothing (none drawn; `121308`). **Reflection probes off made the frame 1.1 ms slower** (opaque +0.64, blended +0.65; `121244`): the physical sky read as every pixel's reflection, as the bullet above measures. Without resolution scaling the frame is 24.1 ms (opaque 10.7, blended 8.9; `121331`), so about 11.4 of the 15.2 ms follow the pixel count. Not controlled: single runs, not alternating pairs; the region's day; the first three runs were before the freeze; and from the third run on about half the frames carried some 0.9 ms more in whichever pass was running (other programs on the GPU, most likely), which the lower quartiles leave out (medians of the whole frame ran 15.1 to 15.9). Not measured: what receiving sun shadows costs with no softness, because the agent's `graphics.sun_shadows` override does nothing (`main.cpp` sets the shadow mode from the interface's checkbox each frame; `120858`); `graphics.temporal_aa` false also changed nothing with resolution scaling on (`121319`).
- **Two follow-ups to the willows (2026-12-03, built, measured): the water's planar reflection now needs 2% of the view (a setting), about 1 ms where a strip of water showed; lighting fragments behind thick cover more cheaply gained nothing and was taken out.** At `mirromere-stress` with 4.5% water, a 10% minimum dropped the reflection and the GPU frame went 14.15 to 13.21 ms. At the willows the fragments behind the cover never reach a layer, so there was nothing to light cheaply; lighting the faint ones (alpha under 1/4) cheaply saves 0.6 ms there and is not in. See "Lighting behind cover, and the water's sliver".
- **Willows at ChicLand: exact transparency as fixed layers per pixel, filled nearest first (2026-12-03, uncommitted, measured): the GPU frame 33.3 to 15.5 ms at the spot `chicland-transparency` (blended faces 27.6 to 9.9 ms, their composite 12.8 to 0.66), and the avatar's hair no longer vanishes.** The hair went because blended draws came farthest first and the one global pool was full before the nearest fragments arrived. Now every pixel has its own layers (4 to 16, grown and shrunk by use), the main view's blended objects come nearest first, and what gets no layer adds its cover to a per-pixel tail the composite puts behind the layers. A fragment that could only add to the tail leaves before lighting. What is left there is the willows' overdraw: 133 M fragments a frame, 28 a pixel on average. Fine derivatives in the new quad test froze the GPU twice; it uses quad reads. See "Willows at ChicLand" below.
- **A mist shell around the camera at Shadows (2026-12-03, uncommitted, measured with the world frozen): blended faces 12.22 to 9.93 ms with shader changes, the cloud march 2.27 to 1.92 ms, then blended faces 10.31 to 7.87 ms and the GPU frame 16.34 to 13.81 ms with back faces culled and the far composite skipped, then the cloud march 2.28 to 1.01 ms and the GPU frame 12.07 to 10.83 ms with High clouds marching one pixel in four, then blended faces 7.1 to 5.0 ms and the GPU frame 10.5–10.8 to 8.4–8.8 ms with deep lists shaded once per 2 × 2 (variable-rate shading, `debug.blend_coarse`).** At the parcel's arrival point the camera sits inside one single-sided blended object: 160 M fragments rasterized a frame, half of them back faces, and 36 to 40 M stored. Blended faces drawn into the lists leave before reading any map when they are rejected back faces, and before the lighting where a whole quad is clear; the march reuses the view step's cover for the two samples above it. Then: GPU visibility lists the main view's single-sided blended faces apart and they are drawn with back faces culled (`debug.blend_cull`), and the far side's composite skips pixels with no fragment beyond the water (`debug.far_flags`). See "A mist shell around the camera" below.
- **Frame generation, a prototype (2026-12-01, committed; not a performance change to the drawn frame).** AMD FSR frame generation behind Settings → Graphics → Resolution → Frame generation ([frame-generation.md](../frame-generation.md)). Checked offline only: on the replay the drawn frame goes from 8.47 ms to 16.95 ms with every other frame generated, so the same ~118 a second reach this display. The first look by a person, with VSync on at a skybox, found a slow state (28 drawn a second, Present waiting 25 ms) that switching it off and on cleared and that has not come back from the agent pipe; cause unknown. Owed: an F4 capture of that state with the viewer in front, a person's look and feel in a crowd where the drawn rate is under the display's, and a capture pair there. Frame generation stays manual (no automatic switching).
- **Own avatar on moving things (2026-11-30, built, uncommitted; not a performance change).** Seated on a moving vehicle the avatar now rides its seat (checked in the viewer). Walking on a lift: a capture (`20261130-165450-763-8040-0`) showed the simulator moving the avatar at half the walk and reporting a velocity that flips between two vectors from update to update, which this viewer faced and led the drawn position by. The avatar is now drawn and faced from the travel seen between samples while the received velocity keeps failing to predict them (`RootMotion::observed`), and the animation overrider holds its walk through the simulator's stand signals. Replayed offline against the capture, then checked in the viewer by hand: walking on the lift now feels about the same as in the previous viewer on the same lift, and is left there. The half speed is the simulator's. "Own-avatar movement on moving things" below.
- **Blocker search samples 8 to 4 by default (2026-11-30, built, uncommitted, measured; the saved value here was 9 and is now 4).** `ShadowSettings::search_samples`, Settings → Search samples. Alternating 6 s runs at `away-20261129` (Christmas Expo, 12 in full, VSync off, 0.75; settling timed out, the crowd was still arriving), 9 then 4 twice (`20261130-011304`, `011310`, `011317`, `011324`): `gpu_opaque_ms` 2.96 / 2.74 / 2.95 / 2.74, `gpu_renderer_ms` 8.35 / 8.11 / 8.27 / 8.11. So the search alone gives 0.2 ms, not the 0.5 ms measured below with the search and the filter both at 4; the filter stays at 16. A picture at 4 showed nothing wrong with the avatars' shadows, at a high sun where penumbrae are narrow: not looked at with a low sun. **The frame did not change, and cannot here: `frame_interval_ms` was 8.477 to 8.480 in all four, as in every capture since the walks below were removed, at either resolution scale (118 frames a second, `cpu_present_ms` 1.6 to 1.7 waiting).** Something outside the viewer holds it there with VSync off (no limiter in the source; most likely a driver frame-rate cap under a 120 Hz display), so at this spot gains now show only in `gpu_renderer_ms` and the CPU timers, and a frame-time comparison needs the cap off or a heavier spot.
- **What the new shadows cost, and three per-frame walks removed (2026-11-29, built, uncommitted, measured; spot `away-20261129`: Christmas Expo, 73 avatars, 12 in full, 31,800 instances, 296 shadow copies, 3440×1369 at 0.75, VSync off, camera held).** The frame there was 9.1 ms with the GPU (9.2), the render thread (7.6 before present) and the application thread (prepare 1.2 + overlap 7.8) all within 1.5 ms of each other, so nothing alone is the limit. **One shadow feature off at a time** (alternating 5 s runs, one session, against `224748`/`224825`/`225119`): soft shadows are 0.94 ms of GPU (softness 0: `gpu_opaque_ms` 3.87 to 2.93, frame 9.11 to 8.49, `224757`), and nearly all of that is the blocker search (search 4 and filter 4 samples: GPU 9.2 to 8.7, opaque 3.27, `225114`); far softness 0.05 ms (`225109`); the detail map 0.35 ms (`gpu_shadow_depth_ms` 1.30 to 1.09, opaque 0.15, `224803`); contact shadows 0.09 (`224809`); projector contact shadows nothing (`224814`). The simplified avatar shadow copies are a gain, not a cost: off, shadow depth 1.30 to 1.48 and the frame 9.1 to 9.5 (`224820`). No exact early-out for the search was found: a min/max depth pyramid is wrong for a receiver sloped to the light, which is the ground under a low sun. **Three walks found with `sample_threads` and removed:** (1) `Renderer::draw` checked `has_mesh` for every instance before the pooled pass that checks it again (`InstancePass::missing_mesh`): 0.4 ms of the render thread at 32,000 instances; removed. (2) `InventoryManager::update` asked `Inventory::worn_clothing()` every frame (the whole outfit folder, under the inventory's lock); now only while something is on its way: `ui_inventory_ms` 0.31 to 0.009, `ui_update_ms` 1.31 to 0.94, `cpu_app_prepare_ms` 1.19 to 1.07. (3) `AvatarFrameCoordinator::begin` walked every mesh request and every prepared mesh for ones no avatar uses, each frame; now one frame in eight (what they free waits half a second anyway): `avatar_begin_ms` 1.23–1.64 to 0.92. **After, in a new session at the same spot** (`225746`, `225756`; the crowd and what had streamed in were not controlled: avatar rigged instances 10,260 to 12,305, world rigid 9,986 to 7,979): frame 9.1 to 8.5 ms, `cpu_renderer_pre_present_ms` 7.6 to 6.9, GPU 9.2 to 8.7 (`gpu_opaque_ms` 3.85 to 3.55, which no change here explains: the scene differed, so the frame's gain is not all these changes'). At resolution 0.5, where the GPU is not the limit (`214922` then `225803`): frame 8.87 to 8.48, `cpu_renderer_pre_present_ms` 7.30 to 6.27, `cpu_app_prepare_ms` 1.28 to 1.08; the frame is now the render thread's 7.3 ms (record 5.9, present 1.0) plus the application's 1.1 that does not overlap it. **Seen in the samples and left:** the third walk in `begin` (every mesh request's demand, rank and shadow state, every frame); `publish_avatar_frame` 1.8 ms of the avatar thread in hash lookups per component; `current_outfit_version` each frame (0.1 ms, `main.cpp`); `prepare_pictures` 0.2 ms; `march_clouds` making a binding set each frame (0.15 ms); the outfit thread at 67–98% of a core (below normal priority, known). **Hard lines in shadows (reported 2026-11-29):** not the simplified copies (frozen pictures with `graphics.shadows.avatar_lod` on and off are the same) and not the detail map. One cause found and fixed: the contact-shadow march's noise slid across the screen 5.588 px a frame, which gives each pixel five values, and showed as hatching where the march fades out; `contact_shadows.hlsl` now steps each pixel's own noise by the golden ratio per frame, as `shadow_noise` does (seen gone by the avatar's feet). The same sliding noise is still in `clouds.hlsl`, `fog_volume.hlsl`, `screen_space.hlsl` and `skin_diffusion.hlsl`, not looked at. What remains near low casters are streaks along the sun's direction, most likely the map's texel steps drawn out at a low sun ([dynamic-shadows.md](../dynamic-shadows.md), "Still true"); not confirmed to be what was reported. Also: `tools/prism_mcp.py` no longer hangs for the whole tool timeout when another session's server holds a viewer's pipe (asyncio retries a busy pipe for ever; the connect now has the deadline).
- **Kona Beach, a beach club (2026-11-29, `20261129-204750`, spot `venue-2`, 86 avatars, 12 in full, VSync on, GPU-bound at 21.4 ms): not mainly shadows.** Opaque 7.1 ms (16.4 M main-view triangles), blended faces 4.3 ms plus their resolve 0.7 (2,440 blended candidates, 1.24 M fragments), sun shadows 2.5 (25 M triangles, the detail map 14.3 M of them), projector tiles 2.2 (31.7 M), and the water's planar reflection 2.2 ms for 38,600 water pixels on screen: the whole scene redrawn for a sliver of water. Not acted on: the planar reflection could be held off below some share of the screen, as the probes reflect it meanwhile.
- **Avatar shadows from simplified copies (2026-11-29, built, uncommitted, measured; shadows not yet looked at): the sun's near map takes half the avatar triangles.** Each prepared worn rigged mesh gets a copy for its shadow, made two at a time on a background queue (`PreparedMesh::prepare_shadow`, `make_shadow_geometry` in `avatar_frame.cpp`): every face welded by position and simplified with meshoptimizer v0.22 (`meshopt_simplify`, towards a quarter of its triangles within 1% of the face's size), keeping only the vertices still used with their own weights. It is published as its own component (`Instance::shadow_only`), posed by the part's own skin (same palette, no pose work), drawn only into the sun's maps and projector tiles, and the part casts none (`shadow_proxied`). Not for the player's avatar; a copy saving under a fifth is not made. Setting Shadows → Lighter avatar shadows (`graphics.shadows.avatar_lod`, on), read by the renderer, so it switches in a running viewer; counter `shadow_lod_instances`. Christmas Expo (`christmas-expo` spot, 68 to 70 avatars, 12 in full, one small projector tile, VSync on), on / off / on, 8 s each: `gpu_renderer_ms` 6.09 / 6.39 / 6.01, `gpu_shadow_depth_ms` 1.31 / 1.66 / 1.31, detail map triangles 6.0 M / 12.2 M / 6.0 M, cascade 0 2.6 M / 3.2 M / 2.6 M, 2,143 copies in the list (`20261129-211052`, `211110`, `211119`). Not yet measured where it should matter most, a club under several projector tiles (Cuddle Cove's tiles took 69 M triangles, most of them avatars'). Before this, the meshes' own lower levels were tried (one below the drawn level, with checks): at Cuddle Cove only 767 parts passed and the frame gained 0.5 to 1 ms, because most worn rigged meshes' lower levels are placeholders: by triangles judged, half had under a tenth of the part's (1.6% on average), a third left a face empty, one in eight was no smaller. The first build of the copies crashed on login: inside `namespace prism::avatar` an unqualified `Vertex` is `avatar::Vertex` (60 bytes), so the simplifier was given the wrong stride. `main.cpp` now prints the fault and the unwound stack (offsets that `prism.map` names) to the viewer's output on a crash, since Windows writes no dump for it here. **CPU cost, and its fix (same day):** the copies were made for every avatar, impostors included, whose parts are out of the renderer's list: 2,143 extra components published each time their avatars were posed. At Christmas Expo the frame went CPU-bound just over the display's refresh (8.8 ms against `gpu_renderer_ms` 6.0, `cpu_present_ms` 0.18), with the avatar thread's scene publication `avatar_scene_ms` at 2.8 ms and `overlap_avatar_wait_ms` 3.7. Now an actor makes copies only while it is not an impostor (`Actor::shadow_copies`), and the setting also stops them on the avatar side (`AvatarFrameCoordinator::set_shadow_copies`). Same spot after, on / off / on (75 to 77 avatars, 8 in full, 704 copies): frame 8.47 / 8.48 / 8.48 ms held by VSync (`cpu_present_ms` 2.38 / 2.36 / 2.15), `avatar_scene_ms` 1.17 / 1.03 / 1.33, `avatar_finish_ms` 1.99 / 1.85 / 2.13, detail map triangles 3.9 M / 7.0 M / 3.9 M (`20261129-213853`, `213901`, `213910`): the copies now cost the avatar thread about 0.2 to 0.3 ms. Not controlled: the crowd between the two sessions (12 in full and 41,000 instances before, 8 and 29,000 after). **But facing the crowd, VSync off** (spot `christmas-expo-crowd`, 82 avatars, 12 in full, 1,397 copies), the copies still cost the CPU-bound frame 1.4 ms for 0.15 ms of GPU: off then on, frame 8.91 / 10.32 ms, `cpu_record_ms` 6.55 / 7.57, `avatar_scene_ms` 1.36 / 2.00, `avatar_render_records_ms` 2.04 / 2.68 (`20261129-214340`, `214349`; the first frames after a switch also carry its churn). Each copy is a skinned instance published every pose and prepared every frame, whatever its size. Now copies are made only of meshes of 8,000 triangles or more (`shadow_copy_minimum_triangles`): on / off / on / off at that view, 258 copies, frame 9.00 / 8.79 / 8.88 / 8.88 ms, `gpu_renderer_ms` 6.82 / 7.06 / 6.81 / 7.03, `gpu_shadow_depth_ms` 1.38 / 1.57 / 1.35 / 1.56, detail map triangles 6.0 M / 9.3 M / 6.0 M / 9.2 M (`20261129-214859`, `214911`, `214922`, `214933`): a third of the detail map's triangles for about 0.1 ms of CPU. That view is CPU-bound with or without them (render thread `cpu_record_ms` about 6.6 ms); the copies are not what holds it. The cost per copy would go entirely if the shadow mesh were a second mesh of the same instance rather than an instance of its own, which needs shadow-only draw records in the indirect table and per-draw view masks.
- **Which projectors get a shadow is decided differently (2026-11-28, built, uncommitted, not measured in the viewer): by how much of the picture a light falls on, not by the size of its lit volume on screen.** The old measure was infinite with the camera inside a light's reach, so indoors the slots went by id and a worn or newly rezzed projector was left out ([projector-shadows.md](../projector-shadows.md), "Where things stand" and "Selection"). The count of tiles is unchanged, so this is not expected to cost or save GPU time on average, but the tiles drawn are now those of lights in view and may hold more casters or fewer. To do: at a club (`mystic-crowd`), alternating captures with `debug.projector_coverage` false and true, comparing `gpu_projector_shadow_depth_ms`, `projector_shadow_casters` and `projector_shadow_changes`. The ranking itself took 31 µs a frame with 43 projectors against 10 µs in a scratch program. **Measured 2026-11-29 at Cuddle Cove (69 avatars, 12 in full, 94 candidate projectors, VSync on and GPU-bound, one 5 s run each, camera not held): no difference.** `debug.projector_coverage` false then true: `gpu_renderer_ms` 20.9 / 21.1, `gpu_projector_shadow_depth_ms` 4.05 / 4.01, casters 27,546 / 24,310, triangles 65.8 M / 68.1 M, `projector_shadow_changes` 0 / 0 (`20261129-192438`, `192446`). At the same spot, one thing off at a time against `192244` (23.1 ms): projectors 0 took 7.4 ms off (depth 4.5 ms, opaque 11.3 to 9.2, the rest in contact shadows and recording); full avatars 12 to 4 took 6.1 ms off (main-view triangles 12.3 M to 7.1 M, projector triangles 69 M to 37 M); resolution 0.75 to 0.5 with projectors off took opaque 9.2 to 5.7 ms, so about 6 ms of it follows pixels; skin off 1.1 ms; sun shadows off nothing.
- **Two more stalls seen on 2026-11-28 (`174628`, `175033`, VSync on).** (1) In a crowd (35 avatars, 25,700 instances), three frames running of 20, 30 and 40 ms in `record_segment_skin_resources_ms`: the GPU skin binding table (`gpu_skin_palette.cpp`) passed a power of two, so each frame slot made a larger buffer and sent all of it again, 42 MB a frame (`skin_binding_upload_bytes`; normally 0 to 0.4 MB). Now the GPU copies the old buffer across and only the ranges changed since that slot last sent go up (built, not measured). (2) Runs of 5 to 7 frames where every GPU pass is 3 to 19 times slower (opaque 1.6 to 10 ms, shadow depth 0.4 to 5.5, even tone mapping 0.19 to 0.8) with the same work and 6.6 of 33 GB of video memory used: the CPU waits for a frame slot 30+ ms. Not seen in any of the 40 captures before. The three in `175033` came 2 s and 3 s apart while an agent was querying GPU counters (`Get-Counter '\GPU Engine(*)'`, `nvidia-smi`), so those were most likely the query; the two in `174628` came before any query, with MSI Afterburner, the NVIDIA App and Task Manager running. `180131` (same spot, new build, those programs still running): the same pair again, 0.8 s apart as in `174628`, and nothing else over 14 ms. What came just before differs each time (textures arriving, water coming into view, an interface layout, nothing), video memory is flat, and no smaller periodic bumps show, so it is not a poller's steady cadence. Not settled: next, the same spot with those programs closed, then with the driver's power management set to prefer maximum performance for prism.exe. Note: polling GPU counters stalls this GPU, so don't do it during a capture.
- **Stutters at a furniture store (Fancy Decor, 2026-11-28, `043114`, VSync off, camera moving, 13,000 instances) are objects coming and going: 65 of 73 frames over 16 ms.** The world update beside the draw runs long: the texture visibility scan up to 229 ms and removals up to 165 ms (0.4 to 1.8 ms an item). A thread sample (`build/agent/samples/20261128-043733-45388.txt`) names the cause: the asset pipeline's one mutex. 7,241 fetches were queued with 26 workers, and every `Pipeline::submit` and `cancel` calls `notify_all`, so all 26 wake and scan the whole queue under the mutex. The main thread spent 11.4% of its time waiting in `submit`/`cancel` (texture requests, and handles dropped by removals and by the scan's result). Also seen: `trim_textures` walks every texture every frame (7.6% of the main thread, `world_scene.cpp:1709`); interface layout 19.6%, with up to 256 hover text labels created and removed as they come into range; every object matched again whenever the instance count changes (18% of frames, about 1 ms each). Since changed (built and run, not yet captured at the store): `cancel` only marks the request and the next worker drops every cancelled job in one pass; fetchers and decoders wait on their own condition variables and each event wakes one (a worker that sees more to take wakes the next); `trim_textures` skips both walks when there is plainly room; the renderer keeps a running live texture count. Still to do: a store capture against `043114`. Note when reading captures: a row's `overlap_*` timers explain that same row's `frame_interval_ms` (correlation 0.99), not the next row's.
- **A long DM conversation made every interface layout cost about 11 ms, and the render thread waits for that layout (2026-11-27, capture `222750`, 50 avatars): 110 of 632 frames at 15 ms where the rest were 8.5, `ui_context_ms` 0.8 to 11.5, `record_segment_passes_ms` 2.2 to 10.5.** RmlUi lays out the whole HUD document whenever anything in it changes, and every DM window is in that document, with up to 300 saved messages shown. Changed, and the person reports it fixes the dip (no capture yet): rows more than three views above the end leave the layout (`.dm-folded`, `Ui::fold_direct_history`) and come back 40 at a time as the history is scrolled near its top. The median frame of that capture looks held at 118 fps by something outside the viewer (Present 1.7 ms on ordinary frames, 0.17 on long ones), so turn off any driver or G-Sync cap before comparing.
- Goal: make avatar and general geometry rendering as fast as possible before adding features. Target is modern many-core CPUs and capable GPUs, not only an RTX 5090. Impostors are deliberately last.
- **Impostors were not being used wherever the region's day moves the sun (2026-11-23, fixed, uncommitted, measured at Mystic Harbor, 70 avatars, 8 in full): the frame 19.3 to 8.5-8.9 ms, where every avatar in full is 12.4-12.6.** Every capture was thrown away the frame after it was made, because a capture was invalid whenever the sun's direction differed at all from the frame before: 56 of 58 avatars past the limit were drawn in full, with the whole cost of impostors on top. A capture's parts also now sit at the end of the draw's list, so the list keeps its places and four frames in five match only what changed (`draw_prepare_retain_ms` 0.57 to 0.06, `indirect_setup_ms` 0.55 to 0.14, about 0.5 ms of the render thread). **The impostors were looked at in a crowd by a person afterwards (2026-11-23, with the changes below in as well) and look fine.** See "Impostors thrown away every frame" near the end.
- **Keeping an impostor's parts in the draw's list behind a flag was tried and is a loss here (2026-11-23, measured, taken out again): +0.75 ms of the render thread at 8 in full.** The draw has some eight passes that visit every place, and 16,000 hidden places cost more in them than the matching they spare. What is kept from it: impostor preparation looks again only at avatars whose parts the scene's list says changed (`SceneLayout`, `debug.impostor_groups`), `impostor_prepare_ms` 0.78 to 0.52 as measured with the flag on. **That last piece is built with the parts out of the list again but has not been run in that form.** What still costs: an impostor whose content changes is drawn in full until it is captured again, on a quarter of the frames, each 1.9 ms longer on the render thread. See "Retained parts behind a flag: tried, a loss" near the end.
- **An impostor whose avatar changed now stays as it was last captured until it is captured again (2026-11-23, `debug.impostor_keep_stale`): it works as meant, and its gain is not measured.** With it on, three captures (8,360 frames) had no avatar fall back to its parts and 34 frames with a stale impostor shown; with it off, two captures had 28 such frames, one of them 19 avatars at once, drawn at 13.4 ms of render thread against 6.3. The crowd was a quieter one than the morning's (57 avatars) and its events were not the same from run to run, so that is what the change does, not a like-for-like timing: the median frame is the same on and off (6.7 to 7.0 ms). `debug.impostor_groups` ran in its final form in all of these (`impostor_prepare_ms` 0.39 to 0.42); its own on/off pair is still owed. Looked at by a person in a crowd (2026-11-23): fine, none wrong or still. See "A changed impostor kept until captured again" near the end.
- **A camera going round the crowd costs 5.4 ms a frame (8.4 to 13.8, the person's capture `143907`, 2026-11-23), 3.4 of it on the render thread; what was changed for it is built and has not been run.** Impostor textures were made or destroyed on 43% of the moving frames (impostor preparation 2.2 to 2.5 ms on those against 1.0), and the draw matched every object on 73% of them (render thread 11.3 against 8.6 ms). Now (`debug.impostor_steady`): a capture's texture is reused, a quad keeps its identity, a size is not changed at every boundary, and an avatar out of view keeps its capture and stays out of the list. **Run by the person since (`150246`, another session and another sweep, so not like for like): moving frame 13.8 to 11.2 ms, render thread 10.6 to 8.5, texture changes on 2% of moving frames from 43%, every object matched on 34% from 73%; "feels a lot better".** What is left of the dips is not the impostors: 100 of 965 moving frames were over 16 ms, and on them the application thread waited on the avatar thread and the next frame's scene (`overlap_scene_ms` 3.2 to 10.9, `avatar_preparation_ms` 0.09 to 1.85) while meshes became ready, and the draw matched every object for each such mesh. The second is changed (`debug.mesh_event_matching`: only the places that use the mesh are matched again); **it compiles and is not linked or run**, the viewer being open. The first is not looked into. See "The camera going round a crowd" near the end.
- **Three more changes for the moving camera, all built and running, none with a like-for-like timing (2026-11-23).** `debug.mesh_event_matching` (a mesh that becomes ready no longer has every object matched): works, 14 frames of 3,159 matched every object with meshes arriving on 119, against 99 of 3,310 with it off. `debug.avatar_lod_by_distance` (an avatar's level of detail from its distance, not its depth along the view, so turning the camera alone changes none): not measured. `debug.impostor_away_hidden` (an avatar out of view and beyond 6 m is out of the list with or without a capture, and no more than half as many as are in full stay in it nearer than that): the person's second sweep (`152554`, before this change) ended looking away from the crowd with 39 of 57 avatars skinned and in the shadow maps, 26.8 M shadow triangles against 6.0 M facing them. **The person's third sweep (`155759`, with all of these, a crowd of 79 and a session just started): out of view no longer costs (moving `shadow_0_triangles` 8.9 M against 22.5 M, `skin_gpu_palettes` 2,610 against 7,082), and the frame is now the avatar thread's: 1,872 meshes asked for during the capture, avatars rebuilt on 83% of moving frames, moving frame 15.5 ms with the render thread at 9.4.** Changed for that (`debug.avatar_lod_hold`): an avatar that is an impostor or out of view keeps its level of detail when a lower one would do. **Fourth sweep (`160749`, a session five minutes old, 72 avatars): 482 meshes asked for where the third had 1,872, avatars rebuilt on 252 frames where it had 549, moving frame 12.3 ms where it had 15.0; another crowd and another sweep, so an indication.** Its worst frames (one of 62 ms, half a second at 22 to 41) were 45 avatars drawn as their parts at once when the camera turned back to the crowd: an avatar left in the list near the camera had given its capture up. Now every avatar out of view keeps its capture, and up to six a frame are captured while any has nothing to show. **Fifth sweep (`161656`, 79 avatars, the club filling): "felt more stable"; the worst frame on turning back 39 ms where it was 62, with 24 avatars as their parts where there were 45.** Still 44 of 68 left the view with no capture: they were in full as they left (the last few in a view that is emptying are the nearest in it), and one in full had none. Now an avatar keeps its capture while it is there at all, and one in full is captured once a second. **Sixth sweep (`162655`, 83 avatars): every avatar out of view had its capture (`impostor_held` equal to `impostor_away` throughout), a capture texture changed on 6 frames where it had on 121, and turning back to the crowd drew 2 or 3 avatars as their parts where it had 24.** What is left of that: the camera coming back to the crowd from its other side (28 as their parts, their captures being of their other side, frames of 23 to 59 ms for 0.3 s), and the nearest eight in view changing all through a turn (every object matched on 13% of frames). Changed for both: an avatar that comes into view with no capture to show waits for one out of the list, 0.3 s at most (`debug.impostor_defer`, `impostor_pending`), and while the camera moves fast no avatar joins those in full (`debug.impostor_settle`). **Seventh sweep (`164616`, 86 avatars, the camera flown 48 m through the crowd and turned right round): 128 of 1,156 moving frames over 16 ms where the sixth had 229 of 1,180; no burst of avatars as their parts (17 waited out of the list, 3 at most were drawn as their parts); those in full fell to 1 or 2 while the camera moved fast.** Another sweep, so an indication. **What is left is the application thread: its seven worst frames (34 to 48 ms) each had 100 ms of avatars being rebuilt and a wait of 20 to 29 ms for it, and on 132 frames it spent over 6 ms in the next frame's world update or avatar publication, which had no timer.** Timers added for that (`overlap_world_ms`, `world_apply_ms`, `overlap_publish_ms`), and two more sweeps with them (`170035`, `170059`). **What they found: any object replaced or removed in the scene had every avatar's components looked up again, 20,000 of them, 4 to 5 ms: on the avatar thread the frame after (`avatar_scene_ms` 4.8 against 1.2, on 19% of frames, the application thread waiting), and on the application thread when an avatar had changed too (`overlap_publish_ms` 5.3 on 63 to 89 frames a sweep).** Changed: an avatar's components are looked up again only when one of that avatar's was replaced or removed (`AvatarPublication::changes`). A still capture while the place loaded (`170700`) has `avatar_scene_ms` at 0.9 the frame after a world change and over 3 on 3 frames of 1,195 (256 and 286 of 1,363 and 1,380 before); **The sweep on it (`171427`, 95 avatars, 23,000 instances; "pretty smooth with still some dips"): `avatar_scene_ms` 1.25 the frame after a world change against 1.14 otherwise, the wait for the avatar thread over 5 ms on 90 frames where the two sweeps before had 242 and 259, `overlap_publish_ms` over 2 on 32 where they had 63 and 89, the worst frame 33 ms where they had 49 and 36.** 122 frames over 16 ms all the same, with 12 more avatars: now led by the render thread (57, 45 of them matching every object), the texture visibility scan (31) and the avatar thread (20). Its worst half second was the person's hardest case, Escape from a camera deep in the club (50 m and a half turn in 0.5 s): 20 to 23 avatars as their parts, 10,000 instances, render thread 20 to 29 ms. Changed for that: with the camera moving fast, an avatar on screen whose capture is from too far round it keeps its card, turned to the camera, until captured; and one that comes into view with a part not ready shows its capture for two seconds from then, not from the capture's age. And the texture scan's input is put together a millisecond a frame: `texture_visibility_ms` 3.6 at most in a still capture (`172035`) where it was 13.3, over 2 ms on 29 frames where it was on 107. **The sweep on that (`172531`, 96 avatars, 21,700 instances, the same Escape in it): 77 of 1,378 moving frames over 16 ms where `171427` had 119 of 1,174, 95th percentile 16.3 ms where it had 18.6; the half second of the Escape 14.3 ms median and 23.8 at worst where it had been 23.5 and 33.2, with 8 avatars as their parts at most where there had been 23.** Another sweep, so an indication. The texture scan was still 4 to 8 ms on the frame that listed the textures and 2 to 5 on the one that took a result in; both are now a millisecond a frame as the objects are (`173010`, still, loading: `texture_visibility_ms` 1.8 at most, `overlap_world_ms` 2.4 at most, textures still arriving). Built and running; the sweep is owed. **Left, in the order the slow frames of `172531` give: the list changing as avatars go between in full, near and away (every object matched on 14% of moving frames; the render thread leads 44 of the 79 slow frames and 28 of those matched every object), then avatars rebuilt inside their jobs (the two worst frames, 47 and 33 ms, each a wait of 39 and 27 ms for one).** **Owed for all of these and for `debug.impostor_steady`: the person's own sweep on this build, then each switch off in turn; scripted camera steps through the agent pipe are too slow to stand in for it (30 steps in 21 s). And a look at whether a near avatar's shadow going as it leaves the view is noticed.**
- **2026-11-21, a crowd at Sanctuary (30,227 instances, 43 avatars, none as impostors, 3440x1369 at 75%): the frame is the render thread's 12.3 ms after 2.4 ms of application preparation, with the GPU at 11.8 ms; three changes to the draw's preparation are written, uncommitted, and measured, and together they are worth about 0.3 ms, not the 2.4 ms the matching phase showed.** The per-instance passes are bound by the work itself, about 235 ns an instance summed across threads. See "A crowd at Sanctuary" near the end.
- **The per-instance cost was not memory other threads wrote; most of it was `std::isfinite`, which is a call into the C runtime's DLL with this compiler, made some sixty times for every instance of every frame (2026-11-21, uncommitted, measured in a crowd of 95 avatars under eight shadowed projectors: the pass's work 8.3 to 4.8 ms summed across threads, `draw_prepare_ms` 7.2 to 6.4, `cpu_renderer_pre_present_ms` 14.7 to 14.2).** The snapshot's rewrite of every instance and the pose workers' writes were each tested and are not the cause, so the compact per-place records were not built and the snapshot still copies everything. See "The per-instance pass: what it costs and why" near the end.
- **The objects phase no longer reads every instance on the render thread (2026-11-22, uncommitted, measured in the same club at 95 avatars): `draw_prepare_ms` 5.4 to 2.4 ms, the render thread's recording (`cpu_record_ms`) 12.8 to 9.95 ms.** A pooled pass gathers what the slot walk needs into a 56-byte record for each instance, the walk reads only those, and each palette's expansion job is found on the pool. **The frame there did not move: it is the GPU's, 16 to 17 ms, of which projector shadow depth 5.6 to 7 ms, and the render thread now waits 4 ms a frame for it (`frame_slot_wait_ms`).** The avatars were not checked by picture after the last of these changes (no pictures are taken in a club); the person at the viewer reported them right. See "The objects phase: slots from gathered records" near the end.
- **Casters too small to show in a shadow map are left out of it (2026-11-22, uncommitted, measured in the club at 91 avatars): the frame 16.1 to 13.8 ms, `gpu_renderer_ms` 15.9 to 13.9.** A new setting, Shadows → Smallest caster, 4 texels by default, for the sun's maps and each projector's tile: projector shadow triangles 75 M to 57 M, the sun's 32 M to 24 M. **The shadows have not been looked at with it on**: that needs a person, or a quiet place with a projector. The thread that draws and its pool also run one step above normal priority, which takes 0.5 ms off `draw_prepare_ms` where they run beside the pose workers. The frame there is now level between the two sides at 12.4 to 13.8 ms. See "Shadow casters too small to show" near the end.
- **An ordinary forest view is the GPU's: 10.6 to 11.7 ms against 2.7 to 3.9 ms of render-thread work (2026-11-22, spot `mirromere-view`).** Blended faces are 4 ms of it, and they are not foliage: 8 M stored fragments a frame, nine in ten under half opaque. Taken apart: lighting 1.2 ms, storing 0.9, compositing 0.74, the rest 1.2. Where there is water they are now drawn once, not twice (uncommitted, measured: 0.2 ms, the same picture); two early returns in the lit shader gained nothing and are not in the tree. See "A forest view" near the end.
- **The water's planar reflection is no longer drawn when no water shows (2026-11-21, uncommitted, measured): 6.2 M triangles and 0.71 ms of GPU a frame in a square with a dozen pixels of water in view.** The frame there did not change (8.3 ms) because the render thread and the application's preparation before it take 8.1 ms: the two sides are level, and the CPU side is next. See "The water's reflection with no water in view".
- **A capture's own counting no longer runs before the draw (2026-11-21, uncommitted, measured): `cpu_app_prepare_ms` 1.52 to 0.79 ms in a capture.** Captures before this have frames 0.6 to 0.9 ms longer than the viewer's own. What is left before the draw is bounded by the scene snapshot's copy of every instance. See "What runs before the draw".
- **Step 1 (pose bounds without CPU palettes) is written in the working tree, uncommitted. It builds with MSVC unchanged (2026-11-11) and its own tests pass (`skin_joint_bounds`, `avatar_pose`). Live captures show summed pose-worker time down 66% and the main-thread join down from 6.2 to 1.8 ms at about 70 avatars.** See "Measured" under "Step 1". `run.bat` rejects `--cpu-pose-palettes`; launch `build\release\Release\prism.exe --cpu-pose-palettes` from the repository root for the reference path.
- **Step 2 is written in the working tree, uncommitted, and measured.** The cause of the blended faces turned out to be fully transparent faces being drawn (60% of all faces in a crowd), not binary alpha. Skipping them cut blended faces from 73% to 16% of the main view and `gpu_transparent_ms` from 4.5 to 0.9, but frame time did not change because the frame is CPU-bound per instance. The next capture will carry `alpha_instances`, which says how many instances draw nothing at all; that decides whether to stop publishing them. Details in "Step 2" below.
- **Step 3 (shadow cascade selection and caster cull) is written in the working tree, uncommitted, and measured:** cascade 1 went from 42.3 M to 1.5 M triangles and `gpu_shadow_depth_ms` from 10.4 to 4.9. Details in "Step 3" below.
- **Own-avatar movement (2026-11-14): written and built, unit tests pass, not yet captured.** Walking was jerky on every change of direction because avatar motion waited on the world worker, which re-examined every mesh in the scene whenever the camera moved, and because the blend that hid each correction was timed from the sample's arrival, not from when it was drawn. See "Own-avatar movement" near the end. It needs one capture while walking and turning (`world_iteration_ms`, and the steps in `self_x/y`).
- **Decided:** 37% of instances in a crowd draw nothing (47% of rigged avatar parts), but they stay published because invisible attachments are worn as click targets. Revisit with step 5; see the end of "Second capture" under "Step 2".
- **Committed** on branch `rendering-performance` (not pushed): `8f35cd9` (everything up to 5c, including unrelated work that was in the tree), `26eb62f` (5d, 5e), and the 6a commit after it.
- **Step 6 has a first piece (6a)**, measured on the replay only and needing a live session. A render thread now draws each frame beside the window's messages and the particles (first stage, 2026-11-13, not yet captured); the scene and the renderer still meet on one thread. See "Step 6" and "Batching scene changes and the render thread" below.
- **Step 5 is in progress.** An offline crowd replay and phase timers inside `draw_prepare_ms` are in place. Two cuts (5a, 5b) are measured on the replay (renderer CPU 4.85 → 3.93 ms) and live (26.5 → 21.3 ms at about 18,000 instances; frame 37.1 → 31.2 ms). All 113 tests pass with both. See "Step 5" below.
- `asset_streaming` timed out after a separate change made the texture codec limit follow the core count (`texture::codec_concurrency()`, 2 before, 8 on a 24-core machine). Its decode-admission case assumed a limit of 2 in a pool of 4, so every decoder took a texture job and the test waited for a state that could not occur. The test now sizes its pool and requests from the limit. Unit, streaming and stress sets pass (76 of 76); the graphics set was last run before this test-only change.
- Full CTest run on 2026-11-11: 113 of 113 pass. The first run had seven failures, none caused by step 1; each was traced and fixed:
  - `asset_client`: `AssetRuntime::publish` skipped observers when a notify found no new ids, so two coalesced completions produced one wake and the fan-out test's exact count never arrived. The early return is removed (`asset_streamer.cpp`).
  - `avatar_frame`: `avatar_self` is now part of draw content, so the fixture's HUD frames republish avatar 1's content. The test now settles one frame without a HUD before checking that a pose change keeps content.
  - `ui`, `ui_indirect`, `frame_metrics`: commit 96b899b changed the theme accent from green to `#C62F52`; the FPS graph detector in `main.cpp` still looked for green. Detector updated.
  - `avatar_renderer`, `avatar_renderer_indirect`: commit 96b899b changed impostor depth from D32 to D32S8 but the capture size estimate stayed at 12 bytes per pixel. Real allocations were a third larger, the cache filled at 32 of 39 captures, and the rest fell back to full geometry for good. The estimate is now 16 bytes per pixel (`renderer_impostors.cpp`). This also applied in the live viewer, so impostor counts and `impostor_fallbacks` in the baseline captures were affected; see D5.
- **Reflection probes cost about 3 ms of CPU per frame in a still scene (2026-11-12), found from captures.** Each probe face flipped view bits in the retained object records, which fragmented the object-table upload (1.2 ms), and the probe-shadow reuse key cost another 1.2 ms. Probes captured on every frame at the spot measured. See "Reflection probes in a still scene" below. **All three are changed in the working tree, uncommitted (2026-11-13):** one shadow map per capture and no key, view bits out of the object records, and a hold between static refreshes while the scene keeps changing. A live capture confirms each (`shadow_submission_prepare_ms` 1.25 → 0.23, the probe shadow map no longer redrawn, static probe faces on 68 of 1,136 frames), in a lighter scene than the first, so the frame times do not compare. See "Reflection probes: what was changed" below.
- **At the busy spot the frame is now GPU-bound (2026-11-13, `20261113-121850`):** 10.2 ms with 10.2 ms of GPU, of which `opaque` 5.2 and `transparent` 2.5.
- **The opaque pass: two changes in the working tree, uncommitted (2026-11-13).** Opaque objects are drawn nearest first, and the sky's reflection is worked out only where probes leave it showing. **Live, at the busy spot with the camera within a metre of the capture before: `gpu_opaque_ms` 5.23 → 2.97, `gpu_renderer_ms` 10.16 → 7.84, frame 10.23 → 8.36 ms** (`20261113-125211` against `121850`; the view held about a fifth fewer opaque faces). On the shading benchmark `gpu_opaque_ms` went from 2.30 to 1.78. The benchmark also ranks what the lit shader spends: local lights first (29%). See "The lit pixel shader" below.
- **Where the frame stands at that spot (`20261113-125211`):** 8.36 ms, with the CPU and the GPU about level. CPU: 6.19 ms before Present and 1.9 ms between Present returning and the next frame starting that no timer covers. GPU: 7.84 ms, of which `opaque` 2.97, `transparent` 2.49 (3.4 M fragments), `shadow_depth` 0.75. Next: the untimed 1.9 ms, and the transparent pass. **The untimed stretch was the viewer reading its graphics settings back from the UI on every frame: 1.8 ms, found with new loop timers and fixed in the working tree, uncommitted. Confirmed live: `loop_head_ms` 1.76 → 0.02, and the first view went from 8.39 to 7.08 ms a frame (141 a second).** See "The untimed 1.8 ms" below. Both still views are now GPU-bound; the transparent pass (2.2 to 3.8 ms) is the next thing on that side.
- **In a crowd the render thread was in the process heap for a third of its time; fixed and measured at the club (2026-11-14, uncommitted): 51 → 20 ms a frame inside with 80 avatars in full, 8.5 ms with 8 in full.** Sampling the live viewer's threads at the club (`tools/sample_threads.py`) showed 36.6% of the render thread inside `HeapAlloc`/`HeapFree`, 16.2% of it waiting for the heap's lock, with the application, avatar and world threads mostly idle behind it. Changed: the process uses the segment heap (`src/prism.manifest`), the draw keeps its per-frame lists, the indirect tables are written in fewer pieces, and the outfit thread runs below normal priority. See "The club with the changes: the render thread was in the heap".
- **At the machine's commit limit the viewer thrashed (2026-11-14, `20261114-065016`; changed, uncommitted, and measured in `073646` and `073743`: 19.5 → 10.6 ms a frame settled, no mesh without an index page).** With 26 GB committed and 6.5 GB of commit left, the commit-aware budgets of 2026-11-13 starved the index pages (1,700 meshes without one, 870 instances drawn one at a time) and textures in view were evicted and decoded again without end. Flexible prims, new since, also had most impostors' bounds rebuilt every frame. See "The club after the avatar fixes: at the commit limit".
- **The commit limit of 2026-11-14 was not a real one (2026-11-15; changed, uncommitted; the affected unit tests and 39 of 42 graphics tests pass, the other three being the `ui` pair's settings layout failure from before this change; not run at a venue).** At a venue with 61.8 GB committed of a 67.7 GB limit the viewer held 13.8 GB, with 20 GB of RAM and 25 GB of video memory free, and gave up textures in view. The limit Windows reports is RAM plus the page file at its present size (4 GB here, managed by Windows, able to reach 116 GB), and Windows grows the file when the limit is reached. The budgets now count that room (`memory::Host::commit_growth`), so a larger page file is no longer needed for this. Also changed: the texture budget's floor under a real commit shortage, the cap on texture size that never came back up, room made for a larger image of a texture in view, and legacy materials asked of the region their object is in. See "Commit headroom, the texture cap and materials by region" in `doc/asset-streaming.md`. What to read in the next venue capture: `ram_commit_growth_bytes`, `texture_budget_bytes` against `texture_live_bytes`, and `texture_detail` in the manifest (`detail_cap`, `short.no_room`, `short.image_smaller_than_request.*`).
- **Scene membership is batched and frames are drawn on a render thread (2026-11-13, uncommitted).** Objects joining and leaving the scene are taken together ten times a second (a setting), near ones at once. The draw runs on its own thread while the application thread simulates the particles and takes window messages. **The first live captures (`20261113-160909`, `160928`) show the render thread as built was a small loss, not a gain**: the particle time it moved was 0.2 ms, not 1.0, and taking messages as they came cost more than it saved. They also show where the application thread's unaccounted time is: an index of worn attachments rebuilt twice a frame (about 1 ms each time) and interface elements looked up by id every frame. Those are changed, and the message pass is now one timed pass a frame. **Captured (`20261113-163005` to `163128`): the application thread's share of a still frame fell from 4.36 to 2.37 ms with a fifth more instances and a third more avatars, a still frame is 10.75 ms, and at one spot the render thread is now a small gain (10.75 against 10.91 ms with it off).** Settings → Performance → Render thread switches it for such a comparison. **Since then the world update and avatar content for the next frame run beside the draw, the renderer's copy of the scene is taken beside the interface's update, and inside the draw the matching of retained objects and the object records share the pool with the per-instance pass. Captured (`20261113-172808`, `172822`): a moving frame is 11.7 ms (16.7 before, with a tenth more instances then), and both a still and a moving frame are now within a millisecond of the GPU's time. Reported in use: the frame rate no longer sinks while assets load after login.** See "Batching scene changes and the render thread" below.
- **Moving the camera through a forest costs 3.6 ms of CPU a frame, with frames of 25 to 33 ms (2026-11-13, `20261113-131913`).** Three causes are changed in the working tree, uncommitted: the scene snapshot rebuilt a table of every instance whenever one arrived or left (3 to 7.6 ms on those frames), every mesh removal made all three frame slots walk the whole scene's descriptors (about 2 ms a walk), and every mouse move was hit-tested against the interface three times. **A second capture of the walk (`20261113-140012`, 17% more instances) shows the walks gone and the longest snapshot halved, but the same median (13.8 ms) and mean (14.8 ms). A third (`20261113-141708`, 40% more instances and 17 avatars, so heavier again and slower in absolute terms) shows the setup spikes gone and found the cost of window messages: a hit test of the interface for every message of any kind, from the build editor's handler. That and the snapshot's last cost are changed. **A fourth (`20261113-142823`, 15% more instances and four more avatars than the first) is faster than the first on every count: moving frames 13.76 ms median and 14.33 mean (13.85 and 14.91), frames over 20 ms 6% (12%), still frames 9.41 ms (10.09).** Occlusion culling, which hides nothing in this region and cost 0.3 to 1.0 ms a frame, now rests where it finds nothing (confirmed live: 0.03 ms). The cost of window messages turned out to be the system producing mouse moves, 0.4 ms and more each. Asking for fewer of them made it worse and is taken out again (`20261113-145250`); the cursor request the system sends with each move no longer hit-tests the interface (built and tested, not yet captured). See "Camera movement" below.
- **The new graphics features roughly doubled GPU time per pixel (2026-11-13), found from a capture and offline replays, nothing changed yet.** At a busy spot the frame is still CPU-bound (12.2 ms before Present against 10.5 ms of GPU), so the cost shows in lighter scenes, which are GPU-bound. Projector shadows are the largest single addition measured: 1.2 ms of GPU and 0.9 ms of renderer CPU at two lights in the crowd replay, 2.4 and 1.4 ms at eight. **The CPU part is fixed in the working tree, uncommitted (0.89 → 0.26 ms and 1.40 → 0.33 ms on the replay; not yet captured live); the GPU part is not.** See "Graphics features and the GPU" below.
- Everything else in "Order of work" is not started.

## Measured baseline

Live captures in `build/performance`, one spot in a busy region, 3440×1369, RTX 5090, 24-core CPU, VSync off, TAA, shadows and probes on, High detail, 128 m draw distance. Medians. Conditions were not controlled (avatars came and went; captures are 7–8 s).

| | Unlimited | 12 full + 46 impostors |
|---|---:|---:|
| Capture | `20261111-062014` | `20261111-062056` |
| Avatars | 66 | 66 |
| Frame (ms) / fps | 45.8 / 21.8 | 24.5 / 40.8 |
| CPU before Present (ms) | 43.9 | 23.5 |
| — application side | 15.1 | 7.3 |
| — renderer | 28.8 | 16.0 |
| GPU renderer (ms) | 13.7 | 6.7 |
| — shadow depth / opaque / transparent | 6.3 / 2.8 / 3.5 | 2.5 / 1.5 / 1.4 |
| Instances (prepared) | 19,747 (19,490) | 19,706 (7,727) |
| Main-view triangles | 36.6 M | 13.4 M |
| Shadow triangles, cascade 0 + 1 | 20.4 M + 23.8 M | 10.1 M + 10.4 M |
| Skin palettes / matrices per frame | 12,590 / 692,000 | 3,455 / 201,000 |
| Faces: opaque / blended (main view) | 18,020 / 44,360 | 5,680 / 10,160 |
| Texture bytes / VRAM in use | 3.6 GB / 7.4 GB | 3.7 GB / 7.5 GB |

Largest CPU items at Unlimited: `draw_prepare` 14.0, waiting for pose workers (`avatar_join_ms`) 6.5, `indirect_prepare` 4.8, avatar scene publication 3.1, occlusion 2.9, `resource_prepare` 2.5, avatar gather 1.7, shadow cull 1.6.

Mostly static scene for comparison (`20261111-054122`, 10 avatars, 7,601 instances): CPU before Present 7.3 ms, renderer 5.3 ms, GPU 4.0 ms.

Takeaways:

1. A crowd is CPU-bound. Recording commands takes microseconds (the scene is already GPU-driven with `ExecuteIndirect`); the time is per-instance preparation on the main thread. Threading command recording would not help.
2. An avatar averages about 190 rigged meshes, 10,000 skin matrices and 0.5–0.7 million triangles. Costs follow part counts, not avatar counts.
3. Impostors nearly double the frame rate here, but with 54 of 66 avatars not drawn the frame is still 24.5 ms: a floor of per-part bookkeeping that runs whatever the representation.

## Findings

### A. Avatar pose workers

- A1. Every rigged mesh got its own CPU palette each frame (two 4×4 multiplies and a double-precision determinant check per joint), although the GPU expands the same palettes in compute. `avatar_pose.cpp` palette loop, `skin_palette.h` `valid_skin_palette`.
- A2. Bounds were evaluated per mesh and again per section over the full joint list. `avatar_pose.cpp`, `avatar_skin.cpp` `evaluate_skin_bounds`.
- A3. A1 + A2 were 56.1 of 57.7 ms of summed worker time (97%); the main thread waited 6.5 ms for it.
- A4. Pose workers are capped at 8 (`avatar_frame.cpp` `configure_workers`). A cap, not a cause.

Step 1 addresses A1–A3.

### B. Renderer frame preparation (main thread)

- B1. `Renderer::draw()` makes 21 full passes over every instance each frame, visible or not: about 0.7 µs per instance per frame even when static, more for skinned instances. This is the floor for both crowds and large static regions.
- B2. Several hash lookups per instance per frame: retained object by identity (twice), palette offset, GPU skin binding and joints, TAA previous object. `renderer.cpp` near lines 1775, 1793, 2094, 2268; `gpu_skin_palette.cpp` `add()`.
- B3. Palette offsets are re-packed every frame, so every skinned object record changes and is re-uploaded (3.5 MB per frame).
- B4. Each frame re-walks every instance's texture list to hold per-frame-slot references and descriptors (`indirect_setup_ms` 2.8 ms in the crowd). `renderer.cpp` near 2530.
- B5. Scene storage is `std::map<SceneId,Entry>` holding `Instance` with a heap vector of faces (`world_scene.h`); the renderer chases a pointer per instance per pass.
- B6. Avatar publication does two map lookups per part per frame (`world_scene.cpp` `publish_avatars`); 3.1 ms.
- B7. The TAA block rebuilds an `unordered_map` of visible objects and re-uploads an 80-byte motion record for every instance every frame (`renderer.cpp` near 2259). `resource_prepare_ms` went from 0.4 ms before TAA existed to 2.5 ms; consistent, not isolated.
- B8. Texture-visibility snapshots are built on the main thread four times a second (`world_scene.cpp` `update_texture_visibility`): `world_update_ms` p95 8.2 ms. A hitch source.

Direction: make an avatar a retained group in the renderer. Rigged parts share the avatar's root transform, so with a stable palette range per part nothing in a part's object record changes between frames; per frame the renderer tests one bound per avatar and uploads about 130 joint matrices. For world objects, replace full passes with dirty lists and contiguous storage.

### C. GPU load

- C1. A face without an explicit alpha mode is blended whenever its texture has any texel with alpha ≠ 255 (`world_scene.cpp` lines near 304 and 398; `texture_decode.cpp` `opaque`). 71% of main-view faces are in the sorted transparent pass: back-to-front overdraw, no shadow casting, and the only consumer of per-section centers. The transparent pass costs more GPU time than the opaque pass. The stock viewer converts mostly-binary alpha to alpha mask (from memory: `LLImageGL::analyzeAlpha` and the `RenderAutoMaskAlpha*` settings; check `E:\BoxxyViewer`). Prism has no equivalent.
- C2. Both shadow cascades contain nearly every nearby avatar: 44 M shadow triangles against 37 M in the main view; shadow depth is 46% of GPU time. Cascade 1 is a roughly 206 m square that contains the camera, and receivers choose a cascade by view depth (`shadows.cpp` `fit`, `shadows.hlsli` `sun_visibility`). Exact fix: choose the cascade by whether the receiver projects inside cascade 0's map, then skip in cascade 1 any caster whose light-space footprint lies wholly inside cascade 0. A directional shadow has the same light-space footprint as its caster, so nothing is lost.
- C3. Skinning runs in the vertex shader in every pass (main, each cascade, probe faces, impostor captures), and with TAA the main pass skins each vertex twice for motion vectors (`scene.hlsl` `previous_clip`).
- C4. Mesh LOD 3 is selected inside about 23 m at High avatar detail (`avatar_quality.cpp`); in a club everyone is at full LOD.
- C5. Opaque draws keep input order and there is no depth prepass (`visibility.hlsl` `select`).
- Texture memory is no longer a concern: 7,825 textures occupy 3.6 GB with compressed uploads (19.4 GB before).

### D. Impostors (deliberately last)

- D1. Captures use the direct path: one state set, one constant-buffer write and one draw per face. 1.8 ms of CPU per frame for two captures.
- D2. A captured avatar's parts are released from the retained tables and re-created at the next capture (table churn).
- D3. Every impostor asks for a refresh every 100–200 ms regardless of change, capped at two per frame: permanently saturated.
- D4. A camera yaw or pitch change over 3° marks every impostor urgent (`renderer_impostors.cpp`).
- D5. Untested hypothesis: an avatar with any part not ready, or whose content changed since its capture, renders as full geometry until recaptured. Watch `impostor_fallbacks` during arrival at 12.
- D6. The full-detail limit is a count; avatar cost varies by two orders of magnitude. A triangle budget would be better.
- D7. Impostored avatars keep full mesh LOD and texture demand.
- D8. Preparation scans the whole instance list and groups per part through a `std::map` every frame (1.5 ms).

### E. Threading and D3D12

- A render thread is worth having after B is reduced: application work and renderer preparation run back to back on one thread. Instances are mutable and read by pointer today, so it needs a snapshot or change stream first.
- The swap chain is flip-discard with three frame slots and no waitable object or latency limit (`renderer.cpp` swap chain creation). No frame-rate cost, but up to three frames queue under VSync.
- Later GPU options: a compute skin cache (skin once, reuse in every pass and for TAA motion, skip when a throttled pose did not change); viewer-generated LODs for rigged meshes; hierarchical-Z occlusion in the visibility compute pass to replace the CPU occlusion buffer (2.9 ms); mesh-shader cluster culling.

### F. Streaming during arrival (side finding)

Arrival is limited by fetch, not decode: all 16 fetch slots were busy throughout, the fetch queue grew from 1,570 to 4,189 in about 40 s, and decoders were nearly idle. About 40 s in, 6,042 meshes and 948 textures were ready of roughly 10,600 and 7,800. More connections or HTTP/2 is the lever, not more decode threads.

## Order of work

1. Pose bounds without CPU palettes (A1–A3). **Written; needs build and verification.**
2. Automatic alpha mask (C1). **Written and measured; the real cause was invisible faces.**
3. Shadow cascade selection and caster cull (C2). **Written and measured.**
4. TAA motion bookkeeping only for objects that changed (B7). **Skipped (2026-11-11):** at most about 2 ms, most of it only reachable once step 5 gives skinned objects stable palette offsets, and TAA may be rewritten.
5. Retained avatar groups and dirty-list preparation (B1–B6). Largest change; removes the floor. **In progress; see "Step 5".**
6. Render thread.
7. Impostor repairs (D), then the GPU options in E.

Separately: raise fetch concurrency or move to HTTP/2 (F). **Fetch workers raised from 16 to 32 on 2026-11-11** (`AssetStreamer::default_fetchers`; the pipeline now accepts up to 64). The reference viewer defaults to 8 texture + 8 mesh connections and allows 12 + 32, so this is above its defaults and within its ceiling; Prism's pool is shared, so all 32 can serve one kind. Not measured: capture an arrival and compare `fetching` with `fetch_workers`, since the per-download memory reservation can cap concurrency below the worker count.

## Step 1: pose bounds without CPU palettes

### What changed

- `src/skin_joint_bounds.h` (new; standard library and SSE only): per-section, per-joint extents stored in each joint's own space (`JointBoxSet`, `JointBoxBuilder`); evaluation of a pose's bounds from joint matrices (`prepare_joint_box_transforms`, `evaluate_joint_boxes`); a certificate that a bind × joint product meets the existing palette validity rule without forming it (`check_skin_factor`, `certainly_valid`).
- `avatar_pose.h/.cpp`: `prepare_skin_geometry` takes an optional `const ResolvedSkin* binding` and fills `SkinGeometry::joint_boxes`. `prepare_pose_rig` fills `PoseRig::bind_checks` and `PoseRig::palette_required`. `evaluate_pose`, when `PoseEnvironment::cpu_palettes` is false, checks each joint once per avatar, certifies each palette from its factors (forming one product only where inconclusive, so validity is unchanged), bounds each skin as the union of its section bounds, and leaves palette contents unformed.
- `scene.h`: `SkinPose::palette_deferred`. The palette vector keeps identity and size; contents are not formed.
- `skin_palette.h`: a `SkinPaletteValidation` constructor taking a precomputed result; `expand_skin_palette()` to form a deferred palette on the CPU.
- `avatar_frame.h/.cpp`: `AvatarFrameCoordinator::set_cpu_palettes(bool)`, default true so existing tests and tools keep the reference path; both `prepare_skin_geometry` call sites pass the binding.
- `main.cpp`: the viewer calls `set_cpu_palettes(false)` by default. `--cpu-pose-palettes` restores the old path; `--cpu-skin-palettes` implies it.
- `renderer.cpp`, three small edits: in `valid_palette`, a deferred palette is never scanned; in the CPU upload fallback near line 2108, a deferred palette is formed with `expand_skin_palette`; in the probe-shadow key, a deferred palette contributes its revision instead of its contents.
- Tests: `tests/skin_joint_bounds_tests.cpp` (new; CTest `skin_joint_bounds`, in the unit set) and a deferred-mode block in `tests/avatar_pose_tests.cpp`. `CMakeLists.txt` and `doc/performance/captures.md` updated.

### What has been verified

- `skin_joint_bounds_tests` built and passed with g++ 11 on Linux.
- `avatar_pose.cpp`, `avatar_frame.cpp` and `tests/avatar_pose_tests.cpp` pass a g++ syntax and type check against declaration-only DirectXMath stand-ins. Not linked, not run.
- `renderer.cpp` and `main.cpp` edits have not been compiled at all.

### To do

1. `build.bat --no-pause`; fix whatever MSVC rejects.
2. `ctest --preset release -L unit`, in particular `skin_joint_bounds`, `avatar_pose`, `avatar_frame`. Then `-L graphics`.
3. Crowd captures with and without `--cpu-pose-palettes`. Compare `avatar_pose_palette_ms`, `avatar_pose_bounds_ms`, `avatar_worker_ms`, `avatar_join_ms`. Before: 38.4, 17.7, 57.7 and 6.5 ms at 66 avatars.

### Measured (2026-11-11)

Two live captures, same build, same spot, Unlimited full avatars, other settings as the baseline. Medians. Not controlled: the crowd changed between captures (77 avatars and 13,084 palettes on the reference path, 69 and 11,935 on the new path, about 9% less skinned work), captures are 7 s, and the camera moved slightly.

| | `--cpu-pose-palettes` | Default (deferred) | Change | Per palette |
|---|---:|---:|---:|---:|
| Capture | `20261111-073726` | `20261111-073314` | | |
| Avatars / skin palettes | 77 / 13,084 | 69 / 11,935 | | |
| `avatar_worker_ms` (summed) | 55.4 | 18.7 | −66% | −63% |
| `avatar_pose_palette_ms` (summed) | 34.9 | 8.2 | −77% | −74% |
| `avatar_pose_bounds_ms` (summed) | 18.1 | 5.3 | −71% | −68% |
| `avatar_join_ms` | 6.2 | 1.8 | −71% | |
| `avatar_finish_ms` | 9.5 | 4.7 | −51% | |
| `cpu_app_prepare_ms` | 15.4 | 9.4 | −39% | |
| `cpu_renderer_pre_present_ms` | 28.4 | 25.3 | −11% | |
| `cpu_pre_present_ms` | 43.6 | 34.5 | −21% | |
| Frame (ms) / fps | 44.7 / 22.4 | 35.4 / 28.2 | | |
| `invalid_skin_instances` | 0 | 0 | | |

The pose-worker and join savings are far larger than the 9% load difference and are the step 1 result. The renderer-side drop (3.1 ms) is about what 8% fewer instances would give and should not be credited to step 1. The reference capture matches the 2026-11-10 baseline (57.7 / 6.5 ms), so the old path is unchanged. Main-thread avatar work that remains after the join: `avatar_scene_ms` 2.8, `avatar_gather_ms` 1.4, and about 2.9 ms of `avatar_finish_ms` outside the join.

### Known differences from the reference path

- Bounds are conservative but not bit-identical. With axis-aligned bind matrices they match; with rotated ones the box can be a few percent larger. Section centers, which order blended faces, can shift slightly, so image-comparison tests are the ones to watch.
- Whole-mesh bounds are the union of section bounds, so vertices outside every section no longer widen them.
- Geometry prepared without a binding (some tests) keeps the CPU palette path even when deferral is requested.

### Noticed, not acted on

- A joint scaled to zero (a common trick for hiding body parts) fails the palette validity rule, so every mesh bound to it is dropped entirely. That matches the old behaviour but may not be what is wanted.
- The old mesh-space influence bounds are kept alongside the new joint-space ones for the reference path. Once the new path is trusted they can go.

## Step 2: automatic alpha mask

### What was wrong

Two separate causes put faces in the sorted transparent pass that did not need to be there:

- A face with no authored alpha mode was blended whenever its texture had any texel with alpha below 255 (C1).
- A face with a legacy material in blend mode was blended unconditionally (`renderer.cpp` `is_blended`). Blend is the default mode of every legacy material, so adding a normal or specular map to a face with a plain opaque texture made it blended. The reference viewer only blends such a face when the texture has an alpha channel or the face color has alpha (`LLPipeline::getPoolTypeFromTE`). This was not in the original review.

### What changed

- `texture_decode.h/.cpp`: `texture::alpha_is_mask()` classifies an image's alpha as a cutout when almost all of it, per pixel and averaged over 2×2 blocks, lies near 0 or 255 (more than 1/48 of samples between 32 and 207 disqualifies it, as does alpha confined to one half of the range without reaching its end). `Image::alpha_mask` holds the result; the decoder fills it for every non-opaque image. `asset_bundle.cpp` fills it for bundled images.
- `surface_material.h/.cpp`: `material::apply_texture_alpha()` settles a legacy surface's mode once the base image is known. Blend with no alpha in the image or face color becomes opaque. No authored mode with cutout alpha becomes a mask at cutoff 0.5. Face-color alpha, glow, other authored modes and PBR surfaces are untouched.
- `world_scene.h/.cpp`: `TextureResource::mask`; `bind_surfaces` calls `apply_texture_alpha` with the base texture's state.
- Nothing changed in the renderer or shaders: a masked surface already takes the opaque pass with an alpha test, casts shadows through the masked caster path, and is not an occluder.
- Tests: classification cases in `tests/texture_decode_tests.cpp`, mode cases in `tests/material_model_tests.cpp`. There is no end-to-end test through `WorldScene`.

### First capture: no effect (2026-11-11)

`20261111-075753` (90 avatars, Unlimited) against `20261111-073314` (69 avatars): blended faces were 72.7% of main-view faces in both (46,890 of 64,477 against 39,519 of 54,384). The two rules above changed essentially nothing in this crowd, so the blended faces have some other cause. Two additions followed:

- **Invisible faces.** A face whose color alpha is 0 with no glow (or a PBR blend face with base alpha 0) was drawn as a blended face that shades nothing. Mesh bodies hide sections this way, so a crowd may hold many. The reference viewer does not draw them (`llvovolume.cpp`, "100% transparent, don't render"). `FaceMaterial::invisible` (`scene.h`) is set in `bind_surfaces`; the renderer and impostor preparation skip such faces in every drawing pass but keep them in the pointer-pick and selection passes, because invisible faces are still touchable. Whether this is the cause is a hypothesis until the next capture.
- **A breakdown to stop guessing.** `WorldScene::alpha_report()` counts every face in the scene by alpha treatment and reason; `main.cpp` writes it to the capture manifest as `alpha_faces` (keys like `avatar.blend.automatic.soft_texture`, `avatar.invisible`, `world.opaque.from_default_blend`). It counts the whole scene at capture start, not the faces in view.

### Second capture: the cause was invisible faces (2026-11-11)

`20261111-081550` (82 avatars, Unlimited) against `20261111-075753` (90 avatars, before invisible faces were skipped). Medians. Not controlled: crowd size and membership, slight camera differences, 7 s captures.

| | Before | After |
|---|---:|---:|
| Avatars / instances | 90 / 20,371 | 82 / 19,761 |
| `transparent_candidates` | 46,890 | 3,317 |
| `opaque_candidates` | 17,587 | 17,725 |
| Blended share of main-view faces | 72.7% | 15.8% |
| `prepared_faces` | 76,960 | 28,923 |
| `candidate_triangles` | 71.4 M | 37.5 M |
| `gpu_transparent_ms` | 4.45 | 0.93 |
| `gpu_opaque_ms` | 3.88 | 4.01 |
| `gpu_shadow_depth_ms` | 8.14 | 10.42 |
| `gpu_renderer_ms` | 17.5 | 16.3 |
| `cpu_renderer_pre_present_ms` | 28.9 | 28.9 |
| Frame (ms) | 41.3 | 40.8 |

`alpha_faces` in the manifest (whole scene, 76,516 faces): 59.8% invisible (44,853 avatar, 917 world), 14.3% authored mask, 16.6% opaque with an opaque texture, 3.3% automatic mask, and about 5.8% blended for every reason combined. C1 as written in the review was wrong about the cause: the faces were not mostly-binary alpha, they were fully transparent faces being drawn.

What this is and is not:

- A GPU win in the transparent pass (−3.5 ms) and half the main-view triangles.
- **Not a frame-time win.** The frame is CPU-bound and renderer CPU did not move, because that cost is per instance, not per face (B1). An instance whose faces are all invisible still gets a palette, culling and preparation.
- Shadow depth rose 2.3 ms with the same shadow triangle count. Cause not established; masked casters run an alpha-tested pixel shader, but automatic masks were already active in the "before" capture.
- The automatic mask and default-blend rules account for 2,522 and 406 faces of 76,516. Correct, but small.

The manifest now also records `alpha_instances`: instances per owner and rigged or rigid, and how many of them draw nothing. From `20261111-084354` (74 avatars):

| | Instances | Draw nothing |
|---|---:|---:|
| Avatar, rigged | 11,298 | 5,310 (47%) |
| Avatar, rigid | 2,507 | 891 (36%) |
| World | 3,580 | 161 (4%) |
| All | 17,385 | 6,362 (37%) |

More than a third of all instances, and nearly half of all rigged avatar parts, have no drawable face. Each still gets a skin palette, pose bounds, culling and renderer preparation. Not publishing the avatar ones at all is a direct cut to the per-instance floor (B1) and to pose work, and is now the largest measured CPU lever short of step 5. It needs a decision first: such parts would stop taking pointer picks, and a part must come back the moment one of its faces becomes visible.

**Decision (2026-11-11): do not drop them.** People wear invisible attachments as click targets, so avatar parts with no visible face must keep taking pointer picks. Not pursued for now. A version that keeps picking would have to leave these parts out of drawing, culling and shadow preparation while still giving the pick pass their geometry and, for rigged parts, a palette; the pick pass only looks at instances under the pointer, so palettes could be formed on demand there. That is a larger change and belongs with step 5 (retained avatar groups), where a part's draw state and pick state can be separated properly.

### Differences from the reference viewer

- **Rigged faces are masked too.** The reference viewer never auto-masks rigged faces. Crowds are almost entirely rigged faces, so following it would leave most of C1 in place. Hair and other soft-edged alpha fails the classification and stays blended; what changes is hard-edged alpha on rigged meshes, which gets slightly harder edges and starts casting shadows. If this looks wrong on real avatars, the place to restrict it is `apply_texture_alpha`.
- The reference viewer treats any texture with an alpha channel as alpha, even if every texel is 255; Prism already treated those as opaque and still does.
- Classification is per decoded resolution, so a texture can change between blended and masked as it refines from its preview.

### To do

1. Live look at a crowd: hair, eyelashes, lace, fences and foliage are the cases to watch for hard edges or missing soft blending; faces that vanish entirely would point at a wrong mask.
2. Capture at Unlimited and compare `opaque_candidates`, `transparent_candidates`, `gpu_opaque_ms`, `gpu_transparent_ms`, `gpu_shadow_depth_ms` and the shadow triangle counts with `20261111-073314`. Shadow cost is expected to rise, because faces that were blended did not cast shadows and now do; step 3 addresses that.

## Step 3: shadow cascade selection and caster cull

### What changed

- `shaders/shadows.hlsli` `sun_visibility`: a receiver uses cascade 0 whenever it projects inside cascade 0's map, whatever its view depth. Near the map's border it blends to cascade 1 over a band (a guard of 8 texels of clip space, then 10% of the half extent). Before, the choice was by view depth with a blend between 14 and 16 m.
- `shadows.cpp` `fit`: cascade 0 takes the union of both cascades' depth ranges, because it now serves receivers beyond its own depth slice and is the only map holding the casters it covers.
- `shadows.h/.cpp` `Cascade::covers`: true when a caster's light-space footprint lies wholly inside the region where receivers use the map alone, with a margin.
- `renderer.cpp` caster cull: a caster in both cascades that cascade 0 covers (margin: three cascade 1 texels) is removed from cascade 1.
- `shadows.h` holds the guard and band as `receiver_guard` and `receiver_blend`; the shader repeats the numbers.
- Tests: depth union, `covers` and its footprint bound in `tests/shadow_tests.cpp`. `tests/renderer_shadow_smoke.cpp` asserted that both of its casters were in both cascades; the cube is covered by the near cascade, so it now expects one caster in cascade 1. Its image comparisons pass unchanged.

### Why it is exact

A directional shadow has the same light-space footprint as its caster. A caster inside the region where every receiver samples cascade 0 can only shadow receivers in that region, so cascade 1 never needs it. The margin covers cascade 1's filter width and normal offset for receivers just outside the region.

### Known differences

- Receivers between 16 m and the edge of cascade 0's map now use the finer map. The transition is at the map border in light space instead of a view-depth line.
- Cascade 0 gains casters that sit inside its footprint but outside its old depth range; its depth span is larger (same world-space bias, since bias scales with the span).
- If cascade 0 is invalidated after the cull (a capacity failure), casters removed from cascade 1 cast no shadow that frame. Before, receivers beyond 16 m would still have had them.

### Measured (2026-11-11)

`20261111-084354` (74 avatars, Unlimited) against `20261111-081550` (82 avatars, before step 3). Medians. Not controlled: the crowd was about 10% smaller (17,644 instances against 19,761), 7 s captures, slight camera differences.

| | Before | Step 3 |
|---|---:|---:|
| Avatars / instances | 82 / 19,761 | 74 / 17,644 |
| `shadow_1_casters` | 11,324 | 2,240 |
| `shadow_1_triangles` | 42.3 M | 1.5 M |
| `shadow_0_casters` | 10,542 | 9,271 |
| `shadow_0_triangles` | 41.7 M | 37.8 M |
| `gpu_shadow_depth_ms` | 10.42 | 4.90 |
| `gpu_renderer_ms` | 16.3 | 11.5 |
| `shadow_cull_ms` | 1.68 | 1.74 |
| `cpu_renderer_pre_present_ms` | 28.9 | 26.5 |
| Frame (ms) | 40.8 | 37.1 |

Cascade 1 lost 97% of its triangles and shadow depth time halved; that is far beyond the 10% load difference and is the step 3 result. Cascade 0's 9% drop matches the smaller crowd, so the extra casters it takes on from the wider depth range are not visible at this scale. The CPU and frame-time changes are about what 10% fewer instances gives and are not credited to step 3. Visual correctness at the cascade border rests on what was seen on screen, not on the capture.

### Still to check

Shadows that disappear or pop near the edge of the near cascade, roughly 20 to 26 m around the point 8 m ahead of the camera, at several sun angles.

## Step 5: per-instance preparation

### Offline benchmark

Live captures need a person and a crowd. For before/after work on renderer preparation there is a repeatable replay of a recorded crowd (private local recording, 64 avatar copies, 5,414 instances, all in view):

```bat
build\release\Release\prism.exe --hidden --world-replay build\avatars-20261105-035100-2040.events --asset-bundle build\avatars-20261105-035100-2040-assets --replay-time 40 --frames 2600 --no-vsync --indexed-indirect --avatar-workers auto --avatar-benchmark-copies 64 --camera-local 45 250 1375 -1 0 -.35 --view-size 3440 1369 --max-full-avatars 0 --taa --perf-capture <directory> --perf-seconds 8 --perf-warmup-frames 1800
```

`--max-full-avatars N` and `--taa` / `--no-taa` are new flags that override the settings the UI otherwise owns. Three runs of one build agreed within about 3% on renderer CPU, so smaller differences are noise. The replay is lighter than a live crowd (5,414 instances against 17,644, and about 0.9 µs of renderer CPU per instance against 1.5), so use it for proportions and before/after, and confirm wins live.

### Where `draw_prepare_ms` goes

`draw_prepare_ms` now has disjoint phase timers in captures: `draw_prepare_retain_ms`, `_transform_ms`, `_bounds_ms`, `_admit_ms`, `_objects_ms`, `_fit_ms` (`frame_metrics.h` describes them). Shadow caster tests and occlusion run between phases and keep their own timers. Replay baseline, medians of three runs: frame 6.7 ms, renderer CPU 4.85, `draw_prepare` 2.70 of which objects 1.01, retain 0.49, shadow caster tests about 0.38, bounds 0.34, fit 0.09, admit 0.04; outside it, indirect records 0.68, resource preparation 0.68, occlusion 0.27. There is no single dominant pass.

### 5a: retained objects found by list position (measured on the replay)

The retained-object bookkeeping hashed every versioned instance twice per frame and then walked the whole table looking for departures. An identity that keeps its list position now reuses last frame's entry (`IndirectState::active_identities`), and the table walk is skipped when every entry was seen. `draw_prepare_retain_ms` 0.49 → 0.24, `draw_prepare_ms` 2.70 → 2.39, renderer CPU 4.85 → 4.62 (two runs each side; the phase change is well outside noise, the renderer total is at its edge). Not yet captured live.

### 5b: bounds, frustum and shadow caster tests in the pooled pass (measured on the replay)

The transform pass already ran on the preparation pool (up to four workers, 2,048 instances or more). Bounds, the main and probe frustum tests, and the shadow caster tests were two further single-threaded loops over every instance. They now run in the same pooled pass, one contiguous range per worker; counters and the HUD depth range are gathered per range and merged on the main thread, and a missing mesh is recorded and raised after the pass instead of thrown from a worker. `draw_prepare_instances_ms` replaces `_transform_ms` and `_bounds_ms`, and `shadow_cull_ms` is now cascade setup only.

| Replay, medians of two runs | After 5a | After 5b |
|---|---:|---:|
| Transforms + bounds + caster tests | 0.75 | 0.18 |
| `draw_prepare_ms` | 2.39 | 1.77 |
| Renderer CPU before Present | 4.62 | 3.93 |
| Frame (ms) | 6.49 | 5.78 |

Visible instances and shadow caster counts are identical before and after. With 5a, renderer CPU on the replay is down from 4.85 to 3.93 ms (19%). Not yet captured live.

### 5a + 5b live (2026-11-11)

`20261111-093033` (61 avatars, 18,301 instances) against `20261111-084354` (74 avatars, 17,644 instances). Unlimited, streaming settled in both (no fetch, decode or upload queue). Medians. Not controlled: crowd membership (fewer avatars but 4% more instances), 7 s captures, slight camera differences.

| | Before | After 5a + 5b |
|---|---:|---:|
| Instances | 17,644 | 18,301 |
| `draw_prepare_ms` | 13.00 | 8.39 |
| `cpu_renderer_pre_present_ms` | 26.51 | 21.30 |
| `cpu_app_prepare_ms` | 9.29 | 9.00 |
| `cpu_pre_present_ms` | 35.87 | 30.15 |
| Frame (ms) / fps | 37.1 / 26.9 | 31.2 / 32.1 |

Renderer CPU fell 5.2 ms with slightly more instances, which is the step 5 result so far. What remains in `draw_prepare_ms` (8.39): objects 4.39, retain 1.17, the pooled instance pass 0.85, shadow fitting 0.63, admission 0.26, and about 1.1 outside the phase timers. Outside it: indirect records 4.28, occlusion 2.59, resource preparation 1.99, shadow submission 1.77.

### 5c: per-object loop overheads (measured on the replay)

Three sequential costs in the per-object loop, removed without changing its structure:

- The palette-offset map (`frame.skin_offsets`) was an `unordered_map` rebuilt every frame: one node allocation per skinned object, about 11,000 per frame in a live crowd. It is now `PointerOffsets` (`src/pointer_offsets.h`), a flat table that keeps its storage and clears in constant time. Unit test in `tests/retained_table_tests.cpp`.
- `GpuSkinPalette::add` looked up the joint set in a hash map for every part. An avatar's parts are consecutive and share one joint set, so it now remembers the last one.
- The shadow-prepare timer read the clock twice per object while capturing. It now times the shadow-only pass once.

Replay, two runs each: `draw_prepare_objects_ms` 1.00 → 0.73 and 0.77; `draw_prepare_ms` 1.77 → 1.32 and 1.43; renderer CPU 3.93 → 3.30 and 3.51. The two "after" runs differ by 6%, more than earlier pairs, so read the renderer total as "about 3.4". Palette, matrix, prepared-instance and caster counts are unchanged. All 113 tests pass. Not yet captured live.

Cumulative on the replay for step 5: renderer CPU 4.85 → about 3.4 ms.

Live (`20261111-095033`, 81 avatars, 18,712 instances, 11,760 palettes, against `20261111-093033`, 61 avatars, 18,301 instances, 11,092 palettes; settled, Unlimited): `draw_prepare_objects_ms` 4.39 → 3.64 and `draw_prepare_ms` 8.39 → 7.31 with 6% more palettes. Renderer CPU 21.30 → 20.97 and frame 31.2 → 32.0 ms: the loop's saving is real but under 1 ms, and the larger crowd (20 more avatars, application side +0.9 ms) hides it in the totals. `shadow_prepare_ms` rose from 0.63 to 1.14 because it now times the whole shadow-only pass, including the scan past objects it skips, instead of only the objects it prepares; it is a change of definition, not a regression.

Remaining renderer CPU at this point (20.97 ms): indirect records 4.43, per-object loop 3.64, occlusion 2.89, resource preparation 2.22, shadow submission 1.83, retained bookkeeping 1.17, pooled instance pass 0.88, shadow fitting 0.66. Application side 9.88, of which avatar finish 4.58 and scene publication 2.86.

### 5d: descriptor walk reused while resources are unchanged (measured on the replay)

Each frame walked every published instance to write mesh and texture descriptors for the frame slot and to hold references to those resources (B4; `indirect_setup_ms`, 2.6 ms live). `IndirectState::resource_epoch` now advances whenever that set can change: an object arrives, leaves, changes content or position in the list; a mesh or texture upload completes; a mesh or texture is removed; an index page is published; the visibility mode switches. While a slot's `walk_epoch` matches, the walk is skipped and the slot keeps the references, index pages and unpaged index buffers from its last walk. The walk now covers every published object with a ready mesh, in view or not, so camera movement cannot invalidate it. A slot whose walk is stale releases its references at its fence, and all slots release them at shutdown. `indirect_descriptor_walks` in captures is 1 on frames that walked. Test hooks that swap index pages directly call `Renderer::invalidate_indirect_resources()`.

Replay: `indirect_setup_ms` 0.39 → 0.04; about 10% of frames still walk.

### 5e: occlusion projection and tests in the pool (measured on the replay)

Screen-bound projection and the depth-pyramid tests are per-instance and read-only, and now run through a small `pooled` helper on the preparation pool; occluder candidates are gathered per range and concatenated in order. Replay: `occlusion_ms` 0.28 → 0.12, same test and cull counts.

With 5d and 5e the replay's renderer CPU is about 2.9 ms (4.85 at the start of step 5) and the frame 4.55 ms. All 113 tests pass. Not yet captured live.

### Next, in order

1. Split the per-object loop (`draw_prepare_objects_ms`, 4.4 ms live before 5c and more than half of `draw_prepare`) into a short sequential part (palette and morph slot allocation) and a parallel part (matrices, constants).
2. Retained avatar groups: stable palette ranges per part, one bound per avatar. This also removes the TAA record churn (step 4) and is where draw state and pick state can be separated for parts that draw nothing.

## Step 6: overlapping application work with drawing

### What can overlap

The renderer reads the scene by pointer and the main thread mutates it (avatar publication, world updates, mesh and texture admission, UI geometry, pointer picking from window messages). Without an immutable scene snapshot, the only main-thread work that touches neither the scene nor the renderer is the avatar coordinator's begin and the wait for its pose workers: about 1.4 + 1.5 ms live. Scene publication (2.9 ms) cannot overlap. A full render thread, where the frame costs the renderer's time alone, needs that snapshot and is not started.

### 6a: next avatar frame begun before the draw (measured on the replay)

`main.cpp` begins the next avatar frame immediately before `renderer.draw`, after every reader of the current frame's avatar results has run. The pose workers then run during the draw and the next frame's `finish` no longer waits. The pose target is advanced by the last frame interval (capped at 100 ms), so poses are evaluated for roughly when they will be shown. Default: on in live sessions, off in bounded runs so replays and tests stay deterministic; `--overlap-avatars` and `--no-overlap-avatars` force it. Not used with `--avatar-benchmark-alternate`. The UI's animation-preview callback used to call the coordinator directly, which is illegal while a frame is in flight; it is now queued and applied before the next begin. A frame begun before the loop exits is finished after it.

| Replay, two runs each | Off | On |
|---|---:|---:|
| `avatar_join_ms` | 0.71 | 0.00 |
| `cpu_app_prepare_ms` | 1.52 | 0.80 |
| `cpu_renderer_pre_present_ms` | 2.96 | 3.37 |
| `cpu_pre_present_ms` | 4.48 | 4.17 |
| Frame (ms) | 4.69 | 4.39 |

The join wait is gone, but the renderer's own preparation is 0.4 ms slower while the pose workers run beside it, so the net gain is about 0.3 ms (6%) on the replay. The cause of the slowdown is not established (the renderer's four-thread preparation pool and the eight pose workers now run at the same time). The automated tests do not exercise the overlap; it needs a live session, in particular the player's own avatar while moving and UI animation previews.

### 6b: avatar thread beside the draw, renderer on a scene snapshot (measured on the replay)

Replaces 6a and uses the same switch (`--overlap-avatars`, default on in live sessions only).

Moving the renderer to its own thread was considered and not done: the scene calls into the renderer throughout its update (mesh and texture admission, removal, readiness), the UI creates GPU resources, and window messages trigger picks, so every one of those entry points would have to become safe against a draw in flight. The other side was moved instead, which gives the same overlap for the work that can overlap:

- `src/scene_snapshot.h` `SceneSnapshot`: the renderer draws from a private copy of the instances, kept between frames. An instance whose identity and content revision are unchanged is refreshed without recopying its face list (the pair certifies it, per `Instance`); a change of membership or order carries survivors over by identity. Unit test in `tests/scene_tests.cpp`.
- `WorldScene::publish_avatar_poses`: the part of avatar publication that needs neither the renderer nor asset requests (poses and skins of components already installed). It reports whether anything was left (arrivals, departures, content changes, abandoned uploads) and marks those groups so `publish_avatars` with the same frame completes them.
- `main.cpp` `FrameWorker avatar_thread`: just before `renderer.draw`, the main thread does the main-thread part of the avatar begin (targets, UI animation-override context, view, copies of the impostor lists) and starts the helper, which runs the coordinator's begin, its finish (the wait for pose workers) and `publish_avatar_poses`. The main thread waits for it immediately after the draw returns, before anything reads the scene or the avatar results. At the usual place in the next iteration it runs the world update and, only if the helper reported leftovers, the full `publish_avatars`.
- Reported `avatar_begin_ms`, `avatar_finish_ms` and `avatar_scene_ms` then include the helper's time and are no longer main-thread time; `cpu_app_prepare_ms` shows the main-thread effect, and `instance_gather_ms` is the snapshot cost.

Rule this depends on: between starting the helper and waiting for it, the main thread touches neither the avatar coordinator, the world scene nor `deferred_begin`. The renderer and UI never reference the world scene (checked by search).

| Replay, two runs each (another game was running on the machine) | Off | On |
|---|---:|---:|
| `cpu_app_prepare_ms` | 1.66 | 0.43 |
| of which `instance_gather_ms` (snapshot) | 0.00 | 0.29 |
| `cpu_renderer_pre_present_ms` | 3.15 | 3.78 |
| `cpu_pre_present_ms` | 4.84 | 4.26 |
| Frame (ms) | 5.12 | 4.51 |

Main-thread application work fell by 1.2 ms including the snapshot, but the renderer ran 0.6 ms slower beside the helper and pose workers, as with 6a. Net 0.6 ms (12%) on the replay. Prepared instances, palettes and face counts are identical. All 113 tests pass, but they run with the overlap off; the replay is the only automated exercise of it. Not yet run live. The renderer slowdown under overlap is unexplained and is the next thing to look at: it gives back half of what the overlap gains.

Live (`20261111-110807`, 61 avatars, 18,552 instances, against `20261111-103706`, 72 avatars, 18,576 instances; Unlimited, VSync off). Arrivals, departures, outfit changes, a teleport and a UI animation preview were tried and looked right. Not controlled: crowd membership, and the new capture was taken with textures still streaming (median 10 fetches in flight, descriptor walk on 225 of 309 frames against 111 of 268).

| | Before | 6b |
|---|---:|---:|
| `cpu_app_prepare_ms` | 7.51 | 3.86 |
| of which `instance_gather_ms` (snapshot) | 0.00 | 1.19 |
| `cpu_renderer_pre_present_ms` | 18.50 | 18.10 |
| `indirect_setup_ms` | 0.41 | 2.14 |
| `cpu_pre_present_ms` | 26.47 | 22.78 |
| Frame (ms) / fps | 27.7 / 36 | 23.7 / 42 |
| Frame p95 / p99 (ms) | 38.4 / 90.8 | 34.2 / 36.9 |

The main thread's application work halved, snapshot included. Renderer CPU is level even though this capture walked descriptors on most frames, so once streaming settles the frame should be about 2 ms shorter still; the viewer's own counter read 45 to 50 fps after settling, which is consistent but was not captured. The snapshot costs 1.2 ms live and is a plain loop over every instance; it is per-index work that could run on the preparation pool.

### 6c: snapshot refresh on a worker pool (measured live)

`SceneSnapshot::update` takes an optional range runner; `main.cpp` gives it a pool of up to four threads for scenes of 2,048 instances or more. The identity check that selects the fast path runs inside the same pass, and a change of membership or order still falls back to the single-threaded carry-over. Replay: snapshot 0.29 → 0.10 ms.

Live, settled (`20261111-111807`, 62 avatars, 18,912 instances; descriptor walk on 47 of 399 frames) against the previous capture (`20261111-110807`, 61 avatars, 18,552 instances, still streaming, walk on 225 of 309 frames):

| | 6b, streaming | 6c, settled |
|---|---:|---:|
| `instance_gather_ms` (snapshot) | 1.19 | 0.39 |
| `cpu_app_prepare_ms` | 3.86 | 2.50 |
| `indirect_setup_ms` | 2.14 | 0.36 |
| `cpu_renderer_pre_present_ms` | 18.10 | 17.06 |
| `cpu_pre_present_ms` | 22.78 | 19.87 |
| Frame (ms) / fps | 23.7 / 42 | 20.8 / 48 |
| Frame p95 / p99 (ms) | 34.2 / 36.9 | 30.3 / 38.2 |

Two things differ between these captures: the snapshot change (0.8 ms) and streaming having settled (about 1.8 ms of descriptor walk). Together they account for the 2.9 ms. All 113 tests pass with 6c.

At this point the main thread spends 2.5 ms on application work and 17.1 ms in the renderer: the frame is now almost entirely renderer preparation, led by the per-object loop (3.4), resource preparation (2.3), indirect records (2.0), shadow submission (1.5), the pooled instance pass (1.4), occlusion (1.0) and retained bookkeeping (0.9).

### After 6c: what was and was not done (2026-11-11)

- **The renderer "running slower beside the helper threads" is mostly a replay artifact.** Comparing every timer with the overlap off and on, the renderer's own preparation and recording rose about 7% (0.2 ms); the rest of the apparent 0.6 ms was waiting for a GPU frame slot. The replay is GPU-bound now (CPU frame about 3.9 ms, GPU about 4.5 ms), so on the replay read `cpu_record_ms` and the phase timers, not `frame_interval_ms` or `cpu_renderer_pre_present_ms`. Live, where the CPU frame is more than twice the GPU frame, renderer CPU did not rise when the avatar thread went in.
- **A renderer thread was not pursued (decided 2026-11-11; reopened 2026-11-13, when application work had grown to 4.3 ms still and 6.7 moving: see "Batching scene changes and the render thread").** The main thread's application work is 2.5 ms live, so that is the most it could save, and it would require every renderer entry point used by the scene, the UI and window messages to be safe against a draw in flight.

### 5f: per-object loop split, TAA state on retained objects (measured on the replay)

- The per-object loop is now a sequential pass that only hands out palette, morph and section-center slots (admission order matters there) and keeps the rare per-face work, followed by a pooled pass for what depends on the object alone: clip matrices, normal rows, the probe matrix and the copy of skinned section centers into their reserved range. The skin finiteness check moved into the pooled per-instance pass (`PreparedInstance::skin_finite`).
- Temporal AA kept last frame's transform, mesh, revision, palette and morph offsets in two `unordered_map`s rebuilt every frame. On the retained path that state now lives on `IndirectState::CachedObject` (`motion_*`), matched by frame number; the maps remain for the compatibility path. This is the bookkeeping half of step 4; the shader and the motion records are unchanged.

Replay, two runs each: `draw_prepare_objects_ms` 0.86 → 0.47, `resource_prepare_ms` 0.65 → 0.28, `draw_prepare_ms` 1.70 → 1.11, `cpu_record_ms` 3.19 → 2.26. Frame time did not move because the replay now waits about 1 ms per frame for the GPU. Counts unchanged. Tests: 112 of 113 in the full run; `avatar_frame` failed once there and then passed 12 times in a row on its own. It does not link `renderer.cpp`, the only file changed, so this looks like an intermittent failure of that test under load, not caused by this change; the failure message was not captured. Not yet run live.

Live, settled (`20261111-113342`, 67 avatars, 18,703 instances, 16,486 in view, against `20261111-111807`, 62 avatars, 18,912 instances, 16,617 in view; Unlimited, VSync off, TAA on). Motion under TAA and skinned meshes looked right. Not controlled: crowd membership.

| | Before | 5f |
|---|---:|---:|
| `draw_prepare_objects_ms` | 3.41 | 2.14 |
| `resource_prepare_ms` | 2.25 | 0.99 |
| `shadow_submission_prepare_ms` | 1.45 | 0.86 |
| `draw_prepare_ms` | 7.93 | 6.77 |
| `cpu_renderer_pre_present_ms` | 17.06 | 14.26 |
| `cpu_app_prepare_ms` | 2.50 | 2.43 |
| Frame (ms) / fps | 20.8 / 48 | 17.7 / 57 |
| Frame p95 / p99 / max (ms) | 30.3 / 38.2 / 113 | 28.9 / 31.9 / 49 |

Renderer CPU fell 2.8 ms at the same load. The shadow submission drop was not an intended effect of this change and is unexplained. What remains in the renderer's 14.3 ms: `draw_prepare` 6.8 (per-object loop 2.1, pooled instance pass 1.6, retained bookkeeping 1.0, shadow fitting 0.6, and about 1.4 outside the phase timers), indirect records 1.8 (object records 1.05), resource preparation 1.0, occlusion 1.0, shadow submission 0.9; about 2.8 ms is outside these timers.

### Correction: the renderer has no large untimed stretch

The breakdown above lists "about 2.8 ms outside these timers" and a later summary called it 4 ms. That was an arithmetic slip: occlusion, UI recording, the per-pass recording timers and several small phases were left out of the sum. `record_segment_*_ms` (seven contiguous segments of `cpu_record_ms`) and `draw_prepare_setup_ms` were added to check. On the replay the segments sum to `cpu_record_ms` exactly and each is explained by the timers inside it; the phases of `draw_prepare_ms` sum to within 2% of it. The renderer's time is spread over many pieces of about 1 ms, with nothing large hidden.

### 5g: shadow fitting in the pool; pooled passes may use eight workers (replay)

- The loop over retained objects that extends each cascade's depth range by its casters and gathers face counts now runs through `pooled`; each range fits a copy of the cascades and the depth ranges, validity and counts are merged. Replay: `draw_prepare_fit_ms` 0.088 → 0.046, same counts.
- `PreparationState::worker_count` was `min(4, cores − 2)`. It is now the larger of that and `min(8, cores / 3)`, so a 24-core machine uses eight and machines of eight cores or fewer are unchanged. **On the replay this is not a win:** the pooled instance pass went 0.172 → 0.18 and occlusion 0.112 → 0.13. The replay has only 5,400 instances, so its ranges may simply be too short to benefit; the live crowd has 18,700 and that pass costs 1.6 ms there. Keep it only if a live capture shows `draw_prepare_instances_ms` and `occlusion_ms` below 1.61 and 0.96; otherwise set `max_workers` back to 4.

All 113 tests pass.

Live, settled (`20261111-115033`, 61 avatars, 18,709 instances, 16,776 in view, against `20261111-113342`, 67 avatars, 18,703 instances, 16,486 in view; Unlimited, VSync off):

| | Before | 5g |
|---|---:|---:|
| `draw_prepare_instances_ms` | 1.61 | 1.12 |
| `occlusion_ms` | 0.96 | 0.83 |
| `draw_prepare_fit_ms` | 0.62 | 0.17 |
| `shadow_submission_prepare_ms` | 0.86 | 0.23 |
| `cpu_renderer_pre_present_ms` | 14.26 | 13.38 |
| Frame (ms) / fps | 17.7 / 57 | 17.0 / 59 |
| Frame p95 / p99 (ms) | 28.9 / 31.9 | 23.9 / 26.6 |

Both pooled passes are below the thresholds set above, so eight workers stay: at live scale the extra threads pay, unlike on the replay. `shadow_submission_prepare_ms` has now been 1.45, 0.86 and 0.23 in three captures without a change aimed at it; treat it as noisy until looked at.

The new `draw_prepare_setup_ms` is 1.20 ms live (0.10 on the replay). It is four cache sweeps that ran every frame: bound surfaces, cached palette validations, per-slot skin bindings, and the GPU skin palette's binding table.

### 5h: cache sweeps take turns (replay-tested)

Each of those caches already recognises a stale entry when it is looked up (expired owner, generation-checked handle), so the sweeps are housekeeping. They now run one at a time, on frames 0, 8, 16 and 24–26 of every 32. The one cache that relied on its sweep for correctness was `GpuSkinPalette`: a binding that died and whose address was reused would have been taken for the old one, so `add()` now checks the owner and releases the stale range itself.

Replay: `draw_prepare_setup_ms` 0.10 → 0.00; all 113 tests pass.

Live (`20261111-120130`, 57 avatars, 18,934 instances, 12,500 palettes, against `20261111-115033`, 61 avatars, 18,709 instances, 11,884 palettes): `draw_prepare_setup_ms` 1.20 → 0.01 median (mean 0.07; a sweep frame costs up to 1.5 ms) and `draw_prepare_ms` 6.05 → 5.33. Outfit changes, arrivals and departures looked right and `invalid_skin_instances` stayed 0. The frame as a whole is not comparable between these two captures: the new one was taken with textures still arriving (descriptor walk on 185 of 372 frames against 26 of 507, `indirect_prepare_ms` 2.00 → 2.65) and 5% more palettes, and reads 18.0 ms against 17.0.

## Frame spikes (2026-11-11)

Reported after the session's gains made them noticeable. Three separate things, from `20261111-120425` (forest, 5 avatars, 9,050 instances, 6.4 ms median) and the crowd captures:

1. **Dynamic reflection probe.** A probe with the dynamic flag recaptures every 0.1 s (`reflection_probes.cpp`; static probes every 1 s), six frames per capture. Each face frame redrew the probe's shadow map, which covers everything within the draw distance of the probe: about 6 M triangles on a third of all frames in the forest and about 20 M on half of all frames in the crowd. The existing reuse only applied while nothing in the map changed, which is never the case with animated avatars. **Changed:** a dynamic probe's six faces now share the map and cascade drawn for the first face (`share_probe_shadow` in `renderer.cpp`; the cascade is stored with the map so the matrices match). A moving caster's shadow seen in a reflection can be up to five frames old. Decided acceptable (2026-11-11): probes mainly supply light and colour to surrounding geometry. Static probes keep exact invalidation. `tests/renderer_probe_smoke.cpp` asserted the old behaviour for dynamic probes (redraw when a skin palette changes mid-capture) and now asserts one map per capture. All 113 tests pass. Not yet captured live. Open: whether a dynamic probe needs ten captures a second at all; the six face renders per capture remain.
2. **Two GPU stalls in the forest capture, unexplained.** Around rows 287–294 and 543–549 every GPU pass ran about 30 times slower for eight frames, including fixed-cost passes (TAA resolve 0.07 → 2.6 ms), and the CPU waited up to 23 ms for a frame slot. Probe captures happen throughout that capture without this, so it is not the probe. Everything slowing at once suggests something else using the GPU; another game may have been running. Needs another capture to see whether it recurs.
3. **Application hitches in the crowd.** In `20261111-120130` two frames took about 40 ms with `ui_controls_ms` about 6 and `world_update_ms` about 5.7 on frames where avatars arrived. Not investigated; the first may only occur while the performance panel is recording.

### After the shared probe shadow map (2026-11-11)

Forest (`20261111-122721`, not the same camera position as `120425`): probe-face frames that reused the map went from 18 of 309 to 342 of 510, and the mean probe shadow load from 1.81 M to 0.52 M triangles per frame. The two eight-frame GPU stalls recurred, about 1.9 s apart, with the other game closed. In this capture the slowdown starts four frames before any probe face (the probe's own GPU timer shows timers are attributed to the right frames), the stalled frames draw fewer objects than the median, and the stall coincides with scene changes (an avatar leaving, about 260 objects' content changing). RAM was not under pressure (about 20 GB free). Cause still unknown.

Crowd (`20261111-123121`, 67 avatars, 20,730 instances, 13,953 palettes, against `20261111-115033`, 61 avatars, 18,709 instances, 11,884 palettes; the new capture had some streaming, descriptor walk on 123 of 513 frames): probe-face frames that reused went from 54 of 342 to 269 of 362, and the mean probe shadow load from 10.2 M to 2.2 M triangles per frame. With 11% more instances and 17% more palettes, `cpu_record_ms` was 12.65 against 12.95 and the frame 17.5 ms against 17.0. `gpu_shadow_depth_ms` mean was level (2.44 against 2.46) under the larger load.

Process memory, for reference: the viewer holds 16 to 21 GB private (10 to 11.5 GB working set) in a crowd and about 10 GB in the forest. It was 18.5 GB in the first capture of the session, so none of this work raised it. Prism's own budgets account for 8 to 10 GB of that; the rest has not been broken down.

### Camera movement at 256 m draw distance (2026-11-11)

`20261111-124037` (open area, 11,400 instances, 256 m). Frames whose camera is still: 7.8 ms. Frames while zooming toward a building: 16.5 ms. The movement changes texture demand, so about 8 textures are in flight and something arrives on nearly every frame. Mean cost on the slow frames against the fast ones: indirect preparation +2.9 ms (descriptor walk +1.9; it ran on 545 of 1,253 frames), application side +2.7 (world update +1.1 of which texture visibility 0.6, snapshot +1.1 from recopying face lists of objects whose content changed), occlusion +1.0 (the depth buffer is rebuilt when the view changes), plus smaller amounts in lighting, uploads and present. Of the 503 frames that invalidated the walk, 355 had only texture causes (a texture ready or removed, or an object using a texture it did not use before).

### 5i: texture changes are per-slot events, not walks (replay-tested)

`IndirectState::texture_events` records each texture that became ready, went away, or was newly referenced by a published object. A frame slot whose walk is current applies the events it has not seen (`Slot::texture_event_cursor`): it writes that texture's two descriptors and takes a reference, or drops the reference if the texture is no longer ready. `Slot::texture_refs` is now keyed by descriptor index so one reference can be dropped. The list is trimmed once every current slot has applied an entry and is cut off with a forced walk if it ever exceeds 65,536. The full walk remains for object arrival, departure or movement in the list, mesh upload or removal, index page publication and a visibility mode switch.

Replay: walk frames 337 → 0 of 800 with the same number of texture events (about 250 ready/removed, about 4,900 newly referenced), mean `indirect_setup_ms` 0.116 → 0.036. All 113 tests pass, including the ones that make textures appear, disappear and get evicted. Not yet run live; the zoom test above is the case to repeat. A missed event would show as a white or wrong texture while content loads.

### 5i live (2026-11-11, after a restart)

`20261111-130149`, the same zoom at 256 m (1,367 frames; not the identical camera path). Against `124037`: frame median 9.2 → 7.5 ms, p95 18.5 → 14.7; still frames 7.8 → 5.6 ms, moving frames 16.5 → 13.2 ms. No GPU stall rows. The walk still ran on 328 frames (was 545). On moving frames `indirect_setup_ms` is 2.60 ms against 0.14 when still. The cause that remained: `indirect_stale_placed` about 1,047 per moving frame, which is objects changing position in the instance list as others stream in and out, plus mesh uploads (1.3 per frame), page publications (0.4) and departures (0.7). The other moving-frame costs are untouched: application side +2.45 ms (world update +1.0, snapshot +1.0), occlusion +0.7 (depth reuse 0.89 → 0.06), retain +0.45.

### 5j: mesh changes are per-slot events; list position no longer matters (replay-tested)

A retained object moving within the instance list changes nothing a slot refers to, so it no longer advances `resource_epoch` (`indirect_position_misses` still counts it). `IndirectState::mesh_events` records a mesh a published object started using, a mesh whose upload finished, and each mesh moved into a published index page; a current slot applies them (`Slot::mesh_event_cursor`) by writing the vertex and weight descriptors and taking the buffer, index buffer and page references. A position that published nothing last frame (new, or back from impostor capture) raises an event for its mesh. Departures no longer walk: what they referenced stays held, and `IndirectState::loose` asks for one clean-up walk at the next frame whose number is a multiple of 1,024. Mesh removal, a visibility mode switch and the test hook still walk at once. `indirect_stale_placed`, `_resources`, `_mesh_ready`, `_page` and `_departed` now count events, not walks.

Replay: 3 walks in 800 frames with 91 mesh-ready and 731 object-resource events; median `indirect_setup_ms` 0.043. 112 of 113 tests pass; `avatar_frame` failed once in the full run and once in ten repeats alone ("Grouped publication retained stale color after late appearance"), the same intermittent failure seen before this change, in a CPU-only test that does not use the renderer. Not yet run live. A missed event would show as an object drawn with the wrong geometry or missing while content loads.

### 5j live (2026-11-11)

`20261111-131552-300-30744-0`, the zoom at 256 m again (1,804 frames; about 8,100 instances against 11,400 in `124037`, so not the same load, and not the same camera path). Frame median 6.4 ms, p95 11.1, p99 14.1, max 21.3 (`130149`: median 7.5, p95 14.7). Still frames 5.1 ms, moving frames 10.9 ms. The walk ran on 10 of 1,804 frames (was 328 of 1,367) although positions shifted about 413 times per moving frame; `indirect_setup_ms` on moving frames 0.52 ms (was 2.60). The user reported it felt much better and saw nothing drawn wrongly.

What moving frames still cost over still ones (+5.8 ms): renderer recording +2.1 (draw preparation +1.0 of which retain +0.25, indirect +0.55, occlusion +0.5 from rebuilding the depth buffer, uploads +0.24), application side +1.2 (world update +0.47, snapshot +0.48, avatar finish +0.26), and about 2.3 ms outside the CPU timers before present (`cpu_pre_present_ms` grows by 3.4 of the 5.8; `gpu_renderer_ms` is flat). No single cause is left above about 0.5 ms; the 2.3 ms is not yet attributed.

## Live session after 5d, 5e and 6a (2026-11-11)

Settled: `20261111-102540` (74 avatars, 18,657 instances) against `20261111-095033` (81 avatars, 18,712 instances). Unlimited, VSync off. Medians. Not controlled: crowd membership; the new capture still had a little texture activity (up to 11 fetches in flight). The player's avatar and other avatars looked right with the overlap on.

| | Before | After |
|---|---:|---:|
| `avatar_join_ms` | 1.59 | 0.00 |
| `avatar_finish_ms` | 4.58 | 2.92 |
| `cpu_app_prepare_ms` | 9.88 | 7.73 |
| `occlusion_ms` | 2.89 | 0.92 |
| `indirect_setup_ms` | 2.67 | 3.44 |
| `draw_prepare_retain_ms` | 1.17 | 1.80 |
| `cpu_renderer_pre_present_ms` | 20.97 | 21.54 |
| `cpu_pre_present_ms` | 30.76 | 29.20 |
| Frame (ms) | 32.0 | 30.5 |
| `gpu_renderer_ms` | 10.4 | 7.3 |

- **6a works live:** the join wait is gone and the application side fell 2.2 ms.
- **5e works live:** occlusion fell 2.0 ms.
- **5d does not work live.** `indirect_descriptor_walks` was 1 on 249 of 264 frames: something invalidates the resource set almost every frame in a real scene, which the replay never does. Face records were also re-prepared for about 535 faces per frame (6 in the previous capture). Cause not established. Per-cause counters (`indirect_stale_*`, `indirect_position_misses`) were added to captures to find it, and a content change that leaves an object's mesh and texture set unchanged no longer invalidates.
- Renderer CPU did not fall overall: the occlusion saving was offset by the walk and retain phases being slower, possibly from the pose workers now running beside the renderer (seen on the replay too).

Follow-up capture `20261111-103706` (72 avatars, 18,576 instances) with the content-only fix and the counters: the walk ran on 111 of 268 frames instead of 249 of 264. `indirect_setup_ms` 3.44 → 0.41 (median), `indirect_prepare_ms` 5.22 → 2.10, renderer CPU 21.54 → 18.50, frame 30.5 → 27.7 ms. So content-only revisions were the main cause. What still invalidates it in a "settled" crowd: mesh uploads and index page publication (63 frames each, avatar LOD changes as people move), texture readiness or removal (27 frames) and object resource changes (28 frames); each event costs up to three walks, one per frame slot. A walk frame is about 3 ms longer than a skipped one, which shows up as uneven frame pacing, so the walk itself was then made cheaper: it visits each texture once through `texture_users` instead of once per object that uses it (replay-verified only).

Arrival: `20261111-102351` (15 s, starting a few seconds after landing). All 32 fetch workers were busy on every frame. The fetch queue went from 3,061 to 4,166 while 3,052 fetches completed (about 203 per second); the decode queue stayed at 0 to 3. Fetching is still the limit at 32 workers.

## Reflection probes in a still scene (2026-11-12)

Three live captures at one spot, taken to find what limits the frame in an ordinary busy region with few avatars. 3440×1369, RTX 5090, VSync on, TAA, shadows, ambient occlusion, 128 m draw distance, 6 avatars, 16 ready probes. Medians. Not controlled: VSync was on (the baseline above is VSync off); the camera was still within each capture but turned between them, so visible and prepared counts differ; captures are 4 to 7 s; streaming was idle but not otherwise checked.

| | `20261112-163117` | `20261112-164229` | `20261112-164559` |
|---|---:|---:|---:|
| Time of day | region day cycle | midday | midday |
| Reflection probes | on | on | off |
| Prepared instances | 23,880 | 24,801 | 19,477 |
| Main-view instances | 6,609 | 8,692 | 7,078 |
| Frames with a probe face | 394 of 394 | 241 of 241 | 0 of 268 |
| `probe_draws` | 11,136 | 11,745 | 0 |
| `indirect_object_upload_bytes` | 2.89 MB | 2.88 MB | 0.11 MB |
| `indirect_upload_ranges` | 3,034 | 3,116 | 194 |
| `indirect_object_upload_ms` | 1.21 | 1.21 | 0.09 |
| `shadow_submission_prepare_ms` | 1.18 | 1.23 | 0.00 |
| `cpu_record_ms` | 10.94 | 11.80 | 8.33 |
| `cpu_app_prepare_ms` | 3.65 | 3.74 | 3.60 |
| `cpu_pre_present_ms` | 15.40 | 16.57 | 12.70 |
| `gpu_renderer_ms` | 8.46 | 8.67 | 7.17 |
| Frame (ms) / fps | 17.4 / 57 | 18.6 / 54 | 14.9 / 67 |
| Frame p95 (ms) | 24.0 | 25.5 | 22.2 |

The frame is CPU-bound in all three: in `163117` the frame interval follows `cpu_pre_present_ms` (correlation 0.96) and not `gpu_renderer_ms` (0.13), and no frame waited for a frame slot.

### Probe faces dirty the object table

`indirect::Object::visibility.x` packs the per-view bits: main view, the two cascades, the probe view and the probe shadow map (`renderer.cpp`, the object loop in indirect preparation). The probe bit is a frustum test against the cube face captured this frame, so every new face changes it for a large share of objects, and `RetainedTable` marks a changed record dirty for all three frame slots. With the camera still and record cache misses at 0, 0.9 to 4.6 MB of object records were uploaded on every frame.

Evidence: in `163117` the upload size repeats with each probe's six-face sequence (2,286,144 then 2,443,968 bytes on the same two faces of both passes over one probe, and within 0.2% on the others). In `20261112-055142` (7,972 instances, probe faces on 450 of 1,346 frames) frames without a probe face upload 78 KB, about the avatar parts, and frames with one upload 1.0 to 1.8 MB, close to that scene's whole table.

The cost follows the number of dirty ranges, not the bytes (correlation 0.995 with `indirect_upload_ranges`, −0.81 with bytes). In `163117` frames where the whole table was dirty (about 265 ranges, 4.6 MB) cost 0.28 ms; frames with scattered flips (over 3,000 ranges, about 2.3 MB) cost 1.27 ms. Each range is one buffer write in `RetainedTable::upload`. The main-view and cascade bits are in the same field, so a camera turn or a moving sun should fragment the table the same way; that was not measured.

`indirect_objects_ms` (1.5 to 1.8 ms) does not depend on any of this: it is the loop that rebuilds and compares every record each frame, and belongs with the other per-instance walks below.

### The probe-shadow reuse key

`shadow_submission_prepare_ms` fell from 1.2 ms to zero with probes off and sun shadows still on, so all of it is probe work. The only probe-specific code in that stretch is the reuse key (`shadows_->probe_candidate_key`), which appends every probe-map caster's index, mesh, world matrix, bounds, identity and content revision to a byte buffer each frame and compares it with the last one. It was not timed on its own.

### Why probes capture on every frame: not established

All 16 probes were recaptured in rotation, 12 frames each, with no idle frames. What was tested or read:

- **Not the day cycle alone.** With the region day cycle the environment is sampled from the system clock each frame (`main.cpp`, `frame_environment`), so the light constants change every frame and `probe_content_revision_` advances every frame; static probes then never match their revision. Midday is constant, and `164229` still captured on every frame. The per-frame invalidation under a day cycle follows from the code and has not been measured in isolation.
- **Not moving lights.** The light grid was rebuilt on 2 of 394 frames and 0 of 241.
- **Candidate: scene updates.** Any change to a non-avatar object advances `static_scene_revision_` (`world_scene.cpp`), which invalidates every probe. `indirect_content_updates` was non-zero on 135 of 394 and 75 of 241 frames here, against 13 of 1,346 in `055142`. A round of 16 probes takes about 3.5 s, so one update every few seconds is enough. The counter does not separate world objects from avatar parts.
- **Candidate: dynamic probes,** which recapture every 0.1 s whatever else happens (see "Frame spikes"). Captures do not record probe flags.

To settle it, record the probe content revision and the captured probe's flags per frame.

### What is left with probes off

`164559`, 12.7 ms before Present at 19,477 instances with the camera and scene still:

- Per-instance walks, about 5.1 ms: `draw_prepare_retain_ms` 1.60, `indirect_objects_ms` 1.54, `draw_prepare_objects_ms` 0.88, `draw_prepare_instances_ms` 0.42, `indirect_setup_ms` 0.31, `draw_prepare_admit_ms` 0.18, `indirect_cleanup_ms` 0.13. This is the floor step 5 is meant to remove.
- Application side 3.6 ms, of which `capture_collect_ms` 0.92 is instrumentation.
- Other renderer recording, about 3.5 ms: passes 1.0, skin resources 0.63, shadow preparation 0.55, occlusion 0.47 and smaller parts.
- About 1.7 ms per frame between Present returning and the next frame starting that no timer covers (interval minus `cpu_pre_present_ms` minus `cpu_present_ms`); the same in `163117`.
- Texture visibility: every 250 ms, two consecutive frames carry `texture_visibility_ms` on the application thread, about 6.7 ms and then about 2.6 ms in `163117` (`texture_visibility_objects` 23,626, lights 246). These frames set the p95. `captures.md` says the scan runs on the streaming worker; what the application thread spends here has not been looked at.

### Not done

1. Bridge small gaps between dirty runs in `RetainedTable::upload` (re-writing a clean record is harmless; the CPU copy is the truth). No longer needed for view bits (item 2); still open for scenes where many objects move.
2. **Done 2026-11-13.** The per-view bits are out of the retained record, in a small buffer of their own.
3. **Done 2026-11-13.** The probe-shadow reuse key is gone; a capture's faces share one map.
4. **Partly done 2026-11-13.** Captures now record what is needed to see why probes capture (`probe_revision`, `probe_capture_kind`, `probe_refresh_held`), and static probes refresh at most once per hold while changes keep coming. Which change it was at the live spot is still not known.

## Graphics features and the GPU (2026-11-13)

Taken after skin shading, soft and contact shadows, ambient occlusion, the region sky and haze, volumetric fog and projector shadows went in, because the viewer felt slower.

### Live capture

`20261113-112640`: 3440×1369, RTX 5090, VSync off, 556 frames in 8.6 s, 256 m draw distance, region day cycle, 14 avatars, 18,727 instances (8,008 in the main view), 3.3 M main-view triangles, 128 selected lights, 34 projectors of which 8 shadowed, 6 ready probes. Everything on: TAA, soft and contact shadows, ambient occlusion, skin, volumetric fog. Medians. Not controlled: a different spot and draw distance from every earlier capture, so nothing here is a before/after.

| | ms |
|---|---:|
| Frame / fps | 14.55 / 69 |
| `cpu_pre_present_ms` (application 3.15, renderer 8.96) | 12.17 |
| Not covered by a timer (interval minus pre-Present minus Present) | 2.07 |
| `gpu_renderer_ms` | 10.54 |
| — `opaque` | 5.48 |
| — `transparent` (1.35 M fragments) | 1.85 |
| — `shadow_depth` | 1.39 |
| — `projector_shadow_depth` / `probe_capture` | 0.27 / 0.27 |
| — ambient occlusion, tone map and bloom, TAA, water, contact shadows, fog, skin diffusion together | about 1.1 |

- **The frame is CPU-bound here.** The interval follows the previous frame's `cpu_pre_present_ms` (correlation 0.97) and not `gpu_renderer_ms` (0.34); no frame waited for a frame slot. The CPU breakdown is the one from 2026-11-12: per-instance walks, probe side costs, the untimed 2 ms.
- **The GPU is close behind, and the cost is in the material shader, not the new passes.** `opaque` and `transparent` are 7.3 of 10.5 ms; all the new full-screen passes together are about 1 ms. For scale, `opaque` was 1.9 to 2.7 ms at 3.7 M triangles on 2026-11-12 (`055114` to `055142`) and 2.8 ms at 36.6 M in the 2026-11-11 crowd baseline. A lighter scene is GPU-bound (the `0551` captures ran at 5.9 ms a frame with 5.9 ms of GPU), so this is where a lower frame rate comes from.
- **Probes still capture on every frame** (556 of 556), and the light grid was rebuilt on 555 of 556 frames (2 of 394 on 2026-11-12), so a light changed every frame; light constants are part of the probe revision (`probe_lighting_state_`), as the day cycle is.
- **The probe shadow map was redrawn on 401 of 556 frames** (20,141 draws, 6.5 M triangles). Those frames cost 1.27 ms of `shadow_submission_prepare_ms` against 0.59, and 1.40 ms of `gpu_shadow_depth_ms` against 0.86.

### Soft shadows, from an earlier same-spot set

`20261112-055114`, `055128`, `055142`: one spot, one build, VSync off, 3.69 M triangles, 20 lights. Soft shadows off to on: `opaque` 1.87 → 2.58 ms (+38%). Contact shadows on top: 2.58 → 2.65, plus the pass itself (about 0.1).

### Offline replay

The crowd replay from "Step 5" (64 avatar copies, 35.5 M triangles, 22 lights of which 15 projectors, one probe), with the settings file as it stood (skin, soft and contact shadows, ambient occlusion on), 800 frames each. It is GPU-bound (frame equals `gpu_renderer_ms`), and its opaque pass is mostly geometry, so it understates anything paid per pixel. Captures are in `build/performance/bench-20261113/`.

| Run | Frame | `gpu_renderer` | `opaque` | Projector depth | `shadow_submission_prepare` |
|---|---:|---:|---:|---:|---:|
| `--projector-shadows 0` | 6.09 | 6.13 | 2.69 | none | 0.00 |
| Default (2 projector shadows), twice | 7.23, 7.44 | 7.24, 7.43 | 2.71, 2.71 | 1.07 | 0.89 |
| + region sky (`--environment-reply fixtures/environment/region-legacy-day.xml --day-position 0.4`) | 7.58 | 7.55 | 2.99 | 1.07 | 0.89 |
| + `--volumetric-fog 0.2` | 7.48 | 7.47 | 2.89 | | |
| + `--projector-shadows 8` | 8.56 | 8.51 | 2.89 | 2.09 | 1.40 |
| the same, `--no-ambient-occlusion` | 8.32 | 8.27 | 3.00 | | |
| the same, `--no-shadows` | 6.08 | 6.23 | 2.45 | 2.08 | 1.38 |

- **Projector shadows:** each tile draws every caster in the light's frustum (23 M triangles for two tiles, 46 M for eight), and the draw ranges are built on the CPU (`build_shadow_ranges` in `renderer.cpp`), about 0.23 µs per caster per frame, where the sun's cascades use the GPU lists. Nothing is reused between frames while neither the light nor its casters move. `--no-shadows` leaves them on.
- **Region sky and haze:** +0.2 to 0.3 ms of `opaque` (7 to 10%) here; more where the screen is full of surfaces.
- **Fog and ambient occlusion:** their passes cost 0.07 and 0.16 ms; no measurable change inside `opaque` (differences are within the 0.1 ms run-to-run spread).
- **Sun shadows:** 2.3 ms of the 8.5: 1.70 depth, 0.44 inside `opaque`, the rest contact shadows and visibility.

### Projector shadow lists (done, replay only)

Temporary timers split the 0.89 ms at two shadows into the per-face walk over casters (0.43, a `RetainedTable::value` read per face to find its caster kind), the sort of each tile's ranges (0.32, its comparison follows three pointers), and the rest (0.14). A retained object now keeps its caster faces as merged ranges, made once and dropped when its records change; a tile appends them per object and nothing is sorted ([projector-shadows.md](../projector-shadows.md), "Submission").

| Projector shadows | `shadow_submission_prepare_ms` before | after | `cpu_record_ms` before | after |
|---|---:|---:|---:|---:|
| 2 | 0.89 | 0.26 | 3.64 | 2.85 |
| 8, region sky, fog | 1.40 | 0.33 | 4.12 | 3.13 |

One run each. At eight shadows the tiles drew the same 7,784 ranges, 46,397,513 triangles and 24 batches before and after. The frame did not change (8.56 ms both) because the replay is GPU-bound. `shadow_renderer`, `shadow_renderer_indirect` (which compares the GPU-scene path with the CPU-list path pixel for pixel), `projector_shadow_math` and thirteen other renderer tests pass. Not done: a live capture, and the validation build.

What is left is about 0.25 ms that does not depend on the tile count: the pass over instances reads each caster's retained object, mesh and range list.

### Read in the shader, not measured

Each is paid by every lit pixel of `shade` (`scene.hlsl`), blended fragments included:

- `filtered_sky` evaluates the analytic sky (`atmosphere_sky`) before `probe_lighting`, which overwrites the result wherever an automatic probe covers the pixel.
- `probe_lighting` samples the radiance and the irradiance cube of every probe in range. A legacy face with an environment value runs the whole loop a second time for a sharp reflection and discards the irradiance samples.
- Soft sun shadows take 8 gathers and up to 16 comparisons, in the far cascade as well (`soft_far_cascade`), and twice in the blend band.
- Each local light in the pixel's grid cell is evaluated in full; a projector adds one or two map samples and four shadow comparisons. The live spot had 128 lights against 20 in the `0551` set.
- `atmosphere_haze` recomputes per-frame values per pixel and reads two fog textures.
- With skin shading on and an avatar in range, every opaque face writes two more targets.
- The main view has no depth prepass and opaque draws keep input order (`visibility.hlsl` gives a depth key to blended draws only), so a surface drawn before what covers it is shaded in full.

### Not done

1. Live captures at one spot with one thing off at a time: projector shadows 0, probes off, soft shadows off, skin off, fog off, a fixed time of day (gradient sky, no haze). The replay cannot rank what is paid per pixel.
2. Projector shadows on the GPU. The depth pass follows triangles: 2.1 ms for eight tiles over the crowd, 0.27 ms live with only world casters. Three ways down, none started:
   - keep a tile's depth while its light and casters are unchanged (helps lamps over rooms, not crowds; needs tiles that keep their place and a per-tile clear);
   - redraw tiles in turn under a triangle budget (helps crowds; a moving caster's shadow then lags by the frames skipped);
   - a lower avatar LOD in shadow maps (helps crowds and the sun's cascades; the caster no longer matches the surface it shadows).
3. The probe items from 2026-11-12: changed the same day, see "Reflection probes: what was changed". Needs a live capture.
4. Whatever item 1 ranks first in the shader.

## The untimed 1.8 ms (2026-11-13)

Since 2026-11-12 every live capture had 1.7 to 2.1 ms per frame between Present returning and the next frame starting that no timer covered: a fifth of the frame at 120 frames a second.

**Timers.** Captures now time the four parts of the application's loop that lie outside `cpu_pre_present_ms` and Present (`loop_pump_ms` with `loop_messages`, `loop_head_ms`, `loop_avatar_wait_ms`, `loop_tail_ms`; captures.md, "Timing boundaries"). With them a frame interval adds up: the remainder is 0.04 ms on the crowd replay and 0.04 to 0.09 ms live.

**Where it was.** Two live captures at the busy spot, medians:

| | `20261113-130420` (the view of `125211`) | `20261113-130506` (the opposite way, 14 avatars) |
|---|---:|---:|
| Frame (ms) | 8.39 | 9.17 |
| `cpu_pre_present_ms` | 6.28 | 7.06 |
| `cpu_present_ms` | 0.17 | 0.17 |
| `loop_head_ms` | 1.76 | 1.80 |
| `loop_pump_ms` (`loop_messages`) | 0.00 (0) | 0.00 (0) |
| `loop_avatar_wait_ms` | 0.00 | 0.00 |
| `loop_tail_ms` | 0.01 | 0.01 |
| `gpu_renderer_ms` | 7.39 | 8.89 |

All of it is the loop head: the few lines between the message pump and the frame's start. The first of them is `Ui::graphics_settings()`, which the loop calls on every frame to learn the user's settings. It read each control out of the UI document with `GetElementById`, sixty-odd times, and RmlUi finds an element by id by walking the document, which in a live session holds the whole interface. Replays run without the interface, which is why the stretch was empty there.

**Change.** The elements are found once and kept as observers (`Ui::kept_element` in `ui.cpp`; an observer goes empty when its element is destroyed, and the element is then found again; the set is dropped when the document is replaced). Reading the values themselves is cheap. 12 of 12 selected tests pass, among them `ui` and `ui_indirect`, which change settings, read them back and rebuild the interface from disk. **Not measured:** no offline run has the interface, so the next live capture's `loop_head_ms` is the test.

**What to expect.** Without the 1.8 ms the CPU side of these two captures would be about 6.5 and 7.3 ms against 7.4 and 8.9 ms of GPU, so both views should become GPU-bound. That is a projection, not a result.

**Also in the UI, not touched.** `ui.cpp` and its companions call `GetElementById` in about 1,200 places. `ui_update_ms` is 0.49 ms a frame at this spot (`ui_context_ms`, RmlUi's own update, 0.35 of it); how much of the rest is lookups has not been looked at.

**Confirmed live.** `20261113-131834`, the first view again: `loop_head_ms` 0.02 (1.76), frame 7.08 ms (8.39), and the frame now waits for the GPU (`gpu_renderer_ms` 7.07, `frame_slot_wait_ms` 0.74). `20261113-131855`, the opposite view: `loop_head_ms` 0.03, frame 9.81 ms with 9.69 of GPU; its `transparent` pass was 3.75 ms against 2.55 in the capture before, with fewer fragments, which has not been looked at.

### Particles

The second capture has script particles in view, added recently, and nothing recorded what they cost: their simulation ran in an untimed part of `cpu_app_prepare_ms` and their draws inside `transparent`. Captures now have `particles_ms`, `particle_vertices`, `particle_runs` and a GPU stage `particle_draw` nested in `transparent` (captures.md, "Exact transparency").

They are cheap. In the three captures of `1318` and `1319`: 3,570, 6,174 and 7,431 vertices in 16, 31 and 33 runs; `particles_ms` 0.10, 0.30 and 0.34; `gpu_particle_draw_ms` 0.010, 0.012 and 0.014.

## Camera movement (2026-11-13)

`20261113-131913`: the camera carried through a forest and then left still, 938 frames, 13,010 instances, 12 avatars, same settings. Frames are split by whether the camera moved since the frame before (256 moved, 682 did not).

| | Still | Moving |
|---|---:|---:|
| Frame, median (ms) | 10.09 | 13.85 |
| Frame, mean / longest (ms) | 10.26 | 14.91 / 33.2 |
| `cpu_pre_present_ms`, mean | 9.66 | 13.29 |
| `gpu_renderer_ms`, median | 10.03 | 10.71 |

Still, the frame is GPU-bound (it waits 1.7 ms for a frame slot). Moving, it is CPU-bound. What the 3.6 ms is made of, as the mean a moving frame costs over a still one:

| | ms | Longest |
|---|---:|---:|
| `instance_gather_ms` (the scene snapshot) | +1.08 | 7.6 |
| `indirect_prepare_ms` (of which `indirect_setup_ms` +0.66) | +1.02 | 11.4 |
| `loop_pump_ms` (window messages; 7 a frame, up to 44) | +0.86 | 12.8 |
| `draw_prepare_ms` (of which `draw_prepare_retain_ms` +0.38) | +0.61 | 5.1 |
| `occlusion_ms` | +0.57 | 1.2 |
| `cpu_record_graphics_uploads_ms` | +0.54 | 5.5 |
| `world_update_ms` | +0.44 | 5.8 |
| `avatar_finish_ms` | +0.38 | 5.5 |

### The scene snapshot

Every long snapshot was a frame on which the number of instances changed: 57 frames, `instance_gather_ms` 3.4 median and 7.6 at most, against 0.24 median and 1.44 at most on the other 881. On moving frames where an instance arrived or left, `cpu_pre_present_ms` averaged 18.3 ms against 12.1.

`SceneSnapshot::update` (`scene_snapshot.h`) refreshes instance by instance while the list is the same, and otherwise carried instances over by identity through a hash table of the whole previous snapshot, built again on each such frame: 13,000 insertions and as many lookups for one arrival. **Changed:** the two lists are walked together first, looking for each instance up to 64 places ahead of the last match, and only what that misses is looked up, in a table of the instances the walk passed over. A list in a new order altogether gives up on the walk after a count of misses and uses the table as before. Survivors are never copied whole in either case (`scene` test: 600 instances with departures, arrivals, a move from the end to the front, a reversed run, and then the whole list reversed).

### Mesh removal

`indirect_setup_ms` was above 1 ms on 90 moving frames, and those are the frames with a full descriptor walk (82 in the capture, 1.98 ms of setup on average, in runs of up to 23 frames). Since 5j a walk is forced by a mesh removal, a visibility mode switch and the test hook; here meshes were removed on 40 frames (142 meshes), and each removal makes each of the three frame slots walk once.

**Changed:** a removal is a mesh event, as an arrival is (`try_remove_mesh`; the `mesh_events` loop of indirect preparation). A slot that meets the event lets go of the mesh's vertex and weight buffers unless a newer mesh has taken its descriptors, for which `Slot::vertex_refs` is now keyed by descriptor index as `texture_refs` is. Nothing draws with a removed mesh, so its descriptors are left as they are. An index buffer of a mesh that had no page stays held until the next clean-up walk (within 1,024 frames).

### Mouse moves

While the camera was dragged the pump dispatched 7 messages a frame at the median and up to 44, and took up to 12.8 ms. A mouse move reaches the window as a move message and a cursor request, and each asked the interface what lies under the pointer (`Ui::scene_at`, and RmlUi's own move handling), which walks the interface's document: three walks a move, at whatever rate the mouse reports.

**Changed:** `pump_messages` hands on only the newest move, after the moves and raw input that follow it and before anything else, so a click still follows the move that put the pointer there; raw input, which carries the camera's own motion, is handed on at once. Cursor requests take the cursor already chosen during the same pump (`update_camera_cursor`). That is three walks a frame at most.

### Tests

25 of 25 selected tests pass with all three: `ui` and `ui_indirect` (which drive the mouse through the window procedure), `scene`, the world, residency and streaming sets, and the renderer sets in both renderers. None of the three is measured: no offline run moves a camera through arriving content with a live interface.

### Second capture of the walk

`20261113-140012`, the same walk with the three changes above. **Not like for like:** 15,081 instances against 12,935, and a different path. 312 moving frames, 660 still.

| Moving frames | `131913` | `140012` |
|---|---:|---:|
| Frame, median / mean (ms) | 13.85 / 14.91 | 13.81 / 14.84 |
| Frame, 95th percentile / longest (ms) | 23.8 / 33.2 | 20.9 / 48.4 |
| Frames over 20 ms | 31 of 256 | 22 of 312 |
| Frames with a descriptor walk | 82 | 0 |
| `instance_gather_ms` on arrival frames, mean / longest | 3.71 / 7.6 | 2.67 / 3.9 |
| `loop_pump_ms`, mean / longest | 1.04 / 12.8 | 0.72 / 6.7 |
| `indirect_setup_ms`, mean / longest | 0.89 / 10.0 | 0.78 / 16.4 |
| `draw_prepare_retain_ms` on arrival frames, mean | 1.72 | 1.83 |

The walks are gone, the longest snapshot and the longest pump halved, and with 17% more instances the frame is no slower. It is not faster either. What the capture shows is left:

- **The snapshot on arrival frames is still 2.7 ms.** With the table gone, what is left is refreshing all 15,000 instances, which that path did on one thread (the unchanged-list path spreads it over the pool and takes 0.25 ms). **Changed:** both paths now refresh over the pool.
- **`indirect_setup_ms` spikes without a walk** (16.4, 13.0, 10.0 ms). The largest fall on frames with mesh removals and replaced textures (42 textures and 23 meshes on the worst). A frame slot holds its own references to the buffers and textures it draws with, and is often the last holder of one the scene let go of frames ago; dropping that reference destroys the resource there and then, which `deferred_release.h` puts at hundreds of microseconds each. **Changed, on that reading and not proven:** whatever a slot gives up while recording, and the sets it clears before a walk or when its frame completes, go to the background releaser (`release_later` and `Dropped` in `renderer.cpp`).
- **`draw_prepare_retain_ms` on arrival frames is 1.8 ms against 1.0.** About 9,600 objects a frame were found through the table, twice each, because their list position had shifted. **Changed:** an object is looked for where the last one found had moved to, then up to 64 places either side, and in the table last (`IndirectState::located`).
- **The pump is still 0.09 ms a message** on average, with some frames of 2 to 4 ms at the same message count, which holding back mouse moves did not explain. Captures now record the longest single message of each pump and its number (`loop_slowest_message_ms`, `loop_slowest_message`).

19 of 19 selected tests pass with these (the renderer, visibility, world, residency, streaming and scene sets). The crowd replay cannot check them: nothing arrives or leaves in it. Its last two runs also read 32% slower on every GPU pass with identical draw and triangle counts, while a game (`Balls.exe`) was running on the same GPU, so they say nothing about these changes; whether it was running during any of the live captures of this day is not known.

The two still views in this session: `20261113-135929` 7.93 ms (`gpu_renderer_ms` 7.97) and `20261113-140001` 9.31 ms (9.51).

### Third capture of the walk

`20261113-141708`, with the changes above. **Heavier again:** 18,160 instances and 17 avatars against 12,935 and 12 in the first walk, so it is slower in absolute terms (moving frames 18.8 ms median, still frames 10.8) and nothing compares across the three by frame time. 244 moving frames, of which 81 had an instance arrive or leave; 567 still. Means:

| | Still | Moving | Moving, arrival |
|---|---:|---:|---:|
| Frame (ms) | 11.26 | 18.04 | 21.20 |
| `cpu_pre_present_ms` | 10.53 | 16.30 | 19.58 |
| `cpu_app_prepare_ms` | 3.69 | 5.73 | 7.83 |
| — `instance_gather_ms` | 0.37 | 0.92 | 2.65 |
| — `avatar_finish_ms` (of which `avatar_scene_ms`) | 0.85 (0.36) | 1.55 (0.92) | 1.85 (1.10) |
| — `world_update_ms` | 0.43 | 0.99 | 1.39 |
| `cpu_record_ms` | 6.43 | 10.04 | 11.24 |
| — `draw_prepare_ms` (of which retain) | 2.73 (1.05) | 3.77 (1.39) | 4.24 (1.75) |
| — `occlusion_ms` | 0.31 | 0.97 | 1.03 |
| — `indirect_objects_ms` | 0.90 | 1.47 | 1.57 |
| — `indirect_setup_ms` | 0.26 | 0.38 | 0.40 |
| — `cpu_record_graphics_uploads_ms` | 0.02 | 0.44 | 0.74 |
| `loop_pump_ms` | 0.18 | 0.96 | 1.30 |
| `gpu_renderer_ms` | 9.46 | 10.00 | 10.68 |

- **The setup spikes are gone:** `indirect_setup_ms` is 0.8 ms at most, against 16.4 and 10.0 in the two walks before. That fits the reading that they were resources destroyed on the main thread, and no walk ran.
- **An arrival costs 0.36 ms more of `draw_prepare_retain_ms`** than a moving frame without one (0.84 before), with 11,000 list positions shifted.
- **The snapshot on arrival frames was still 2.65 ms**, with the refresh on the pool. What was left was making the new list: a fresh array of 18,000 instances (4.5 MB) on each such frame, and every instance moved into it on one thread. **Changed:** the list is put together in a second array that is kept, on the pool, and the two change places. The `scene` test times it on one thread: 0.25 ms for an unchanged list of 18,000 and 0.50 ms with an arrival and a departure.
- **Window messages cost 0.12 ms each** (2,169 messages in the moving frames, 262 ms). The longest message of a pump was a mouse move on 158 frames (0.21 ms) and a held key on 29, and those account for a fifth of the pump: the rest is spread over every message. The window procedure's handler for the build editor's handles worked out whether the pointer was over the scene (`Ui::scene_at`, a walk of the interface's document) before looking at which message it had, so raw input, timers and cursor requests each paid for one. **Changed:** it does so only for the mouse move and button press it acts on. This has been there since the build editor's handles went in (2026-11-12) and applies with the camera still as well, whenever the mouse moves.

16 of 16 selected tests pass with both changes.

### What moving still costs

With the snapshot and the messages out, what remains in this capture is spread over the per-instance work, which is 30 to 60% slower on every moving frame than on a still one at nearly the same instance count (13,400 prepared against 12,750): draw preparation +1.0 ms, `indirect_objects_ms` +0.6, the occlusion buffer +0.7, uploads +0.4, avatar publication +0.6 (`avatar_scene_ms` more than doubles; why a moving camera costs the avatars' scene publication anything has not been looked at), world update +0.6. Content is arriving throughout (8 objects' content changes a frame, 31 on arrival frames), with the decode workers running beside the frame.

### Fourth capture of the walk

`20261113-142823`, with the snapshot and message changes. 14,832 instances and 16 avatars: between the first walk and the third in load, and heavier than the first. 424 moving frames (60 with an arrival or departure), 475 still. Against the first walk (`131913`, 12,935 instances, 12 avatars):

| | `131913` | `142823` |
|---|---:|---:|
| Moving frame, median / mean (ms) | 13.85 / 14.91 | 13.76 / 14.33 |
| Moving frame, 95th percentile (ms) | 23.8 | 20.4 |
| Moving frames over 20 ms | 31 of 256 | 24 of 424 |
| Still frame, median (ms) | 10.09 | 9.41 |
| `cpu_pre_present_ms`, moving mean | 13.29 | 13.04 |
| `instance_gather_ms`, moving mean / on arrival frames | 1.37 / 3.71 | 0.78 / 1.39 |
| `indirect_setup_ms`, moving mean / longest | 0.89 / 10.0 | 0.31 / 2.4 |
| `loop_pump_ms`, moving mean | 1.04 | 0.70 |

Not like for like: the load is higher in the second column, which is why the means move less than the parts. The snapshot on arrival frames is 1.39 ms (2.65 in the third walk), against 0.68 on a moving frame without one.

**Messages are not explained yet.** The pump is still 0.09 ms a message (0.70 ms for 7.8 messages a moving frame). Leaving the longest message of each pump out, it grows by 0.074 ms with each further message, and raw input, when it is the longest, takes 0.03 ms: so most of the time is not in the messages handed to the window. It may be in taking them from the queue, which is when the system calls the window with the hit tests and cursor requests it sends. Captures now split the pump that way (`loop_peek_ms`, `loop_dispatch_ms`, `loop_moves`, `loop_inputs`).

### Occlusion culling that hides nothing

In every capture of this region the occlusion pass tested about 3,000 instances a frame and hid none (0 to 1.1 on average), for 0.30 ms on a still frame and 0.79 to 0.99 ms on a moving one, where the depth buffer is rebuilt each frame and runs into its triangle budget on 58 to 73% of them. At the spot of 2026-11-12 it hid 651 of 6,424, so it is the scene, not the pass.

**Changed:** in the viewer, after thirty frames in a row that hide fewer than eight instances or fewer than one in two hundred of those tested, the pass rests for ninety frames and then tries four more (`Renderer::set_occlusion_adaptive`, `--occlusion-always` for comparison, `occlusion_resting` in captures). Resting only draws what would have been hidden. Fixtures keep it on every frame. On the crowd replay, where it also hides nothing: resting on 768 of 800 frames, `occlusion_ms` 0.16 → 0.01, `cpu_record_ms` 3.29 → 3.04 (one run each). 15 of 15 selected tests pass, the occlusion sets among them. Not yet live.

### Fifth capture: occlusion resting, and where the pump goes

`20261113-144337`: 15,751 instances and 18 avatars, heavier again (moving frames 15.0 ms median, still 10.7), 429 moving frames and 569 still.

**Occlusion** rested on 97% of moving frames and 94% of still ones and hid nothing when it ran; `occlusion_ms` is 0.03 ms moving and 0.02 still, against 0.79 and 0.30 in the walk before.

**The pump** on moving frames is 1.04 ms: 0.72 taking messages from the queue (`loop_peek_ms`) and 0.31 handing them to the window. The time in the queue goes with the mouse moves taken, not with the raw input:

| Mouse moves taken in the pump | Raw inputs | Frames | `loop_peek_ms`, median |
|---:|---:|---:|---:|
| 0 | 0 | 434 | 0.001 |
| 1 | 1 to 11 | 400 | 0.34 to 0.44 |
| 1 | 12 or more | 56 | 0.56 |
| 2 | 12 or more | 9 | 1.19 |
| 4 | 12 or more | 16 | 2.50 |
| 5 | 12 or more | 8 | 4.11 |

A mouse move is not waiting in the queue: the system makes one when a message is asked for and the pointer has moved since the last, and making it costs 0.4 ms and more here, inside the call. What it does in that time was not measured; it hit-tests the pointer against the windows on the desktop and sends this window a hit test and a cursor request, and this window's share of that is what `loop_sent_ms` now records. Holding moves back (the first change) saved the window's handling of each but still asked for every one.

**Tried and taken out:** the pump asked for one mouse move, and after it for every message but mouse moves (and for none while the camera was dragged with raw input). `20261113-145250` (16,649 instances, 19 avatars) shows it made the pump slower, not faster. Moves taken fell from 1.26 to 0.35 a moving frame, but `loop_peek_ms` rose from 0.72 to 1.62 ms, and a pump that took a move cost more with every raw input waiting behind it: 0.5 ms with up to 11, 3.1 ms with 16 to 19, 5.1 with 20 to 23, 44 ms with 40 or more (the pump before took 0.56 ms with 12 or more). While mouse moves are filtered out the system does the pointer's work again on each call and never hands the move over. `loop_sent_ms`, this window's own share of the time in the queue, was 0.52 ms a moving frame and 15.7 ms in the worst pump.

**Changed instead:** the pump asks for every message again and holds the newest move back, as in the capture before. The cursor request the system sends with each move (`WM_SETCURSOR`) no longer chooses a cursor, which hit-tests the interface: it takes the last choice, and the held move, handed on at the end of the same pump, chooses again (`update_camera_cursor`). Built and tested, not yet captured. `ui_indirect` failed twice on the build before it while the viewer was open and passed when run alone.

**Full test run before committing (2026-11-13):** 124 of 129 passed, and two of the failures came from this work. An index page stayed allocated after its last mesh was removed: removal became an event in place of a new epoch, and frame slots kept the page until the clean-up walk every 1,024 frames, which the pool's bound cannot wait for (`index_pages`, and `index_page_metrics` after it). A page now counts its live meshes (`IndexPage::users`) and a slot lets go of one with none when it handles a removal. `performance_capture_renderer` expects a probe filter pass in a 1.5 s replay, which the 10 s refresh hold leaves in the warm-up frames only; the test now runs with `--probe-refresh-hold 0`. Two unit tests fail on code this work did not change: `particles` ("source rotation turns the cone"; `particle_simulation.cpp` and the test are as committed) and `avatar_frame` ("Grouped publication retained stale color after late appearance"; the only changes to its inputs are added functions for shoe height).

### What a moving frame costs over a still one (`20261113-145250`)

Still 11.9 ms, moving 18.4 ms, means. Of the 6.6 ms: the message pump 1.7 (of which about 0.9 is the change taken out above; 0.75 in the capture before), avatars 1.3 (`avatar_finish_ms`, of which scene publication 0.9), draw preparation 0.8, world update 0.6 (texture visibility 0.3), the scene snapshot 0.6, uploads on the main thread 0.5, object records and their upload 0.4, the GPU 0.5. Content changed on 15 objects a frame against 2. Particles took 1.0 ms of every frame, still or moving, in this capture (0.1 to 0.3 in the first ones that had them).

### Not done

1. A capture of the same walk with the cursor request change.
2. Object records hold their list position (`visibility.y`), so an arrival re-uploads every record after it. It could ride in the per-frame views buffer.
3. `avatar_scene_ms` while the camera moves (0.33 → 0.57 ms).
4. Graphics uploads on the main thread (+0.3 ms, 8.8 at most), texture visibility every quarter second (up to 6.6 ms in `world_update_ms`).
5. The transparent pass, which sets the frame when the camera is still in the lighter views: 3.0 to 3.8 ms.

## Batching scene changes and the render thread (2026-11-13)

Two changes asked for after the camera walks: take scene changes less often, and draw on a thread of its own. Both are built and tested; neither has a live capture yet.

### What the last walk says about each

`20261113-145250`, 370 moving frames and the still ones, means in ms. The list of instances changed length on 118 of the moving frames (32%), 17.3 times a second, by 7 instances at the median.

| | Still | Moving, same list | Moving, list changed |
|---|---:|---:|---:|
| Frame | 11.86 | 17.15 | 21.19 |
| `cpu_app_prepare_ms` | 4.28 | 6.25 | 7.50 |
| `cpu_record_ms` | 6.30 | 8.19 | 9.07 |
| `loop_pump_ms` (with the change since taken out) | 0.28 | 1.22 | 3.52 |
| `instance_gather_ms` | 0.38 | 0.78 | 1.47 |
| `world_update_ms` | 0.40 | 0.93 | 1.24 |
| `draw_prepare_ms` | 2.76 | 3.46 | 3.78 |
| `indirect_object_upload_bytes` | 559 KB | 857 KB | 1.84 MB |

- **Most of what moving costs is there without the list changing**: 5.3 of the 9.3 ms between a still frame and a moving one with a change. A frame whose list changed costs about 2 ms more than one whose list did not, pump aside, and about half of that goes with the objects themselves (avatar parts, uploads), not with the list. What a frame pays once for a changed list is near 1 ms: the snapshot 0.7, the object table 0.1, preparation 0.3.
- **So batching is small.** Ten batches a second in place of 17 changed frames saves about 0.1 to 0.2 ms a moving frame on average, and five a second about 0.2 to 0.3. It takes spikes out more than it lowers the mean.
- **The application thread's 4.3 to 6.7 ms is the larger lever**, and 1.7 to 2.5 ms of it has no timer of its own (what is left of `cpu_app_prepare_ms` after the world update, the interface, particles, the snapshot and capture collection). Captures now split it (`app_avatar_ms`, `app_view_ms`, `app_status_ms`, `app_build_ms`, `app_lighting_ms`).

### Batching (done, not captured)

`WorldScene::membership_cadence(interval, near)`: an object joining the scene stays in the pending changes, and one leaving is kept in a list, until the next frame that takes them, at most once in each interval. Never held: avatars and their attachments, HUDs, terrain, what this agent just made, anything within 24 m of the camera (by its centre less half its size), and everything while more than 256 changes wait (a login or a teleport). A frame that takes a batch works through up to 256 pending changes in place of 64. A held departure whose object was replaced meanwhile no longer matches its lifetime and does nothing.

**Settings → Graphics → Quality → Objects appear and leave**: every frame, 20, 10 (default) or 5 times a second. `--scene-batch <ms>` overrides it; runs with `--fixed-tick` do not batch unless it is given. `scene_changes_held` in captures and `scene_batch_ms` in the manifest.

Behaviour that changed: a distant object appears or goes up to a tenth of a second later. Its light, if it has one, is not held and goes at once.

### The render thread, first stage (done, not captured)

`Renderer::draw` runs on a render thread (`FrameWorker render_thread` in the frame loop). The application thread starts it where it used to call it, and until it has waited for it touches nothing the draw reads or the avatar thread writes: not the renderer, the interface, the scene or the avatar coordinator. Beside the draw it does two things that need none of them:

1. **The particles' simulation and quads** (1.0 ms a frame at this spot). The sources are placed and the images asked for before the draw, as before; the simulation step and the quads then run beside the draw and are drawn by the next frame, so particles are one frame behind their sources and the view.
2. **Taking window messages out of the queue**, as they come, until the draw is done (`take_messages`). This is the part of the pump that costs (`loop_peek_ms`: 0.2 ms still, 0.7 to 1.6 moving). The messages are handed to the window when the next frame begins, in the order taken, with the newest mouse move held back as before.

What makes the second safe:

- The window procedure runs beside a draw only for messages the system *sends* (they are delivered inside the call that takes a message). For anything but a hit test, or a cursor request that takes the last choice, it first waits for the draw and the avatar thread (`pump_sync`), so every handler still finds the renderer, the interface and the scene at rest. Losing focus, a resize and a minimize arrive this way; they are rare.
- Raw input is read as it is taken, since the system keeps it only until the next message is asked for; the camera drag gets what was read. Key messages are translated as they are taken, so the character a key makes still comes before the next key. A paint request is answered by validating the window. Messages for other windows on the thread go on at once.
- The wait for the draw lets a message through if it lasts over half a second, in case the render thread is itself waiting on the window's thread.

Not changed: everything the scene, the avatars and the interface do with the renderer still happens between draws, on the application thread. That is the world update, avatar publication, the interface's update, the snapshot and the smaller parts: 3 to 5 ms of the 4.3 to 6.7. So this stage can take about 1.2 ms off a still frame here and 1.7 to 2.6 off a moving one, not the 2 and 8 ms a full separation was put at before the audit. The still frame would then be near the GPU's 9.7 ms.

On by default in the viewer, off in bounded runs (`--frames`) unless `--render-thread` is given, as the avatar thread is; `--no-render-thread` for comparison. The frame that takes a screenshot is drawn on the application thread. `render_thread` in the manifest; `overlap_ms`, `overlap_particles_ms`, `overlap_peek_ms`, `overlap_messages`, `overlap_syncs` in captures.

Behaviour that changed: particles one frame behind; a handler that reads a key's state (Alt, Ctrl, Shift at a click) sees it as of the last message taken, up to a frame later than the click.

### Tests

130 of 132 pass in the full run; the two that fail are `particles` and `avatar_frame`, which failed before this work on code it does not touch (see the full test run under "Camera movement"). New: `world_renderer_threaded` (the world smoke on the render thread, which also minimizes and restores the window), `world_logout_threaded`, `world_hidden_threaded`; a third run in `performance_capture_renderer` with the render thread and batching; a membership case in the world smoke (a far arrival and a far departure wait for the batch, near ones do not). The interface smoke also passes with `--render-thread` (run by hand).

Not tested by any of these: live mouse and keyboard through the deferred messages, and a camera drag on raw input. That needs a session.

### First live captures: what was wrong

`20261113-160909` (still, the original angle: 15,375 instances, 19 avatars) and `20261113-160928` (the forest walk: 17,962 instances, 24 avatars, 283 moving frames and 243 still). Both with the render thread and batching. Not like for like with `145250` (16,400 to 16,500 instances, 19 avatars): the walk had a tenth more instances and a fifth more avatars.

| | `145250` still | `160909` still | `160928` still | `145250` moving | `160928` moving |
|---|---:|---:|---:|---:|---:|
| Frame (ms, mean) | 11.86 | 12.39 | 14.25 | 18.43 | 22.21 |
| `loop_pump_ms` | 0.28 | 0.00 | 0.13 | 1.95 | 0.47 |
| `cpu_app_prepare_ms` | 4.28 | 4.36 | 5.25 | 6.65 | 8.17 |
| `cpu_record_ms` | 6.30 | 6.79 | 7.71 | 8.47 | 11.29 |
| `particles_ms` (application thread, before the draw) | 1.00 | 0.85 | 1.00 | 1.07 | 1.33 |
| `overlap_particles_ms` | | 0.14 | 0.24 | | 0.26 |
| `overlap_peek_ms` | | 0.41 | 0.97 | | 3.90 |
| Mouse moves taken a frame | 0.27 | 0.00 | 1.23 | 0.35 | 5.21 |
| Frame less pump, application, record and present | 0.53 | 0.90 | | 0.88 | 1.77 |
| `gpu_renderer_ms` | 9.69 | 8.37 | 9.40 | 10.18 | 10.34 |

1. **The particle time was not the simulation.** Simulating and building the quads is 0.14 to 0.26 ms. The 0.85 to 1.33 ms that stayed before the draw is placing the sources, and nearly all of that is one thing: for sources on worn attachments, an index from each worn object to the avatar component that draws it, built by looking every avatar component up among the scene's 18,000 objects. Floating text builds the same index again (`place_hover_texts`), inside `app_view_ms`.
2. **Taking messages as they came made more of them.** Each time the pointer has moved and a message is asked for, the system makes a mouse move (about 0.4 ms). Asked once a frame it made 0.3 to 1.3 of them; asked whenever input arrived it made 5.2, and the application thread spent 3.9 ms of a 13.5 ms draw inside those calls. The end of the draw goes unnoticed while one is being made, which is most of the 0.9 ms the moving frame gained outside its timers.
3. **The hand-off costs about 0.4 ms a frame** even with no messages (0.90 against 0.53 ms outside the timers, still). The crowd replay shows no difference in `cpu_record_ms` between `--render-thread` and `--no-render-thread` (2.47 and 2.66 ms on, 2.47 and 2.72 off, two runs each with a game on the GPU), so the renderer itself is not slower on the other thread there. Live, the heavier scene accounts for most of the higher `cpu_record_ms`; `ui_record_ms` doubled (0.30 to 0.61 ms), which may be the interface's data moving between processors (updated on one thread, walked on the other), not measured further.
4. **So this stage, as first built, lost about half a millisecond still and more moving.**

Where the application thread's time is (`160909` still / `160928` moving), now that it is split:

| | Still | Moving |
|---|---:|---:|
| `app_view_ms` (view, audio, nameplates, look targets, floating text) | 1.27 | 1.89 |
| `particles_ms` | 0.85 | 1.33 |
| `ui_update_ms` | 0.74 | 1.20 |
| `world_update_ms` | 0.40 | 1.36 |
| `app_build_ms` | 0.34 | 0.43 |
| `instance_gather_ms` | 0.29 | 1.11 |
| `capture_collect_ms` | 0.25 | 0.42 |
| `app_lighting_ms`, `app_avatar_ms`, `app_status_ms` | 0.17 | 0.38 |

### Changed after those captures (built and tested, not captured)

1. **The worn index is kept** (`WorldScene::worn_index`): rebuilt only after a change is applied to the scene or avatar components come or go, and shared by particle sources and floating text. Expected from the table above: most of `particles_ms` and a share of `app_view_ms`, 1 to 2 ms a frame.
2. **Interface elements are looked up once.** `document_->GetElementById("…")` walks the whole document; the per-frame setters (nameplates, floating text, look targets, the stand button, the build window's status) and the interface's own update did several a frame. The 860 lookups by a literal id in the interface sources now go through `Ui::kept_element`, which keeps the element and gives it again while it is alive, in the document and still under that id; otherwise it looks it up as before. How much of `app_view_ms`, `app_build_ms` and `ui_update_ms` this is has not been measured.
3. **One pass over the messages a frame**, 2.5 ms before the draw is expected to end (by the length of the last draws, on a high-resolution timer). If the draw ends first nothing was taken and the next frame pumps as it would on one thread.
4. **Settings → Performance → Render thread** turns the thread on and off while running (saved; `render_thread` in the manifest is the state when the capture began), so one spot can be captured both ways.
5. `app_nameplates_ms` and `app_hover_ms` split `app_view_ms` further.

### Second live captures: the changes measured

Four captures in one session: `20261113-163005` (still, 16,768 instances, 22 avatars), `163022` (a walk: 463 still frames and 328 moving, 18,700 instances, 26 avatars), then at one spot `163108` with the render thread on and `163128` with it off (18,800 instances, 25 avatars, 623 and 576 frames, 20 s apart). Means in ms.

| | `160909` still (before) | `163108` thread on | `163128` thread off | `160928` moving (before) | `163022` moving |
|---|---:|---:|---:|---:|---:|
| Instances / avatars | 15,375 / 19 | 18,858 / 25 | 18,757 / 25 | 17,962 / 24 | 18,726 / 26 |
| Frame | 12.39 | 10.75 | 10.91 | 22.21 | 17.16 |
| `cpu_app_prepare_ms` | 4.36 | 2.37 | 2.70 | 8.17 | 5.08 |
| `app_view_ms` | 1.27 | 0.18 | 0.18 | 1.89 | 1.04 |
| `particles_ms` | 0.85 | 0.03 | 0.31 | 1.33 | 0.04 |
| `ui_update_ms` | 0.74 | 0.47 | 0.47 | 1.20 | 0.57 |
| `app_build_ms` | 0.34 | 0.38 | 0.40 | 0.43 | 0.44 |
| `cpu_record_ms` | 6.79 | 7.27 | 7.17 | 11.29 | 10.05 |
| `ui_record_ms` | 0.61 | 0.23 | 0.23 | 0.74 | 0.24 |
| `overlap_peek_ms` / mouse moves a frame | 0.41 / 0.0 | 0.17 / 0.16 | | 3.90 / 5.2 | 0.85 / 1.2 |
| Frame less pump, application, record and present | 0.90 | 0.20 | 0.17 | 1.77 | 0.49 |
| `gpu_renderer_ms` | 8.37 | 8.77 | 8.73 | 10.34 | 11.05 |

- **The worn index and the element lookups were worth about 2 ms of a still frame and 3 of a moving one**, on the application thread, with a heavier scene: `app_view_ms` 1.27 → 0.18, `particles_ms` 0.85 → 0.03 (0.31 with the simulation back on that thread), `ui_update_ms` 0.74 → 0.47. `ui_record_ms` also fell by more than half, 0.61 → 0.23 with the thread on or off, so the doubling in the first captures was the lookups and not the thread.
- **The render thread, on against off at one spot: 10.75 against 10.91 ms** (medians 10.34 and 10.47). `cpu_pre_present_ms` is 0.25 ms lower, which is the particles' simulation; the hand-off no longer shows outside the timers (0.20 against 0.17 ms). One pair of captures, the camera still: a small gain, and no walk was captured with it off.
- **The message pass**: 1.2 mouse moves a moving frame in place of 5.2, 0.85 ms beside the draw in place of 3.9, and `loop_peek_ms` 0.12 ms on the frames the draw ended first.
- **Still there**: while moving, floating text is 0.95 ms (`app_hover_ms`), because every change applied to the scene discarded the worn index; and `app_build_ms` is 0.38 ms a frame with the build window closed.

### Changed after the second captures (built and tested, not captured)

1. The worn index is discarded only when an avatar component comes, goes or changes (`avatar_scene_id` in `WorldScene::apply`), not for every change to the scene.
2. The build window's status looked its nine fields up by id every frame (the ids come from a table, so the first replacement passed them by) and set their `disabled` attribute whether or not it changed. They are kept, and set only on a change. The other 120 lookups by an id that is not a literal at the call go through `Ui::kept_element` as well; an id made at the call is kept by its text.

### Third live captures, and the rest of the separation (2026-11-13)

`20261113-164815` (still: 14,756 instances, 20 avatars) and `164835` (a walk: 17,300 instances, 24 avatars; 519 still frames and 357 moving), with the last two changes.

| | `164815` still | `164835` still | `164835` moving |
|---|---:|---:|---:|
| Frame | 8.99 | 10.29 | 16.73 |
| `gpu_renderer_ms` | 8.47 | 9.80 | 10.79 |
| `cpu_app_prepare_ms` | 1.68 | 1.84 | 4.15 |
| `cpu_record_ms` | 6.34 | 7.25 | 10.57 |
| `app_build_ms` | 0.01 | 0.01 | 0.01 |
| `app_hover_ms` | 0.02 | 0.08 | 0.38 |

- **A still frame is now limited by the GPU** (8.99 ms a frame, 8.47 on the GPU). `app_build_ms` went from 0.38 to 0.01 ms and floating text while moving from 0.95 to 0.38.
- **A moving frame is limited by the CPU by about 5 ms**: 4.15 ms of application work (world update 1.07, the scene copy 1.06, interface 0.54, avatar content 0.43, floating text 0.38, capture collection 0.36) and 10.57 of recording (`draw_prepare_ms` 4.84, `indirect_prepare_ms` 2.39, 1.01 before preparation of which uploads 0.51, passes 0.91, skin resources 0.72).

**Changed (built and tested, not captured):**

1. **The world update and avatar content run beside the draw.** While frame N is drawn, the application thread waits for the avatar thread (which also writes the scene), then runs frame N+1's `WorldScene::update` and the non-pose part of `publish_avatars`. The next frame then only hands back what the renderer would not take (`WorldScene::retire`). `--no-scene-ahead` for comparison; `scene_ahead` in the manifest, `overlap_scene_ms` in captures.
   What makes it safe in the renderer (`Renderer::resources_`): the application thread beside a draw only *adds* meshes and textures and asks whether they are ready. Both slot tables are reserved in full, so a slot the draw reads never moves and a new one is in no frame being drawn; the upload lists, byte counts and budgets are under one lock, taken by adding, removing, polling uploads, collecting what is retired, the budget sample and the three diagnostic scans; `ready` is a flag one thread sets and the other reads; bounds for streaming are read only once it is set. **Removal beside a draw is refused** (`try_remove_mesh` and `try_remove_texture` return false, as they do when too much is retired) and happens between draws; texture eviction under pressure that was refused is tried again there. Water terrain set by the scene is queued and taken up when the next frame begins. The scene shares only immutable things with the renderer's copy (bound surfaces, terrain layers and skin poses are replaced, never changed in place).
2. **The renderer's copy of the scene is taken on a worker** while the application thread tells the interface about the frame and updates it (`instance_gather_ms` is the copy, `instance_gather_wait_ms` what the application thread then waited). Build mode's block moved ahead of it, so the edit shown on a selection is applied before the copy starts and the interface is told about the selection before it updates, not a frame later.
3. **Inside the draw**: the matching of this frame's instances to retained objects runs on the render thread while the pool computes transforms, bounds and frustum tests (neither reads what the other writes); and object records are formed and compared with the table's on the pool, the ones that differ written afterwards in order. Crowd replay, two runs each: `draw_prepare_ms` 1.26 → 0.99, `indirect_objects_ms` 0.25 → 0.08, `cpu_record_ms` 2.47 to 2.66 → 1.96 to 2.24 (a game was using the GPU; the frame there is GPU-bound and did not change).
4. **The interface's update was not moved beside the draw.** It already runs beside the scene copy, so moving it would uncover the copy and gain 0.15 to 0.3 ms; and an update can raise hover events whose handler asks the renderer for a depth test, which must not happen beside a draw.

Crowd replay with `--render-thread --overlap-avatars`: `overlap_scene_ms` 1.68 (most of it the wait for the avatar thread), `world_update_ms` 0.00, `cpu_app_prepare_ms` 0.21 to 0.27 with or without it (the replay's scene is settled, so this shows that it runs and ends with every asset ready, not what it saves).

Behaviour that changed: the world update uses the camera as it stood a frame earlier; a mesh or texture the scene lets go of is handed back at the start of the next frame, not in the update that dropped it.

### Fourth live captures: the third stage measured

`20261113-172808` (still: 13,352 instances, 13 avatars) and `172822` (a walk: 15,750 instances, 17 avatars; 416 still frames and 551 moving). Lighter than `164835` (17,300 instances, 24 avatars), so the columns are not like for like: a tenth fewer instances and a quarter fewer avatars.

| | `164835` still | `172822` still | `164835` moving | `172822` moving |
|---|---:|---:|---:|---:|
| Frame, mean (median) | 10.29 | 9.18 (8.82) | 16.73 (16.31) | 11.71 (10.83) |
| `gpu_renderer_ms` | 9.80 | 8.83 | 10.79 | 9.52 |
| `cpu_app_prepare_ms` | 1.84 | 1.69 | 4.15 | 2.66 |
| `world_update_ms` (before the draw) | 0.41 | 0.02 | 1.07 | 0.13 |
| `instance_gather_ms` / wait for it | 0.39 / | 0.40 / 0.01 | 1.06 / | 0.50 / 0.01 |
| `overlap_scene_ms` (beside the draw) | | 1.86 | | 3.09 |
| `cpu_record_ms` | 7.25 | 5.82 | 10.57 | 7.15 |
| `draw_prepare_ms` | 3.40 | 2.17 | 4.84 | 2.57 |
| `draw_prepare_instances_ms` | 0.72 | 0.06 | 0.96 | 0.03 |
| `indirect_objects_ms` | 0.94 | 0.28 | 1.46 | 0.40 |

- **A moving frame is 11.7 ms against 16.7**, and its CPU time before present (10.5 ms) is within a millisecond of the GPU's (9.5). Still frames are GPU-bound (8.2 ms in `172808` with 8.2 on the GPU).
- **The scene copy costs the application thread nothing now** (0.01 ms waited), and the world update before the draw is 0.13 ms moving (handing back removals). Beside the draw the application thread spends 3.1 ms moving, most of it the wait for the avatar thread.
- **Inside the draw** the pooled instance pass is hidden behind the matching (0.96 → 0.03 ms) and object records are 0.40 ms moving (1.46).
- **Moving frames still spike**: 95th percentile 17.9 ms, 39 of 551 over 16.7 ms, one of 68 ms.
- Reported from the session: the frame rate no longer sinks while assets load after login. No capture was taken of that.

What is left of a moving frame's CPU time, largest first: draw preparation 2.6 ms (matching 1.16, objects 1.09), passes 1.27, indirect tables 1.22, before preparation 0.97 (uploads 0.60), the interface 2.0 in all (told about the frame 0.64 of which floating text 0.55, its update 0.79, its recording 0.59), skin resources 0.54.

### The spikes while moving, and the interface's layout (2026-11-13)

From `20261113-172822`: 39 of 551 moving frames were over 16.7 ms, 178 ms over it in all. In those frames against the rest (means):

| | Other moving frames | Frames over 16.7 ms |
|---|---:|---:|
| Frame | 10.99 | 21.26 |
| `overlap_scene_ms` (the frame before's) | 2.91 | 5.35 |
| `avatar_join_ms` | 0.92 | 2.37 |
| `overlap_peek_ms` | 0.60 | 1.75 |
| `world_update_ms` (before the draw) | 0.08 | 0.88 |
| `cpu_record_ms` | 7.09 | 7.92 |
| `cpu_record_graphics_uploads_ms` | 0.58 | 0.87 |

What they were, from the worst ones:

1. **The avatar thread, once for 60 ms** (frame of 68.5 ms: `avatar_join_ms` 60.0, `avatar_worker_ms` 78.7), and 4 to 5 ms on the frames around it. The frame waits for it, beside the draw or after. What the job was is not recorded. **Not changed.**
2. **Handing back removals, 16 ms in one frame** (`world_update_ms` 16.1 with the update itself done beside the draw). Removing a texture walked every material binding to drop those that named it, once per texture, and a frame hands back up to sixty-four. **Changed:** removed handles are collected and the bindings dropped in one walk when the next frame begins (`Renderer::drop_dead_bindings`). A removed handle is never issued again, so nothing finds a binding left until then.
3. **Texture visibility results**, 4 to 7 ms in the world update on the frame they arrive. Beside the draw now; it lengthens a frame only when it and the wait for the avatar thread outlast the draw. **Not changed.**
4. **A batch of arrivals.** A frame that takes a held batch worked through up to 256 pending changes, each of which may add a mesh and bind textures. **Changed:** with a cadence the pending changes are worked through 2 ms at a time, and the updates that follow go on with the batch without waiting for the next interval.
5. **The interface's update, 2.6 to 5.8 ms** on frames where its layout changed. **Changed:** see below.
6. **Taking messages, 4 to 13 ms** on a few frames (the system making mouse moves with raw input waiting), and **uploads recorded by the draw, 6 ms** once. **Not changed.**

**The interface's layout now runs beside the draw.** `Ui::update` is split: session, controls, inventory and what the frame tells the interface stay before the draw; RmlUi's own update (styles, layout, animation: `ui_context_ms`, 0.5 to 0.6 ms and the spikes above) is `Ui::update_layout`, which the application thread runs right after starting the draw of the frame it is for. It takes `Ui::frame_mutex` before the draw starts and lets go when the layout is done; the draw takes it for the part that records the interface, so the interface is never updated and drawn at once, nor drawn before it is updated. The only call from the interface into the renderer, the depth test for a nameplate, is made on a mouse press, which is handled between draws. A frame drawn on the application thread (a screenshot) runs the layout just before it. `overlap_layout_ms` in captures; `overlap_avatar_wait_ms` is the part of `overlap_scene_ms` spent waiting for the avatar thread.

Built and tested; not captured. The interface smoke passes with `--render-thread --overlap-avatars` (run by hand).

### Fifth live captures: the spikes again (2026-11-13)

`20261113-180021` (still: 14,757 instances, 12 avatars) and `180037` (a walk: 16,955 instances, 14 avatars; 542 still frames and 468 moving), with the layout beside the draw and the first spike changes.

| | `172822` moving | `180037` moving |
|---|---:|---:|
| Instances / avatars | 15,732 / 18 | 16,955 / 14 |
| Frame, mean (median) | 11.71 (10.83) | 12.28 (11.38) |
| `gpu_renderer_ms` | 9.52 | 10.59 |
| `cpu_app_prepare_ms` | 2.66 | 2.14 |
| `cpu_record_ms` | 7.15 | 7.68 |
| Frames over 16.7 ms | 39 of 551 | 39 of 468 |
| 95th / 99th percentile, longest (ms) | 17.9 / 23.7 / 68.5 | 19.4 / 29.0 / 35.5 |

- **The mean follows the GPU** (10.6 ms with 8% more instances); a still frame is 8.27 ms with 8.23 on the GPU. The application thread's share before the draw fell to 2.14 ms moving and 0.88 still, with the layout (0.57 ms, `overlap_layout_ms`) beside the draw.
- **The spikes did not improve**, and what they are is clearer now that the earlier causes are smaller. Of the 218 ms the 39 slow frames ran over 16.7 ms:
  1. **A click or a camera pick holds the frame for the GPU.** The draw that submits one waits for its readback (`poll_world_pointer(true)`), which with frames queued is 20 to 30 ms. Ten draws outlasted their recorded work by 9 to 25 ms; two of them with nothing else in the frame (29.5 and 34.3 ms frames with 6 ms of recording). Each Alt-click to move the camera is one.
  2. **Taking messages**: 70 ms over 8 frames, 22.7 ms at worst. The passes that cost 10 ms and more took 22 to 36 messages of which 14 to 33 were raw input, and **3 to 11 mouse moves**: taking raw input one message at a time, each call has the system make a mouse move if the pointer has moved since the last. A stall (1) fills the queue with raw input, so the next pass is a slow one.
  3. Recording, 51 ms over 11 frames (uploads 2 to 4 ms in the worst), and handing removals back, 27 ms over 5 frames (9.0 and 6.4 ms in two consecutive ones with 64 to 147 scene changes held).

**Changed (built and tested, not captured):**

1. **Picks do not hold the frame.** With the render thread a click or camera pick is submitted and its answer read at the start of a later frame (`Renderer::set_pointer_wait(false)`); `camera_focus_pending` tells the frame loop to wait for it, and the camera drag keeps its motion until it comes, as it was already written to. A pick called off or asked again drops the older answer (a serial). Bounded runs still wait, since they ask and read after the same frame.
2. **Raw input is read in one call** (`GetRawInputBuffer`) at the start of the message pass, then the other messages. It is handed on ahead of the other messages taken with it, so motion within a frame of a button going down or up may fall on the wrong side of it.
3. **Handing removals back is worked through a millisecond at a time** (`WorldScene::retire`), at least four meshes and four textures a frame.
4. `scene_ahead` in each row says whether its world update ran beside the draw before it, so `world_update_ms` can be read as one or the other.

Not changed: the avatar thread's long jobs (none in this capture), uploads recorded by the draw.

### Sixth live capture: picks and raw input (2026-11-13)

`20261113-181803`: a walk, 17,465 instances and 16 avatars, 801 moving frames and 412 still.

| | `180037` moving | `181803` moving |
|---|---:|---:|
| Instances / avatars | 16,955 / 14 | 17,465 / 16 |
| Frame, mean (median) | 12.28 (11.38) | 11.03 (10.79) |
| `gpu_renderer_ms` | 10.59 | 10.46 |
| Frames over 16.7 ms | 39 of 468 (8.3%) | 18 of 801 (2.2%) |
| Time over 16.7 ms in them | 218 ms | 66 ms |
| 95th / 99th percentile, longest (ms) | 19.4 / 29.0 / 35.5 | 15.3 / 18.2 / 41.4 |
| `overlap_peek_ms` / mouse moves a frame | 0.72 / 1.07 | 0.50 / 0.96 |

- **Picks that do not wait and raw input read in one call took the spikes from 8.3% of moving frames to 2.2%**, and the 95th percentile from 19.4 to 15.3 ms. No draw outlasted its recorded work as the pick stalls did.
- **What is left is the avatar thread.** The two longest frames (30.3 and 41.4 ms) waited 24.5 and 37.9 ms for it (`overlap_avatar_wait_ms`, `avatar_join_ms`), with `avatar_worker_ms` 37.7 and 40.2 and the pose, palette and bounds timers as on any frame: one avatar's job, rebuilding it. Eight frames waited over 4 ms. One pass over the messages took 10.5 ms with eight mouse moves in it.

**Changed (built and tested, not captured):**

1. **Rigged meshes are prepared for skinning off the frame.** An avatar's job prepared a mesh the first time it used one (`PreparedMesh::prepare`: resolving the skin and building its geometry), and the frame waits for that job. With `AvatarFrameCoordinator::set_async_mesh_preparation` (on with the avatar thread, off in bounded runs) a mesh is prepared on another thread when it arrives and handed to its avatars when that is done. That this is what the 24 and 38 ms were is an inference from the timers above, not a measurement; `avatar_preparation_ms` is now in captures to say. Crowd replay with it on: 64 avatars and all 4,896 components ready, none failed.
2. The message pass stops after 2 ms; what is left in the queue waits for the next.
3. Handing removals back is allowed up to 4 ms when more than 256 are waiting.

Reported from a session, not captured: at a crowded club the frame rate was very low, with freezes. Nothing above was measured there.

### Seventh live capture: the same place with more avatars (2026-11-13)

`20261113-183548`, at the forest again (not the club): 19,700 instances and 26 avatars, 297 still frames and 602 moving. Reported as slower than before. Against `181803` (17,400 instances, 16 avatars), means in ms:

| | `181803` still | `183548` still | `181803` moving | `183548` moving |
|---|---:|---:|---:|---:|
| Instances / avatars | 17,402 / 16 | 19,681 / 26 | 17,465 / 16 | 19,775 / 26 |
| Frame | 8.92 | 9.92 | 11.03 | 13.02 |
| `gpu_renderer_ms` | 8.89 | 9.39 | 10.46 | 9.97 |
| `cpu_app_prepare_ms` | 0.98 | 1.30 | 1.77 | 2.65 |
| `cpu_record_ms` | 5.15 | 6.36 | 6.95 | 8.77 |
| `app_hover_ms` | 0.05 | 0.04 | 0.28 | 0.72 |
| `ui_update_ms` / `ui_record_ms` | 0.41 / 0.25 | 0.68 / 0.51 | 0.49 / 0.28 | 0.80 / 0.59 |
| Particle vertices | 8,453 | 12,520 | 7,769 | 11,200 |

- **Not like for like**: 13% more instances, ten more avatars, half again as many particles. The still frame is GPU-bound in both (9.92 ms a frame with 9.39 on the GPU), so the still difference is what the GPU was given to draw.
- **Moving is CPU-bound again by about 2 ms** (12.25 ms before present against 9.97 on the GPU): recording 8.77 ms, the application thread 2.65. Recording per instance is 9% higher than in `181803`, which the avatars (rigged, more faces each) may account for; not separated.
- **The avatar thread no longer holds a frame**: the longest wait for it was 8.6 ms (38 ms in `181803`), with `avatar_preparation_ms` 27.8 ms at most summed over the workers. 74 of 899 frames were over 16.7 ms, 172 ms over it in all; the longest was 35.7 ms (the capture's first frame), then 29.0.
- The crowd replay, which is the same content each run, does not show a loss from the changes since `181803`: `cpu_record_ms` 1.97 to 2.36 across builds and `cpu_app_prepare_ms` 0.21 to 0.23. Its GPU time is 6.1 or 7.2 ms depending on which two projectors hold shadows when the capture starts (543 casters or about 4,000: `gpu_projector_shadow_depth_ms` 0.24 or 1.26), on runs before these changes as after.

**Changed (built and tested, not captured):** the worn index is kept as avatar components are applied and removed (`WorldScene::worn_components_`) and no longer rebuilt. With a crowd some avatar's content changed on most moving frames, each time discarding an index built from every component: `app_hover_ms` 0.72 ms a moving frame here, 1.1 to 1.9 in the slow ones.

### The crowded club: five captures and a crash (2026-11-13)

`20261113-185248` (started before teleporting in), `185354` and `185557` (while avatars loaded), `185718` and `185735` (the camera moved inside the club; intense frame drops), then a crash while camming inside. 77 to 88 avatars, **all drawn in full** (`max_full_avatars` 0, Unlimited; the default is 12), 20,600 instances. Means in ms:

| | `185248` | `185354` | `185557` | `185718` | `185735` |
|---|---:|---:|---:|---:|---:|
| Frame, mean | 13.0 | 30.4 | 25.2 | 61.3 | 51.7 |
| Frame, 99th percentile / longest | 25 / 61 | 82 / 117 | 43 / 65 | 187 / 227 | 104 / 110 |
| `gpu_renderer_ms` | 6.1 | 10.9 | 11.8 | 16.9 | 16.3 |
| `cpu_record_ms` | 9.9 | 24.4 | 21.0 | 49.5 | 44.2 |
| `draw_prepare_objects_ms` | 2.5 | 4.1 | 4.3 | 16.3 | 18.2 |
| `shadow_submission_prepare_ms` | 0.6 | 8.2 | 7.0 | 13.5 | 8.1 |
| `indirect_prepare_ms` | 1.7 | 3.3 | 2.8 | 4.8 | 4.5 |
| `record_segment_passes_ms` | 1.8 | 3.5 | 2.4 | 4.3 | 2.7 |
| `record_segment_skin_resources_ms` | 0.9 | 1.4 | 1.2 | 3.4 | 2.4 |
| `skin_gpu_palettes` | 7,928 | 13,277 | 13,952 | 6,699 | 9,629 |
| `skin_cpu_upload_bytes` | 0 | 0 | 0 | 27.0 MB | 16.1 MB |
| `projector_shadow_casters` | 10,069 | 18,670 | 21,585 | 28,690 | 12,342 |
| `avatar_finish_ms` / `avatar_preparation_ms` | 5.4 / 5.9 | 10.5 / 7.0 | 7.9 / 2.7 | 16.6 / 22.1 | 12.0 / 10.0 |
| `ui_update_ms` / `ui_record_ms` | 1.3 / 1.2 | 2.4 / 2.1 | 1.6 / 1.4 | 3.8 / 2.3 | 2.7 / 1.4 |
| `process_private_bytes` at the start | 13.8 GB | 20.1 GB | 21.8 GB | 23.7 GB | 25.0 GB |
| `ram_commit_available_bytes` at the start | 19.2 GB | 13.0 GB | 11.6 GB | 9.3 GB | 8.0 GB |
| `video_local_usage_bytes` at the start | 3.6 GB | 7.6 GB | 10.0 GB | 11.5 GB | 12.5 GB |

The frame is limited by the render thread's recording: 21 to 50 ms against 11 to 17 on the GPU. Three things in it are specific to a crowd.

1. **Skin palettes fell back to the processor.** Every rigged part has a palette, expanded on the GPU from the avatar's joints and the mesh's bind matrices, which are kept in one table. The table was limited to a million matrices; about 14,000 rigged parts filled it, `GpuSkinPalette::add` refused the rest, and the renderer formed their palettes itself: 27 MB of matrices a frame, `draw_prepare_objects_ms` 4.3 → 16 to 18 ms and `record_segment_skin_resources_ms` 1.2 → 3.4. A frame's palettes had the same limit, at which parts stop being drawn; 87 avatars used 760,000. **Changed:** both limits are four million (the buffers are sized to what is in use).
2. **Projector shadow lists**, 7 to 13.5 ms (`shadow_submission_prepare_ms`), 31 ms in the worst frames: 12,000 to 29,000 casters reach a tile, each a kept object, its mesh and its ranges to fetch, on one thread. **Changed:** the pass runs on the preparation pool; each range of instances writes its own lists and counts, joined in order.
3. **The longest frames (27 over 100 ms in `185718`) are everything slowed together**: `avatar_worker_ms` 154 against 46, recording 89 against 45, even the particles' simulation 14 against 3. `avatar_preparation_ms` was 77 ms summed over the workers (avatars rebuilt as their attachments arrive), and texture decoding was running. The decoder asked OpenJPEG for one thread of its own, which is a worker at normal priority that does the decoding while the pipeline's thread, set below normal so that frames come first, waits for it. **Changed:** no codec threads; the decode runs on the pipeline's thread.

**The crash** (`prism.exe.34172.dmp`, access violation writing address 0 at `prism.exe+0x6900ee`): `opj_cond_wait` in OpenJPEG's `thread.c` takes sixteen bytes for a list node and writes to them unchecked, and `opj_malloc` is the viewer's own (`texture_codec_memory.cpp`), which refuses anything beyond the codec pool's share of the RAM budget. That budget had fallen from 13.1 to 6.3 GB as the system's free commit fell from 19 to 8 GB, most of it taken by video memory (3.6 → 12.5 GB), which is charged against commit and which no budget counted. **Changed:** blocks of 4 KB or less are counted and never refused, and with no codec threads the wait is not reached; and the texture and mesh budgets grow only into half of what commit is free above 6 GB and come down by the shortfall below it (`Renderer::update_texture_budget`), so the scene evicts textures and holds back meshes before the pools sized from free memory are squeezed.

Not explained: about 6 GB of the process's growth at the club is in neither the managed pools nor video memory (25.0 GB private = 4.7 managed + 12.5 video + 7.8 other, against 1.4 other at the forest).

Built and tested (130 of 132, the same two); none of it has run in the club. What these captures say is left after the three changes, in a frame like `185718`: recording near 20 to 25 ms (draw preparation, the indirect tables at 4.8 of which 2.7 is uploading every skinned object's record each frame because palette offsets are handed out anew, passes 4.3), the avatar thread at 12 to 20 ms a frame, the GPU at 17 (sun shadows 3.3 with 46 million triangles, projector shadows 3.5 with 52 million, opaque 5.0).

### The club with the changes: the render thread was in the heap (2026-11-14)

`20261114-011305` and `20261114-011326`, the same club with the build above, 83 avatars, **8 drawn in full** this time (`max_full_avatars` 8) and the rest as impostors, still loading (4,600 to 7,700 resources pending). No crash. The camera was still outside for the first; the second starts inside (67 frames) and then the window went to the background with the camera back outside (209 frames). Medians in ms:

| | `011305` outside | `011326` inside | `011326` in the background |
|---|---:|---:|---:|
| Frame | 21.9 | 45.1 | 40.3 |
| `cpu_record_ms` | 16.6 | 38.7 | 28.5 |
| `gpu_renderer_ms` | 6.4 | 13.6 | 7.3 |
| `skin_cpu_upload_bytes` | 64 | 64 | 64 |
| `shadow_submission_prepare_ms` | 3.3 | 18.4 | 5.6 |
| `projector_shadow_casters` | 3,264 | 28,100 | 4,659 |
| `indirect_prepare_ms` (`indirect_upload_ms`) | 3.4 (1.5) | 4.7 (2.5) | 7.1 (3.5) |
| `record_segment_passes_ms` | 3.8 | 4.9 | 4.9 |
| `avatar_worker_ms` / `overlap_avatar_wait_ms` | 6.9 / 1.5 | 29.8 / 11.8 | 15.4 / 5.1 |

What held: palettes stay on the GPU (`skin_cpu_upload_bytes` 64 against 27 MB), `draw_prepare_objects_ms` 16 → 1.2 to 2.0, and nothing crashed. What did not: recording is still 2.5 to 4 times the GPU's time with an eighth of the avatars drawn in full, and **`shadow_submission_prepare_ms` did not come down with the pooled pass**: 18.4 ms for 28,100 casters, 0.65 µs each, against 0.47 µs before it. Across the five club captures it follows `indirect_object_upload_ms` (r 0.64 to 0.75), not the caster count: 10,069 casters cost 0.6 ms in `185248`. The offline crowd replay does not reproduce any of it (2.2 ms of recording, 64 avatars).

**So the live viewer's threads were sampled** while it stood in the club (window in the background): each of the five busiest threads suspended, its stack walked and resumed, 3,000 times over 27 s, and the addresses named from the linker's map. `tools/sample_threads.py <pid>` now does this in one step.

| Thread | Processor | Waiting | In the heap | of which waiting for the heap's lock |
|---|---:|---:|---:|---:|
| Render (`Renderer::draw`) | 70% | 10.5% | **36.6%** | **16.2%** |
| Outfit depth (`avatar::outfit_depth`) | 91% | 0% | 21.8% | 6.2% |
| Application | 25% | 76.3% | 11.4% | 5.8% |
| Avatar frame | 24% | 87.8% | 3.0% | 2.4% |
| World worker | 22% | 73.6% | 7.5% | 3.9% |

The frame is the render thread's: the application thread waits for it three quarters of the time and the avatar thread is idle seven eighths. And over a third of the render thread is `HeapAlloc` and `HeapFree`, under these callers (share of all its samples):

| | |
|---|---:|
| Growing the frame's list of shadow draw arguments (`shadow_page_arguments.push_back`) | 15.5% |
| NVRHI's list of resources a command list refers to, grown from nothing each frame (`setGraphicsState`, `setGraphicsBindings`, `writeBuffer`) and freed when the frame completes | 11.2% |
| Freeing the draw's local lists as it returns | 4.4% |
| The light selection's list (`lighting::select`) | 2.3% |

Under them the time is in two places in `ntdll`: `RtlEnterCriticalSection` → `ZwWaitForAlertByThreadId`, which is the heap's one lock held by another thread, and a single loop inside the free path. That is how the default NT heap keeps blocks between 16 KB and 508 KB: on one sorted free list, walked under that lock; anything larger is a `VirtualAlloc` or `VirtualFree` made while holding it. With 25 GB committed, every pipeline thread allocating (decoders, the outfit thread at 21.8%, mesh and texture publication), and a frame's lists passing through every size from kilobytes to over a megabyte as they grow, a `push_back` in the draw waits for a decoder's free. It is why "everything slows together" while a crowd loads, why the cost follows upload counts and not casters, and probably where the unexplained 6 to 8 GB of the process is (free blocks the heap holds).

**Changed (built; 130 of 132 tests, the same two failing as before, `particles` and `avatar_frame`; not run in a crowd):**

1. **The process uses the segment heap** (`src/prism.manifest`, merged into the embedded manifest; Windows 10 2004 and later). It keeps free blocks in trees, not a list, and has separate locks for small, medium and large blocks. `tools/sample_threads.py` prints which heap a process has; the replay reports `segment heap`.
2. **The draw keeps its lists** (`PreparationState`): the shadow ranges, operations and argument lists, and the visible lights, are cleared each frame and not freed. The light selection reserves its list once.
3. **The indirect tables are written in fewer pieces.** `RetainedTable::upload` takes up to sixteen unchanged records between two changed ones in the same write: skinned objects change every frame and lie scattered among static ones, which made 2,800 to 3,700 writes a frame (`indirect_upload_ranges`), each a copy command, a state lookup and a reference pushed onto NVRHI's list. `retained_tables` tests the joining.
4. **The outfit thread runs below normal priority**, as decoding does. It filled a core (91%) for as long as avatars arrived.
5. **The build writes `prism.map`** beside `prism.exe` (`/MAP`), so a sample or a crash offset can be named without relinking.

Offline (crowd replay, 64 avatars, nothing loading): recording 2.39 → 2.16 ms, and sampled there the render thread is in the heap for under 1% of its time and the outfit thread for 1.0% (21.8% at the club on the NT heap, under a different load). That replay never had the contention, so it says that nothing got slower, not that the club is fixed.

**Measured at the club** (`20261114-015108`, `015129`, `015242`, `015303`; 75 to 82 avatars, 20,000 instances; medians in ms). The first two are outside with the scene settled, 8 avatars in full and then all of them; the last two are inside with all in full, still loading (6,000 to 7,000 resources pending), the last with the window in the background.

| | `185718` inside, all in full, before | `015242` inside, all in full | `015303` the same, background | `015129` outside, all in full | `015108` outside, 8 in full |
|---|---:|---:|---:|---:|---:|
| Frame | 51.4 | 19.7 | 21.1 | 14.1 | 8.5 |
| Frame, 99th percentile / longest | 187 / 227 | 51 / 94 | 35 / 71 | 21 / 49 | 29 / 75 |
| Frames over 100 ms | 27 of 246 | 0 of 706 | 0 of 690 | 0 of 648 | 0 of 1,120 |
| `cpu_record_ms` | 43.1 | 15.0 | 16.6 | 11.7 | 6.4 |
| `gpu_renderer_ms` | 16.5 | 15.5 | 16.6 | 10.6 | 5.5 |
| `shadow_submission_prepare_ms` | 10.1 | 0.61 | 0.56 | 0.46 | 0.17 |
| `projector_shadow_casters` | 22,100 | 20,400 | 13,100 | 17,200 | 3,700 |
| `draw_prepare_objects_ms` | 16.0 | 5.0 | 4.9 | 4.0 | 0.8 |
| `indirect_upload_ms` (`indirect_upload_ranges`) | 1.9 (2,500) | 0.23 (40) | 0.27 (54) | 0.18 (20) | 0.15 (217) |
| `overlap_avatar_wait_ms` | 12.5 | 10.9 | 10.1 | 6.7 | 1.8 |

Shadow lists for 20,000 casters cost 0.6 ms where they cost 10 to 18; recording inside is a third of what it was. The comparison is not controlled for load (`185718` had decoders running and more arriving), which is the point: the cost was the heap under load. `015108` against `011305` (8 in full, outside: 21.9 → 8.5 ms a frame, recording 16.6 → 6.4) differs the same way: `011305` was still loading, `015108` was not.

Sampled again in this session (`python tools/sample_threads.py`, 25 s, window in the background), on the segment heap:

| Thread | In the heap, before | now | Waiting for the heap's lock, before | now |
|---|---:|---:|---:|---:|
| Render | 36.6% | 2.6% | 16.2% | 0% |
| Outfit depth | 21.8% | 1.2% | 6.2% | 0% |
| Application | 11.4% | 1.8% | 5.8% | 0% |
| World worker | 7.5% | 2.8% | 3.9% | 0% |
| Avatar frame | 3.0% | 0.3% | 2.4% | 0% |

The unexplained memory is smaller but not settled: private bytes less the managed pools and video memory were 7.8 GB in `185735`, and are 3.2 GB in `015108` and 5.9 GB in `015303`.

**What limits a frame inside the club now, with every avatar in full** (`015242`, 19.7 ms): three things of about the same size. Recording, 15.0 ms (`draw_prepare_ms` 7.2 of which objects 5.0, `indirect_prepare_ms` 2.1, passes 1.8, skin resources 1.1). The GPU, 15.5 ms (opaque 5.0, sun shadows 2.8 with 37 million triangles, transparent 1.8, projector shadows 1.5 with 20 million). And the application thread beside the draw, 16.9 ms, of which 10.9 is waiting for the avatar thread (`avatar_worker_ms` 25 summed over the workers, `avatar_finish_ms` 8.7). The sample adds two things no capture field shows: index pages created and destroyed on the render thread (`prepare_index_pages` 5.1% of it, and 6.3% under `Renderer::complete` → `collect_index_pages` releasing page buffers, with the application thread waiting 3.2% in `trim_mesh_cache` behind it), and the outfit thread still filling a core (95%, 68% of it in `mesh::inside`), now below normal priority.

Not changed: NVRHI's per-command-list reference lists (a fetched dependency; 11% of the render thread on the NT heap, no longer visible on the segment heap), the interface's draws (`Ui::render` 11.4% of the render thread, most of it `setGraphicsState` per geometry), `Renderer::prepare_impostors` (5.0%), and the object records of skinned objects, which are still written every frame because palette offsets are handed out anew.

### A freeze when a text field took the focus beside the draw (2026-11-14)

Opening a conversation from "message" froze the viewer as the window finished opening: no crash dump and no error event, the window simply stopped. With the render thread, the interface's layout (`Ui::update_layout`) runs beside the draw while the application thread holds `Ui::frame_mutex`, which the draw takes to record the interface. The layout gives a new conversation's draft the focus once the window has opened (`Ui::finish_direct_layout`); RmlUi then places the IME's window (`ImmSetCompositionWindow`, `ImmSetCandidateWindow`), and for a shown, active window both call the window procedure with `WM_IME_NOTIFY` before they return. The procedure, finding a draw in progress, waited for the frame (`pump_sync`), and the frame was waiting for the mutex. The landmark window's name field takes the focus the same way.

**Changed:** while the application thread is in that layout (`pump_layout`), the window procedure does not wait for the frame. Whatever arrives then was caused by a call the layout made, the interface belongs to this thread while it holds the mutex, and the handler runs at once as it did on one thread.

**Tested:** `dm_focus_threaded` runs the real loop with the render thread, opens a conversation with its draft to be focused, and goes on until the draft has the focus. Without the change it hangs (stopped after 40 s); with it, it passes, three runs of three and under CTest. The window has to be shown and active for the IME to call back (a hidden one gets no `WM_IME_NOTIFY`, and the test passed hidden without the change), so this test shows a window for about a second.

### The club after the avatar fixes: at the commit limit (2026-11-14)

`20261114-065016`, reported as slower after another session's avatar fixes (shapes that failed to evaluate now draw; flexible prims are new). 94 avatars, 12 in full and 49 as impostors, VSync on (the display does not quantise the interval), textures loading throughout. Medians in ms against `015108` (75 avatars, 8 in full, settled, another camera position), which is the nearest earlier capture and **not a like-for-like one**:

| | `015108` | `065016` |
|---|---:|---:|
| Frame | 8.5 | 19.5 |
| `cpu_record_ms` | 6.4 | 14.7 |
| `gpu_renderer_ms` | 5.5 | 8.6 |
| `record_segment_before_prepare_ms` (`impostor_prepare_ms`) | 0.80 (0.63) | 2.91 (2.46) |
| `draw_prepare_ms` | 1.7 | 4.2 |
| `record_segment_passes_ms` | 2.0 | 3.2 |
| `projector_shadow_casters` / `projector_shadow_fallbacks` | 3,674 / 0 | 21,087 / 1,149 |
| `index_page_pending_meshes` / `visibility_unpaged_instances` | 0 / 0 | 1,711 / 869 |
| `index_page_budget_bytes` / `index_page_allocation_bytes` | 1,290 / 704 MB | 702 / 808 MB |
| `shadow_missing_masks` | 0 | 2,246 |
| `impostor_bounds_rebuilt` / `impostor_bounds_reused` | 14 / 55 | 53 / 41 |
| `decoding` / `decode_queued` | 0 / 0 | 8 / 200 to 450 |
| `texture_live_bytes` / `video_local_usage_bytes` | 5.7 / 9.7 GB | 9.2 / 15.4 GB |
| `process_private_bytes` / `ram_commit_available_bytes` | 19.2 / 12.5 GB | 26.4 / 6.5 GB |

More is drawn and more is loading, and that accounts for part of it. Three things are not that, and the avatar fixes are the cause of only the last.

1. **The index pages were starved by the commit-aware budgets of 2026-11-13.** With commit near its 6 GB reserve the mesh budget is what is held plus a little, and the index pages' budget was a quarter of that: 702 MB, under the 808 MB the pages already took (index data is 30% of mesh memory here, not 25%). No new page could be made: 1,711 meshes waited for one, 869 instances had none, and each projector tile drew them one at a time (1,149 draws a frame, `cpu_record_projector_shadow_depth_ms` 0.04 → 0.85; the two lambdas of direct draws are 13% of the render thread in the sample). **Changed:** meshes are not squeezed for commit. Their budget grows down to a 2 GB floor of free commit and never falls under what is held, and the index pages' budget is the adapter's quarter again, bounded only by that growth. Textures alone take the reserve's squeeze.
2. **Textures in view were evicted and decoded again without end.** `trim_textures` gives up the least important texture when over budget, in view or not, and one in view is asked for again at once at the same size. With the budget under what the view wanted (2,846 textures wanted at 2048, 566 held at it), eight decoders ran throughout, 57 decodes a second with BC7 compression, and about a fifth of the textures in view were replaced in twelve seconds; masked shadow casters waiting for theirs are the 2,246 `shadow_missing_masks`. Nothing asked for less: the size wanted follows screen coverage and knows nothing of the budget. **Changed:** `WorldScene` keeps a cap on the size newly asked for (`SceneStreaming::Input::detail_cap`, 2048 to 256). It halves, at most every three seconds, while a texture in view is given up or cannot be given room, so what was given up, least important first, comes back smaller and fits; it doubles again when the budget has been half empty for 30 s, a wait that doubles each time the cap comes down (to ten minutes). Images already held are kept, the player's own and sculpt maps are exempt, and replays and tests (not adaptive) are untouched. The manifest's `texture_detail.detail_cap` reports it.
3. **Flexible prims had most impostors' bounds rebuilt every frame.** A flexible prim's simulation gives its instance a new skin up to sixty times a second, and `prepare_impostors` takes a new skin as a change of geometry: 53 of 94 groups rebuilt a frame against 14, `impostor_prepare_ms` 0.63 → 2.46 (9.6% of the render thread in the sample). **Changed:** `WorldScene::step_flexible` takes the renderer's list of impostor avatars and leaves their flexible prims with the bend they have until the avatar's pose is published again.

The machine: 64 GB of RAM and a 6 GB page file, so a commit limit of 69.7 GB, of which other programs hold about 41 GB with the viewer closed (318 processes; a browser 6.4 GB, and so on; no viewer process left behind). That leaves the viewer some 28 GB of commit, 22 GB before the reserve, and a crowd at this detail asks for more. A larger page file raises the limit without using the disk (video memory's commit is a charge, not a use). **Corrected 2026-11-15:** the page file here is managed by Windows and grows by itself when the limit is reached, so the limit read then was not a real one; the budgets now count the room it has to grow. See "Where things stand".

Sampled in that session (`python tools/sample_threads.py`, 25 s): the render thread busy 86% of the time with `prepare_impostors` 9.6%, the retained-object matching 8.8%, the two direct-draw lambdas 13.3%, the interface 5.7%, `GpuSkinPalette::add` 4.3%; the heap 2.2% (the segment heap holds). Four decoders at 53 to 62% each, half JPEG2000 and half BC7.

Built; 134 of 134 tests pass (the two unit tests that had been failing were fixed in the other session), and the crowd replay runs as before. Not run live: the three changes act only at the commit limit or with flexible prims worn by impostors, and nothing offline reaches either. What to read in the next capture there: `index_page_pending_meshes` and `projector_shadow_fallbacks` (0), `impostor_bounds_rebuilt` (near 14), `decoding` and `ready_textures` (settling, not churning), `texture_detail.detail_cap` in the manifest, `ram_commit_available_bytes`.

**Measured** (`20261114-073646` while loading, `073743` settled; the same place, 89 to 91 avatars, 12 in full, VSync on; medians in ms):

| | `065016` before | `073646` loading | `073743` settled |
|---|---:|---:|---:|
| Frame | 19.5 | 17.2 | 10.6 |
| Frame, 99th percentile | 44.0 | 32.9 | 16.5 |
| `cpu_record_ms` | 14.7 | 13.0 | 8.2 |
| `gpu_renderer_ms` | 8.6 | 6.8 | 6.5 |
| `index_page_pending_meshes` / `visibility_unpaged_instances` | 1,731 / 903 | 0 / 0 | 0 / 0 |
| `projector_shadow_fallbacks` | 1,147 | 0 | 0 |
| `index_page_budget_bytes` / `index_page_allocation_bytes` | 714 / 811 MB | 2,059 / 1,127 MB | 2,059 / 1,109 MB |
| `decoding` / textures in view not resident | 8 / 57 | 8 / 1,364 | 0 / 14 |
| `impostor_bounds_rebuilt` / `impostor_prepare_ms` | 51 / 2.42 | 44 / 1.96 | 42 / 0.87 |
| `avatar_jobs` | 42 | 39 | 33 |
| `process_private_bytes` / `ram_commit_available_bytes` | 26.6 / 6.7 GB | 26.1 / 6.5 GB | 26.0 / 6.7 GB |

1. **The index pages: held.** No mesh waits for a page and nothing is drawn one at a time, with commit where it was.
2. **The textures: settled, but the cap was not what did it.** `texture_detail.detail_cap` is 2048 in both captures: no texture in view was given up, so the cap never came down. Settled, the decoders are idle and 14 textures in view are not resident. Whether `065016` was a thrash that the index pages' change ended (their pages had been taking commit the textures then lost) or a load that had not finished is not shown by these; the cap is untested live.
3. **The impostors' bounds: not the flexible prims.** `impostor_bounds_rebuilt` is still 42 to 44. It follows `avatar_jobs` (33 to 39), the avatars posed in the frame, and those are 12 in full, 2 being recaptured and **19 that are out of view**: the avatar thread reuses a pose only for an avatar the renderer lists as cached, and one out of view is neither full nor cached. Each gives every part a new skin, which the draw takes in as a change (`prepare_impostors` 15.0% of the render thread in this session's sample, the retained-object matching 14.4%, `GpuSkinPalette::add` 8.1%; the application thread waits 78% of the time). Leaving impostors' flexible prims as they are is kept: it is right, and small (`step_flexible` is 1.1% of the application thread).

**Changed after these captures (built, tested, not run live):** an avatar out of view and more than 6 m from the camera is scheduled as a cached one (`Renderer::prepare_impostors` puts it on both lists): its pose is kept and made again five times a second, off the frame. One near the camera is left alone, since its shadow can reach into view; a farther one's shadow now moves five times a second. It applies only with a limit on full avatars. `renderer_impostor` tests the lists.

### What the rest of a full separation needs

1. ~~The renderer's mesh and texture calls safe beside a draw~~ Done, see above.
2. **The interface drawn from a list.** `Ui::render` walks the document and records into the frame's command list. Its layout update now runs beside the draw under a lock (above); a list built on the application thread and replayed by the render thread would also take `ui_record_ms` (0.5 to 0.6) off the draw.
3. What `app_*` shows the unaccounted 1.7 to 2.5 ms to be.

### Not done

1. **A crowd drawn in full**, now that the heap is out of it (see "What limits a frame inside the club now"): the avatar thread (10.9 ms of waiting for it with 80 avatars), the objects phase of the draw's preparation (5.0 ms), and the GPU's shadow passes (57 million triangles between the sun and the projectors). Index pages created and destroyed on the render thread while meshes arrive and are trimmed. What the outfit thread is doing for minutes at a time. And what the 3 to 6 GB of memory in neither the managed pools nor video memory is.
2. **Avatars drawn in full**: 87 of them cost the avatar thread 12 to 20 ms a frame and the GPU 17. The limit on full avatars (default 12) was off in these captures. `avatar_preparation_ms`, `overlap_avatar_wait_ms`, `world_update_ms` with `scene_ahead`, and the upload and texture pending bytes are what to read first.
2. A walk with `--no-scene-ahead` or the render thread off at the same spot and load, for a like-for-like comparison.
2. What the avatar thread's 60 ms job was.
3. Floating text, 0.55 ms a moving frame in `app_hover_ms`.
4. Uploads recorded by the draw (0.6 ms a moving frame, 6 ms at worst) and the message pass on its bad frames.
2. Recording is now the larger part of a moving frame; what is left serial in it is the objects phase (1.2 to 1.8 ms), record building, and uploads.
3. The three items under "What the rest of a full separation needs". The application thread is now 2.4 ms of a still frame and 5.1 of a moving one, against 7.3 and 10.1 for the renderer's recording, so the larger part of a frame is in the renderer: `draw_prepare_ms` 3.4 to 4.7 and `indirect_prepare_ms` 1.6 to 2.3.
4. Live mouse and keyboard through the taken messages is tested only where it broke (`dm_focus_threaded`, a focus given during layout). Other calls made from the interface's layout or the scene update beside a draw that send the window a message have not been looked for one by one; `pump_layout` covers the layout, and outside it a sent message waits for the frame as before.

## The lit pixel shader (2026-11-13)

In the working tree, uncommitted. Measured on a synthetic scene only.

### Scenario

`--shading-benchmark` (captures.md, "Sun shadows"): 9,000 cubes as textured legacy and PBR surfaces filling the view at 3440×1369, 128 lights of which 32 projectors, eight projector shadows, six probes and the automatic one, soft and contact shadows, ambient occlusion, TAA, a region's sky with haze and fog. It is GPU-bound (the frame equals `gpu_renderer_ms`). Without real surfaces the cubes took the shader's short fixture path and the opaque pass cost a third as much, so the first numbers taken that way are not used. Not in it: avatars and skin shading, and the overlap of a built-up region. Captures in `build/performance/bench-20261113/sh_*`, one run each unless two are given.

### What the shader spends

Each row is one thing left out (`--shading-off`), before the changes below. `gpu_opaque_ms` with everything on: 2.27 and 2.30.

| Left out | `gpu_opaque_ms` | Saved |
|---|---:|---:|
| Local lights | 1.61 | 0.67 (29%) |
| Sun shadows (`--no-shadows`) | 1.92 | 0.36 (16%) |
| — soft filtering only | 2.05 | 0.23 (10%) |
| Reflection probes | 2.01 | 0.27 (12%) |
| Region sky, haze and fog | 2.12 | 0.16 (7%) |
| — fog only | 2.23 | 0.05 |
| Ambient occlusion | 2.21 | 0.07 |
| Contact shadows | 2.24 | 0.04 |
| Projectors as point lights | 2.25 | 0.03 |
| Projector shadows | 2.28 | none |
| TAA | 2.29 | none |

About 0.7 ms is left with all of these out: geometry, textures and the unlit part of the shader.

**Local lights, split.** With every light made to fail its range test (a temporary edit), the lights cost 0.12 ms; with them shaded, 0.54 (both on the build with the draw order below). So a fifth is the grid lookup and the rejected lights, and four fifths is shading the lights that reach the pixel, about three per pixel here. A finer light grid would only touch the fifth. Not changed.

### Change 1: opaque objects nearest first

The main view had no depth prepass and drew opaque faces in list order. The depth test rejects hidden pixels before they are shaded (thirty overlapping walls cost 3.28 ms listed nearest first and 7.44 ms farthest first), so order is worth having. The GPU-built opaque list is now ordered by the distance from the eye to the centre of each object's bounds, in steps of an eighth of an octave (`nearKey` in `visibility.hlsl`). Objects in one step keep list order, so an object's faces stay together and still merge, turning the camera reorders nothing, and faces in one plane do not swap with small movements.

The first key tried was the distance to the near side of the bounds. It made the walls case worse (13.35 ms): every object large enough to reach the eye sorted first, in list order, ahead of everything standing in front of it. The centre is the key that is in.

| `gpu_opaque_ms` | List order | Nearest first |
|---|---:|---:|
| Cubes, listed row by row from the camera | 2.30 | 1.87, 1.89 |
| Cubes, listed farthest first | 2.27 | 1.89 |
| With thirty walls, listed nearest first | 3.28 | 2.70 |
| With thirty walls, listed farthest first | 7.44 | 2.79 |

`gpu_visibility_ms` is unchanged (0.10). Opaque lists built on the CPU (`--cpu-visibility`, the direct renderer) keep list order.

### Change 2: the sky's reflection only where it shows

`shade` worked out the sky's reflection (`filtered_sky`, the analytic sky of `atmosphere.hlsli`) for every lit pixel and then called `probe_lighting`, which replaced it wherever the automatic probe or a manual volume covered the pixel: nearly everywhere while probes are on. `probe_lighting` now returns the share of the caller's own reflection that still shows, and the three call sites in `scene.hlsl` work the sky out only where that share is above zero. The result is the same; water keeps the old form through a wrapper.

`gpu_opaque_ms` 1.87 and 1.89 → 1.80 and 1.78. `gpu_renderer_ms` fell by more (3.53 and 3.56 → 3.27 and 3.25) with no other timed pass changing by more than 0.015 ms; where the rest went is not known.

### Together

| | Before | After |
|---|---:|---:|
| `gpu_opaque_ms` | 2.30 | 1.78 |
| `gpu_renderer_ms` | 3.97 | 3.25 |
| Frame (ms) / fps | 3.97 / 252 | 3.25 / 308 |

28 of 28 selected tests pass, including the visibility oracle (which now checks the nearest-first order against bounds at different distances) and the tests that compare GPU-built and CPU-built images exactly.

### Live capture

`20261113-125211` against `20261113-121850`: the same spot, cameras 0.6 m apart and turned 6 degrees, same settings, 7 avatars in both, 949 and 1,136 frames. Not controlled: the view held fewer things (opaque faces 4,315 against 5,474, main-view triangles 2.46 M against 2.73 M, instances in view 3,680 against 4,688), so part of the opaque gain is the view. Medians.

| | `121850` | `125211` |
|---|---:|---:|
| Frame (ms) / fps | 10.23 / 98 | 8.36 / 120 |
| `gpu_renderer_ms` | 10.16 | 7.84 |
| `gpu_opaque_ms` | 5.23 | 2.97 |
| `gpu_transparent_ms` | 2.54 | 2.49 |
| `cpu_pre_present_ms` | 8.14 | 6.19 |
| Frames that waited for a frame slot | 974 of 1,136 | 0 of 949 |
| `indirect_object_upload_ms`, probe-face frames | 0.145 | 0.025 |
| `indirect_upload_ranges`, probe-face frames | 280 | 27 |

- The opaque pass fell by 43% with a fifth fewer opaque faces in view. How much of that is the draw order and how much the view cannot be told from these two; the other passes, which do not depend on the order, are level (`transparent` 2.54 and 2.49, `shadow_depth` 0.75 and 0.75).
- The record change of "Reflection probes: what was changed" is confirmed: a probe face uploads 108 KB of object records in 27 ranges, the same as a frame without one (82 KB in 17).
- The frame is no longer waiting for the GPU. It is 8.36 ms with 6.19 before Present, 0.17 in Present and 1.9 between Present returning and the next frame starting; the GPU takes 7.84. The two sides are about level, so both have to come down for the frame to.
- `cpu_pre_present_ms` fell by 1.95 ms. With the frame GPU-bound in `121850` the CPU waited 1.25 ms for a frame slot inside it, and the view is lighter; none of the rest is claimed.

### Behaviour that changed

Where two opaque faces lie in exactly one plane, the one drawn first shows. That was the one listed first; it is now the one whose object's centre is nearer, by at least a step. Content with coplanar faces can show the other face from some positions.

### Not done

1. An exact before and after at one view (`--cpu-visibility` keeps list order, but changes more than the order). The live capture above is the same spot, not the same view.
2. A depth prepass. Not indicated yet: nothing measures the overlap that is left after the sort.
3. The probe view's opaque faces (still list order; the faces are 128 pixels square).
4. Local lights, 29% of the pass. What reaches a pixel has to be shaded; fewer lights per pixel would need a smaller reach per light or a cap, both of which change the picture.
5. Soft sun shadows (10%): the blocker search runs on every lit pixel, shadowed or not.
6. The transparent pass (2.5 ms live, 0.25 here): blended fragments take the same lit path.

## Reflection probes: what was changed (2026-11-13)

In the working tree, uncommitted. Measured on a synthetic scene only.

### What the live capture showed

`20261113-112640` (6 ready probes, region day cycle): a probe face on 556 of 556 frames; the probe shadow map redrawn on 401 of them (20,141 draws, 6.5 M triangles), which cost 1.27 ms of `shadow_submission_prepare_ms` against 0.59 and 1.40 ms of `gpu_shadow_depth_ms` against 0.86; 2.6 MB of object records uploaded per frame in 1,105 ranges (0.52 ms); the light grid rebuilt on 555 frames, so a local light also changed on every frame.

Why static probes never rested follows from the code. Any change to the `Lighting` constants advanced the probe revision, and those hold the sun, the sky and every selected local light. A region's day cycle is sampled from the clock, so the sun differs on every frame; a moving or turning lamp does the same. A probe may refresh once a second, a capture takes twelve frames, and six probes take 72 frames: about a second at this frame rate. The shadow map was never reused because its key held the cascade's matrix, which moves with the sun.

### Changes

1. **One shadow map per capture, no key** (`share_probe_shadow` in `renderer.cpp`). The map is drawn for a capture's first face and the other eleven share it, static probes included; dynamic probes already did (2026-11-11). The per-face key over every caster is removed. A sun that moves more than a quarter of a degree redraws the map.
2. **View bits out of the retained object records** (`IndirectState::view_masks`, `GpuVisibility::Slot::views`, `objectViews` in `visibility.hlsl`). Which views draw an object is one word per object record in its own buffer, written whole when any differ from what the frame slot holds. A probe face, a camera turn or a moving sun no longer dirties object records. The select pass also reads the object record only for objects in the view.
3. **A hold between static refreshes** (`FrameLighting::probe_refresh_hold`, 10 s in the viewer, `--probe-refresh-hold N`; zero for fixtures). Every cause of a refresh (static scene, lighting, projector images, meshes and textures arriving, shadow settings) now goes through one test in `Renderer::draw`: a change is taken at once if none was taken within the hold, and otherwise when the hold has passed. The hold counts from when a change was taken, not from when its captures finished, so sixteen probes at a low frame rate can still capture most of the time.

### Behaviour that changed

- A static probe's reflection can show a moved caster's old shadow for up to eleven frames, until its next capture. Before, the map was redrawn on the next face. The capture was already inconsistent in that case (earlier faces had the old shadow) and a refresh follows either way.
- Under a day cycle, or beside a light that changes on every frame, a static probe's lighting is up to the hold (10 s) old. A four-hour day moves the sun a quarter of a degree in that time.
- While content is arriving, static probes refresh every 10 s, not continuously; the last refresh can come up to 10 s after the last arrival.

### Measured: `--probe-benchmark 6`

A new scenario of the shadow benchmark (`tests/renderer_shadow_smoke.cpp`): 9,001 retained objects, six static probes and the automatic one, twelve local lights, a sun that drifts and one light that moves on every frame, 3440×1369, GPU visibility. It runs at about 600 frames a second, so the one-second rule limits probe faces to 84 a second (16% of frames) where the live scene had them on every frame. One run each, medians; captures in `build/performance/bench-20261113/p_*`.

| | Before | Shared map | + views buffer | + hold 0 (final build) |
|---|---:|---:|---:|---:|
| Probe faces that shared the map | 0 of 504 | 462 of 504 | 462 of 504 | 462 of 504 |
| `cpu_record_ms`, probe-face frames | 2.06 | 1.55 | 1.51 | 1.52 |
| `cpu_record_ms`, other frames | 1.38 | 1.39 | 1.42 | 1.43 |
| `gpu_renderer_ms`, probe-face frames | 1.73 | 1.45 | 1.44 | 1.43 |
| `shadow_submission_prepare_ms`, probe-face frames | 0.37 | 0.00 | 0.00 | 0.00 |
| `indirect_object_upload_bytes`, probe-face frames | 1,128,768 | 1,293,888 | 0 | 0 |

With the 10 s hold, a 22 s run had a static probe face on 168 of 12,224 frames (two rounds of 84) against 16% of frames without it.

The other frames read 0.05 ms slower in the final build. `indirect_objects_ms` accounts for 0.023 of it (0.349 to 0.372: the loop now stores each object's views); the rest is spread over timers this change does not touch and is probably drift between runs made minutes apart. Not settled.

### Tests

`renderer` and `renderer_indirect` run `tests/renderer_probe_smoke.cpp`, which now expects a capture's faces to share the map when a caster moves and to redraw it when the sun jumps, and has a new case for the hold (a change after a quiet spell is taken at once; continuous changes give exactly one refresh per hold). The visibility oracle in `tests/renderer_visibility_smoke.cpp` passes the views beside the records. On the final build 22 of 22 selected tests pass: the renderer, visibility, shadow, crowd, avatar, transparency, occlusion, HUD, diagnostics and world sets in both renderers where they have both, with `frame_metrics` and `projector_shadow_math`. The full CTest run was not made.

### Live capture

`20261113-121850`: the spot of `20261113-112640` (camera within 2 m, turned about 30 degrees), same settings, 1,136 frames in 11.6 s. **Not like for like:** 11,156 instances against 18,727 and 7 avatars against 14, after a restart. The frame was 10.23 ms against 14.55 and `cpu_pre_present_ms` 8.14 against 12.17; most of that is the lighter scene and none of it is claimed. What can be read:

| | `112640` (before) | `121850` (after) |
|---|---:|---:|
| Frames with a probe face | 556 of 556 | 681 of 1,136 |
| — a static probe's | not recorded | 68 |
| — a dynamic probe's | not recorded | 613 |
| Probe faces that shared the shadow map | 155 of 556 | 624 of 681 |
| Probe shadow map triangles per frame | 6.5 M | 0 |
| `gpu_shadow_depth_ms` | 1.39 | 0.75 |
| `shadow_submission_prepare_ms` (probe key and projector lists) | 1.25 | 0.23 |
| `indirect_object_upload_ms`, probe-face frames | 0.52 | 0.145 |
| `indirect_upload_ranges` / bytes, probe-face frames | 1,105 / 2.6 MB | 280 / 0.5 MB |
| `indirect_object_upload_ms`, other frames | none | 0.03 |

- **The hold works:** a change was waiting on 1,037 frames, the revision advanced twice, and static probes drew 68 faces.
- **There is a dynamic probe at this spot.** Its faces come twelve frames on, nine or ten off: ten captures a second. That, not only the static probes, is why every frame had a face in the first capture. A face frame now costs 0.25 ms of `cpu_record_ms` (4.75 against 4.49) and 0.23 ms of GPU (10.22 against 9.99).
- **Probe faces still uploaded 0.5 MB of object records.** Each face has objects that only it sees. Such an object was prepared on that face and not on the next, and its record was rewritten from the unprepared source each time. **Changed after this capture:** an object that no view draws keeps its record as it stands (`renderer.cpp`, the object loop of indirect preparation). 24 of 24 selected tests pass; not yet captured.
- `visibility_view_upload_bytes` was 44,624 on probe-face frames and zero on the others.
- **The frame is GPU-bound here now.** The interval equals `gpu_renderer_ms` (10.23 and 10.16), and the CPU waited for a frame slot on 974 of 1,136 frames (median 1.25 ms; never in the first capture). `opaque` 5.23, `transparent` 2.54, `shadow_depth` 0.75, `projector_shadow_depth` 0.28.

### Not done

1. A capture with the record change above, and a look at reflections under a day cycle with the hold.
2. Whether 10 s is the right hold, and whether it should count from the end of a round of captures.
3. The validation build.
4. Whether a dynamic probe needs ten captures a second (open since 2026-11-11). It is on 54% of frames here.
5. What a probe face still costs: the views of everything around the probe are prepared and drawn.

## Own-avatar movement: jerky changes of direction (2026-11-14)

Reported as: changing direction is jerky and shaky, as if nothing interpolated. The capture `20261114-221015` (556 frames, 16.1 ms median, a region of 24,000 instances still loading, walking and turning) carries the agent's root (`self_x/y/z`, `self_sample_time`, `self_root_target`) and shows it directly.

### What the capture showed

- **The root stepped.** Walking is 3.2 m/s. In 33 frames the drawn root moved faster than 6 m/s, in 18 faster than 12 m/s; single frames moved it 0.2 to 1.0 m. Every one is a frame in which a new simulator sample was taken up while the velocity was changing.
- **Samples were taken up about nine times a second**, 0.110 s apart (median), and 0.082 s after they arrived (median). The simulator sends them much more often while an avatar turns.
- **At the start of the capture samples were 0.93 to 1.03 s old.** `world_input_queued` was 880 to 920 and fell to 30 only when the avatar stopped. For that second the avatar was drawn a second ahead of its last known position and snapped back 0.4 to 0.9 m on each sample.
- **`world_input_queued` shows the world worker's pass**: it climbs by about 100 over seven frames and drops by up to 128 (one batch), again and again. A pass took about 110 ms while the camera moved.

### Causes

1. **Every camera movement re-examined every mesh.** `WorldScene` hands the worker the camera position each frame (`set_view`), and the worker marked every streamed mesh dirty on any change, to re-pick levels of detail. Each one then went through the whole mirror path (pose, selection, touch, commerce and edit keys, motion, a dozen comparisons). With 20,000 meshes that is the 110 ms. The avatar frame is published once per pass, so every avatar's motion, the agent's included, arrived at 9 Hz and up to a pass late, and input queued behind it.
2. **The correction blend was timed from the wrong moment.** A new sample carried the offset to the old path and faded it over 0.12 s *from the sample's arrival time*. A sample first drawn 0.08 s after it arrived had already lost 60% of the fade, and one 0.12 s late all of it: the root jumped. The body yaw was re-anchored the same way and jumped with it (35 degrees in one frame at `71026`).
3. **AgentUpdate waited for a 50 ms beat.** A changed direction reached the simulator up to 50 ms after the key (25 ms on average). The previous viewer sends at once when the control flags change, and at up to 125 a second while the body rotation changes by more than about 2.8 degrees.

### What the previous viewer does (read from `E:\BoxxyViewer`, behaviour only)

It applies a terse update on the main thread in the frame it arrives, sets the object's position to the packet's with no back-dating, and extrapolates it each frame with velocity and acceleration. There is no prediction from local input and no error blend. What is drawn is that position through a low pass with a 60 ms half life (`LLDrawable::updateXform`, `OBJECT_DAMPING_TIME_CONSTANT`), the root and the agent position both take the damped value, and the camera is anchored to it. That filter is the whole of its smoothness: a wrong prediction is never shown as a step, only as the filter closing a gap. Its camera-relative mode steers exactly as `CharacterController` does (the heading snaps to the camera direction plus the keys, and only forward is sent).

### Changes (built; 86 of 86 unit tests; not captured)

1. **A view change marks only meshes whose level of detail it changes** (`mesh_detail` in `world_worker.cpp`, shared with the mirror path). A mesh that is not shown or is still loading takes the full path as before. A pass while walking should now cost what its inputs cost.
2. **The drawn root is the prediction through the same 60 ms low pass**, solved in time so that evaluation still depends only on the sample and the target time (`evaluate_root`): prediction - velocity/rate + offset x exp(-rate x (t - `blend_time`)). `RootMotion::blend_time` is new. A steadily moving avatar is drawn 0.087 s x speed behind its prediction, as in the previous viewer; everything that follows it (camera, attachments, name) uses the same value.
3. **A new sample continues from what was drawn.** The application reports how far roots have been evaluated (`WorldWorker::set_avatars_shown`, the frame's `root_target`), and `root_sample` starts the new path where the previous one was at that time, position and body yaw both. A replay never reports it, so replays depend on their recorded times alone. A gap over 4 m still starts over on the sample.
4. **AgentUpdate goes out at once** when the controls change or the body rotation moves past the previous viewer's threshold, no sooner than 8 ms after the last; otherwise the 50 ms beat is unchanged.
5. **Capture fields** `world_iteration_ms` and `world_dirty` (see `captures.md`).

### Not done

- Not measured. The next capture, walking and turning in a busy region, should show `world_iteration_ms` in single digits while moving, `self_sample_time` changing at the simulator's rate, and no frame in which the root moves faster than a little over walking speed.
- The worker still publishes avatars once per pass and a pass is not bounded: a burst of arriving objects (the 900 queued inputs above) still delays motion. If a capture shows it, avatar motion needs to leave the pass (its own queue, or a time limit on scene work per pass).
- The agent's hips turn from the simulator's heading, so a turn from standing starts a round trip after the key. The previous viewer turns its own hips from the local heading at once.

## Own-avatar movement on moving things (2026-11-30)

Reported as: seated on a floating kayak, the avatar is left behind as the kayak moves and is then pulled back onto its seat; walking on a slowly rising lift (one prim), the avatar is sticky, stutters and jitters. Not a performance change; recorded here because it changes the motion model above and adds capture fields. Built. The seated path was run offline against the built libraries (a scratch program, not kept: a rider on a root moving at 2 m/s stays on it between updates, eases from its drawn place when the root stops or a script moves it, turns with a spinning root, and is predicted from its own samples again on standing). Not checked in the viewer, no capture.

Checked in the viewer the same day (not captured): sitting in vehicles is right. The lift is not: standing on it is fine, walking on it is close to impossible. That is the simulator not moving the avatar, not how it is drawn, which led to cause 4. Cause 4 was wrong; a capture then showed what happens ("Walking on the lift, from a capture" below).

### Causes found by reading

1. **A seated avatar stood at its seat's last sent pose.** `root_sample` marked a parented avatar as not predicted (a comment from before linksets were dead-reckoned), while `WorldScene::predict_motion` moved the seat's prims every frame. Between updates the vehicle travelled on and the avatar, with the camera that follows it, stayed; each update put both back.
2. **A dead-reckoned root that stopped jumped back.** The update that ends a root's predicted travel made it eligible for the scripted-move ease, which started from the previous sent pose, not from where the prediction had drawn it: back by speed x time since that update, then forward over the ease. A vehicle that keeps stalling and starting (a boat bobbing) did this each time.
3. **Planted feet were held from the start of the ease-in, and stretched for.** The previous viewer takes the ground under a foot afresh every frame until the constraint's ease-in ends, and lets go of a ground target its leg cannot reach (`LLKeyframeMotion::applyConstraint`). Here the anchor was fixed at the first frame of the ease-in and the leg was straightened toward it for the rest of the animation cycle, so on a rising floor each planted foot stayed at the height the floor had when it was planted.
4. **Not the lift's cause: a landing the simulator cut short is never finished.** The simulator holds an avatar where it landed, and holds a jump, until the viewer sends FINISH_ANIM. The previous viewer sends it when the landing, pre-jump or stand-up animation ends in the viewer and also when the simulator takes the animation away first (`LLAgent::requestStopMotion` and `LLVOAvatar::stopMotion` both call `LLAgent::onAnimStop`). Here only the first sends it. This was taken for the reason walking on the lift is held, and sending it in the second case was built. The capture shows no landing, falling or pre-jump signaled on the lift at any time (`self_animation_states`; `self_finished` 0 on every frame), so that change was taken out again. The difference from the previous viewer stands and nothing reported so far depends on it.

### Changes

1. `seat_sample` and `RootMotion::seat` (`avatar_motion.h`): a seated avatar is drawn where its seat's prims are, predicted or eased ([object motion](../object-motion-and-texture-animation.md)).
2. `WorldScene::apply`: a root whose prediction ends eases from its drawn pose.
3. `avatar_constraints.cpp`: ground anchors are re-taken through the ease-in and released while out of reach.
4. Capture fields `self_sample_z`, `self_velocity_z`, `self_acceleration_z`, `self_ground`, `self_seated` (`captures.md`).
5. Capture fields for what the simulator does with the agent and what this viewer asks of it: `self_sample_x/y`, `self_velocity_x/y`, `self_acceleration_x/y`, `self_controls`, `self_animation_states`, `self_animation_count`, `self_animation_sequence`, `self_finished`, `self_in_air`, `self_grounded`.

### Walking on the lift, from a capture

`20261130-165450-763-8040-0` (F4 by hand, 1,197 frames in 10.2 s, own avatar walking about on a lift descending at 1.00 m/s; a build with changes 1 to 5 and the one described under cause 4). Not a performance capture: only the `self_*` fields were read.

- The simulator sends the avatar every 0.044 s (two of its frames) and moves the support plane (`self_ground`) down 0.178 m every 0.18 s.
- With forward held (`self_controls` 1 throughout a walk), the sample position advances steadily at 1.55 to 1.60 m/s: half the 3.2 m/s walk. The viewer sends the same controls as on ordinary ground, so the half speed is the simulator's.
- The velocity it reports is not that travel. It has two velocities on alternate simulator frames and each update carries the one of the frame it fell on: the walk and none when heading along an axis ((0.26, -3.19) and (0, 0); (3.13, -0.09) and (0.06, -0.01)), or two that add up to the walk, one of them left from an earlier heading ((-1.80, -0.53) and (-0.19, 3.04); (-2.22, -0.89) and (-0.04, 3.15)). The velocity of one sample fails to predict the next sample's position in close to every sample.
- This viewer believed it. The body faces the velocity (the previous viewer's hips rule, above), so it swung through 43 to 66 degrees several times a second, and the 60 ms low pass led the drawn position by a velocity that was either the walk or nothing, so the drawn path wove 0.1 m to either side of the line walked. That is "moving diagonal left then forward then diagonal left, like climbing over geometry that is not flat".
- When one of the two velocities is none, the simulator signals stand and walk in turn (`self_animation_sequence` climbs about 150 a second), and the animation overrider restarted its walk each time.

Changes for it:

6. `RootMotion::travel`, `doubt`, `observed` (`avatar_motion.h`, `root_sample`). `travel` is the velocity between consecutive samples, averaged over about 0.15 s. Each sample that lies further from where the one before put it than 2 cm plus a quarter of the step raises `doubt` by two (to 8 at most) and each that was predicted lowers it by one. While it is 6 or more (three failures running), `observed` is set: the drawn position and the facing use `travel` in place of the received velocity and no acceleration (`velocity_of`, `acceleration_of`). `kinematics` stays as received, for the capture fields and everything else that reads it. On ordinary ground the received velocity predicts and nothing changes. Samples more than 0.5 s apart or 4 m apart are not counted, and a seated avatar's are not.
7. `ao::Controller::Context::travelling` (set from `observed` with `travel` above 0.5 m/s horizontally): a stand the simulator signals does not end the overrider's walk or run while it is set, and takes effect once it clears.
8. Capture fields `self_observed`, `self_travel_x`, `self_travel_y` (`captures.md`).

Replayed offline (a scratch program, not kept, feeding the capture's samples and frame times through `root_sample` and `evaluate_root` of the built library). With the received velocity it reproduces the recorded frames: facing swing 66.0 degrees against 65.8 recorded and a path 0.168 m wide over 1.9 to 3.4 s. With the observed travel the facing turns once to the heading and then holds within about a degree, and the path is 0.047 m wide over the same window (0.192 to 0.068 m over 2.1 to 3.4 s, 0.213 to 0.050 m over 7.9 to 8.7 s). `observed` sets 0.15 s after a walk starts and clears about as long after it stops; it was set on 954 of the capture's 1,187 frames with a sample. What is left of the weave, 4 cm every 0.4 s, is in the simulator's sample positions. Built.

Checked in the viewer the same day, by hand and not captured: walking on the lift was compared with the previous viewer on the same lift and feels about the same in both. Taken as matched and left there.

### Not done

- Changes 6 and 7 were checked by eye only; no capture was taken with them. An F4 capture while walking on the lift would show them: `self_observed` 1, `self_yaw` steady, `self_travel_x/y` steady beside a `self_velocity_x/y` that flips.
- The half speed on the lift is the simulator's and is not changed. The previous viewer feels about the same there, so nothing it sends is known to do better.
- With the animation overrider off, the simulator's own walk and stand still start and stop in turn on the lift.
- A lift that moves up was reported first and only one moving down was captured.
- Walking sends forward without the fast flag (0x400), which the previous viewer always sends with a held key; here it goes out only when running or flying. Walking speed is the same without it (3.2 m/s in a capture of 2026-11-30), so it was left alone.
- A standing avatar is not carried by the prim under it: nothing says which prim that is. The previous viewer does not do it either.
- The drawn root of a standing avatar trails its sample by speed x 0.087 s and a dead-reckoned prim does not, so on a lift that reports a velocity the avatar is drawn that far into (rising) or above (descending) the floor: 4 cm at 0.5 m/s.

## A crowd at Sanctuary (2026-11-21)

Spot `sanctuary-crowd` (`tools/spots/`), a public event: live, 3440x1369 at 75% resolution scale, VSync off, draw distance 192 m, every avatar drawn in full (`max_full_avatars` 0), render thread and `scene_ahead` on. The crowd changed through the session (43 avatars, then 49, 39, 30, 26), so only captures taken seconds apart compare.

### Baseline (`20261121-200930`, 30,227 instances, 43 avatars, 1,302 frames)

- Frame 15.1 ms. It is one serial chain: `cpu_app_prepare_ms` 2.41, then `cpu_renderer_pre_present_ms` 12.34, then `cpu_present_ms` 0.19. The GPU takes 11.80 ms and is idle about 3.3 ms a frame; `frame_slot_wait_ms` is 0 on every frame.
- Render thread: `draw_prepare_retain_ms` 2.50, `draw_prepare_objects_ms` 2.51, `indirect_prepare_ms` 1.37, `record_segment_skin_resources_ms` 1.15, `ui_record_ms` 0.89, `occlusion_ms` 0.79 (hiding 128 instances).
- GPU: opaque 3.49, transparent 2.87, shadow depth 2.01 (19.5 M triangles in cascade 0), water reflection 1.29 on the frames it runs.
- The counts are the same on every frame, and `indirect_content_updates` is nonzero on 469 of the 1,302: a few objects change content on a third of frames.
- At 50% resolution scale the GPU fell only from 13.6 to 11.3 ms (39 avatars, `20261121-205252` and `205317`): most of its time here is geometry, not pixels.

### What was changed

1. **Matching by changes** (`debug.incremental_matching`). The matching of instances to retained objects walked all of them every frame, twice, reaching each one's retained object and mesh. A pooled scan now compares each place's identity, mesh and content revision with what it published last (`IndirectState::active_meshes`, `active_revisions`), and only the places that differ are matched. The walk over every object remains for a list whose identities moved, a mesh event since the last matching, an impostor capture and the first frame. The by-place objects of instances without an identity are tracked (`cached_used`) so two walks of 30,000 empty objects a frame are gone.
2. **A pool of its own for the draw's passes** (`src/fork_join.h`, `debug.draw_fork_join`). A batch ends when its ranges are done, not when every worker has woken and reported, and a worker watches 200 microseconds for the next batch before it sleeps.
3. **Ranges of equal time** (`debug.draw_balance`). Each pooled pass keeps its own division of the instances and moves the boundaries halfway toward equal time after each run (`PreparationState::Partition`).
4. The outfit openness slot of each skinned instance is found once a frame, not twice. New capture fields: `indirect_matched_objects`, `draw_prepare_objects_open_ms`, `draw_prepare_objects_constants_ms`, `draw_prepare_instances_work_ms`, `draw_prepare_instances_longest_ms`. Agent switches under `debug.` (`settings_set`) turn each change off for a comparison in one session.

### Measured

| Median ms | All off (`210644`, 21,038 instances, 26 avatars) | All on (`210559`, 21,613 instances, 30 avatars) |
|---|---:|---:|
| `cpu_renderer_pre_present_ms` | 8.06 | 8.29 |
| `draw_prepare_ms` | 3.51 | 3.38 |
| `draw_prepare_retain_ms` | 1.38 | 0.33 |
| `draw_prepare_instances_ms` | 0.04 | 0.77 |
| `draw_prepare_instances_work_ms` (summed across threads) | 4.85 | 5.07 |
| `draw_prepare_objects_ms` | 1.71 | 1.85 |
| Frame | 10.24 | 10.53 |
| `gpu_renderer_ms` | 10.38 | 10.66 |

- **The matching fell from 1.38 to 0.33 ms and the frame did not change.** The matching used to run on the render thread while the pool did the per-instance pass, so that pass's time was hidden under it. With the matching gone the pass shows as 0.77 ms. Matching and pass together: 1.42 to 1.10 ms, with four more avatars on the side that is on. An earlier pair with more avatars says the same (`205252` off, `205201` on, 25,236 instances, 39 avatars): `cpu_renderer_pre_present_ms` 11.27 and 11.34, `draw_prepare_ms` 5.18 and 4.88.
- **Balanced ranges: the longest range 0.76 ms against 0.92 with equal ranges** (`210559`, `210615`), for 5.1 and 4.8 ms of work, so 0.63 ms would be perfect. The pass ends when its longest range does (`draw_prepare_instances_ms` equals `draw_prepare_instances_longest_ms`): no time is lost waiting for workers to start.
- **The pool by itself is not separated.** With the old pool and the matching by changes the pass took 1.86 ms at 27,254 instances (`203910`); with the new pool and equal ranges 1.57 ms at 25,236 (`205201`). Different crowds.
- Both frames above are limited by the GPU (10.4 to 10.7 ms), so no change to the render thread could show in the frame there.

### What it says

- **The per-instance pass is 4.8 to 5.1 ms of work for 21,000 instances, about 235 ns each.** A thread sample puts it in the bounds and frustum code with no one function standing out, which is what waiting for memory looks like. The likely cause, not established: the instance list is rewritten by the snapshot's threads every frame, and each attachment's skin pose, section centres and palette were written by the pose workers this frame, so the draw's reads come from other cores. The same holds for every pass that walks the instance list, pooled or not: the scan for changes alone, which compares three numbers an instance, takes 0.33 ms. **Tested later the same day and not so: see "The per-instance pass: what it costs and why".**
- **`draw_prepare_objects_ms` is now the longest serial piece (1.7 to 2.5 ms)**: `draw_prepare_objects_open_ms` 0.18 to 0.29, `draw_prepare_objects_constants_ms` 0.16 to 0.28, `shadow_prepare_ms` 0.46 to 0.54, and the rest the first walk over every instance.
- Occlusion culling rested in the last captures (`occlusion_ms` 0) and ran in the earlier ones (0.8 to 1.0 ms for 128 to 133 hidden instances of 16,000 tested): it sits at its one-in-two-hundred threshold here.

### Not done

1. **Per-instance work that does not read the instance.** A compact record for each list place (bounds, flags, mesh, retained object), refreshed only for the places the scan finds changed and for what moved, so the frustum, cascade and occlusion tests read one array. Static objects, about half the list here, would cost a sphere test each. Avatars' attachments need their pose's bounds every frame; having the pose workers check them finite when they publish would take the section centres out of the draw's reads.
2. The objects phase's first walk, the same way: slots handed out from the compact records.
3. `cpu_app_prepare_ms`, 1.7 to 2.4 ms, runs before the draw, not beside it, while the application thread is idle about 6.5 ms beside the draw; `capture_collect_ms` is 0.87 of it while a capture records.
4. The GPU: at this spot it limits the frame as soon as the crowd thins. Shadow depth draws 19.5 M triangles in cascade 0, reflection probes 13.4 M on the frames they run, and half the resolution took only 2.3 ms off.
5. The switches and the old pool path (`legacy_workers`) are for these comparisons and can go once the passes are settled. `debug.draw_fork_join` has no pair of its own yet.
6. `texture_visibility_ms` reaches 8.1 ms at the 95th percentile inside `overlap_scene_ms`, where `captures.md` still places it under `world_update_ms`; 2,846 mesh resources stayed pending throughout the first capture.

### The water's reflection with no water in view

The same spot after the event, 16 avatars, 18,867 instances (`20261121-211048`): frame 8.78 ms, GPU 8.71, of which opaque 2.50, transparent 2.25, shadow depth 1.23 and the water's planar reflection 0.86 on every frame, 12,793 draws and 7.4 M triangles, in a paved square with no water to be seen.

- **Cause.** The reflection was drawn whenever a look downward reached the water's plane within twice the draw distance, which on land is nearly always: the plane lies under the ground. `WaterRenderer::reflection_mask` already kept the pixels from being shaded, but every mirrored object was still drawn.
- **Change.** After the water's surface, a pass that writes nothing passes a pixel wherever water within twice the draw distance shows (`water_showing` in `water.hlsl`, `WaterRenderer::showing`), inside an occlusion query, one per frame slot, read when the slot comes round three frames later. The reflection is drawn from one pixel in 8,192 of the scene's size, stays down to half that, and is kept for three frames past the last such count. Until a first count arrives it is drawn as before, as it is if the query cannot be made.
- **Two things found on the way.** The surface's own pass will not do for the count: it paints water to the horizon, which shows between any two buildings. And a threshold of a few pixels flickers with the antialiasing's jitter: with 16 pixels the reflection ran on 539 of 931 frames (`213221`), for a count that moved between 4 and 21.
- **Measured** (`213753` skipping, `213830` drawing, seconds apart): `gpu_water_reflection_ms` 0.71 to nothing, `probe_draws` 12,650 to 0, `probe_triangles` 6.25 M to 0. `gpu_renderer_ms` 8.26 to 8.15 and the frame 8.27 to 8.37: no change, because `gpu_transparent_ms` rose from 2.29 to 2.77; the likely reading, not established, is the GPU waiting for the render thread's next commands. `cpu_renderer_pre_present_ms` is 6.41 and 6.44: the mirrored view cost the render thread nothing measurable.
- **What limits the frame there.** At half the resolution scale (`213914`) the GPU takes 5.74 ms and the frame 7.94: the CPU's chain, `cpu_app_prepare_ms` 1.37 then `cpu_renderer_pre_present_ms` 6.11. At 75% the two sides are level at about 8.1 ms.
- **Behaviour that changed.** Water coming into view reflects the sky and probes for its first three frames, and a patch of water under about 320 pixels (at 2580x1027) keeps doing so.
- Not done: the draw workers take 1.9 cores in the resource monitor, part of it the 200 microseconds each watches for the next pass; the volumetric clouds' march, 0.33 ms, was not looked into.

### What runs before the draw (2026-11-21)

The frame is the application thread's preparation, then the render thread's draw. At the emptied spot (`213753`) `cpu_app_prepare_ms` was 1.52 ms:

| Part | ms |
|---|---:|
| `capture_collect_ms`, the capture's own counting | 0.63 |
| The interface's update without its layout (`ui_update_ms` 0.85 less `overlap_layout_ms` 0.52) | 0.33 |
| `app_avatar_ms` | 0.13 |
| `app_view_ms` | 0.10 |
| `particles_ms`, `app_lighting_ms`, `app_status_ms`, `app_build_ms` | 0.15 |
| The rest: starting the avatar thread, the interface's lock, the render thread waking | about 0.2 |

- **The capture slowed the frames it measured.** Its counting is now done beside the draw, after the next frame's scene is in place, and that frame reports it (`count_for_capture` in `main.cpp`, `overlap_collect_ms`). Measured (`215431`, 15 avatars, 18,427 instances): `capture_collect_ms` 0.63 to 0.001, `overlap_collect_ms` 0.43, `cpu_app_prepare_ms` 1.52 to 0.79. This changes captures, not the viewer outside one.
- **With that and the water's reflection skipped, the captured frame at this spot went from 8.27 ms (`213830`) to 7.38 (`215431`)**, one avatar and 440 instances fewer. CPU chain 0.79 + 6.17 + 0.17 = 7.13 ms, GPU 7.48: level again, a millisecond lower.
- **Moving the interface's update beside the draw would gain nothing by itself.** It runs while the scene snapshot is copied on another thread (`instance_gather_ms` 0.40, `instance_gather_wait_ms` 0), and the draw cannot start before that copy is done. What is left before the draw is bounded by the copy, which rewrites every instance every frame.
- Not done: the snapshot copying only what changed (it would also stop the instance list being rewritten under the draw's passes, see "What it says" above); `predict_motion` and `step_flexible` beside the draw (part of `app_avatar_ms`, 0.62 ms in the crowd); the once-a-second window title and ten-second diagnostics, where `app_status_ms` reaches 3.3 ms.

## The per-instance pass: what it costs and why (2026-11-21)

The pooled pass over every instance (`prepare_transforms` and `prepare_bounds` in `Renderer::draw`) cost 235 ns an instance in the Sanctuary crowd, and the reading then was memory written by other threads each frame: the snapshot's copy and the skin poses. That was tested before anything was built on it, and it is wrong.

### Where it was measured

- Sanctuary after the event (`sanctuary-crowd`): 17,530 instances, the player's own avatar the only one near (the capture counts 11 in the scene), no shadowed projector. 3440x1369 at 75%, VSync off, settled.
- A club at Mystic Harbor (`mystic-crowd`, saved for `spot_go`): 86 to 98 avatars, 20,000 to 21,600 instances, 18,000 to 19,800 of them in view, **eight shadowed projectors**, all avatars in full. Same viewport and settings. The frame is 15 to 16.6 ms with both sides level: the render thread 14 to 15 ms after 0.9 to 1.0 ms of preparation, the GPU 14.5 to 16.4 ms, of which projector shadow depth 5.8 ms for 79 M triangles.

### What was tested, each behind an agent switch in one session

| Test | Result |
|---|---|
| The snapshot leaves an instance untouched when nothing but its face list could differ (Sanctuary `223529` and `223545`; club `224933` and `224947`) | `draw_prepare_instances_work_ms` 1.82 and 1.83 ms at Sanctuary, 7.90 and 7.51 in the club: no effect on the draw. `instance_gather_ms` 0.31 against 0.33 and 0.53 against 0.54 |
| The world frozen, so no pose is written (club `225009`) | 6.40 ms against 7.90, with two avatars fewer: at most a fifth, and a frozen attachment also skips its transform |
| Each range of a pass kept by the thread that ran it last (club `225023`) | 7.81 against 7.90: none |
| The pass run a second time on the same thread, the second run reported (Sanctuary `223619`) | 1.11 ms against 1.82: there, 40% is memory this thread did not have and 60% the work |
| The same in the club, timed by kind of instance and by part with the time stamp counter | The second run costs what the first does. See below |

The snapshot's skip and the range affinity are taken out again; neither is in the tree.

### What the club's pass spends (ns an instance, the pass already run once on that thread)

| Kind (instances) | Transform | Bounds | Tests against the views, projectors and cascades |
|---|---:|---:|---:|
| World (3,745) | 22 | 38 | 219 |
| Worn, rigid (2,774) | 20 | 36 | 187 |
| Skinned (15,145) | 19 | 122 | 206 |

- **It is work, not memory.** Nothing here is waiting for another thread's cache line; a second run costs the same.
- **The tests were 60% of it, and most of that was `std::isfinite`.** `ViewFrustum::intersects` and `shadows::Cascade::intersects` each check their sphere finite, four calls a test; with this compiler `std::isfinite` is `_fdclass` in the C runtime's DLL, an import (`prism.map`), about 4 ns a call. An instance is tested against the main view, a probe or reflection, three shadow maps twice over and every shadowed projector: about sixty calls with eight projectors.
- **A skinned instance's bounds cost 85 ns more than a rigid one's**: the same calls again, three for each section centre, to check the pose finite.
- That is why Sanctuary's event cost 235 ns an instance and the emptied square 104: avatars' attachments are skinned, and a venue has projectors.

### What was changed

1. **`is_finite` (`src/finite.h`, `debug.finite_inline`)**: the exponent bits, in the caller. It replaces `std::isfinite` in `camera.cpp`, `shadows.cpp`, `scene.h`, `skin_palette.h`, `skin_data.h`, `skin_joint_bounds.h`, `occlusion.cpp`, `projector_shadows.cpp`, `renderer.cpp`, `avatar_frame.cpp`, `avatar_skin.cpp` and `reflection_probes.cpp`. The other files still call `std::isfinite`.
2. **A pose's maker checks its bounds (`SkinPose::bounds_checked`, `check_bounds` in `scene.h`, `debug.pose_bounds_check`)**: the pose workers (`avatar_pose.cpp`) and the flexible prims (`flexible.cpp`) record whether the bounds and every section centre are finite, and the draw reads the answer. A pose from anywhere else says 0 and is checked by the draw as before.
3. **The frustum's six planes at once (`ViewFrustum::packed`, `debug.frustum_packed`)**: the planes are kept a second time by component, eight wide, and a sphere is tried against all six in one step.
4. **Outfit openness slots by list place (`PreparationState::open_places`, `debug.open_slot_places`)**: every skinned instance looked its slot up in a table by its values' address each frame, 15,000 lookups and 1.4 ms on the render thread once the outfit thread had given the crowd its values. A place that holds the same values and mesh as in the last frame takes the same slot.
5. **Prepared records reset in the pass (`debug.prepared_reset_in_pass`)**: each instance's record is reset by the pooled pass that fills it, not by a walk on the render thread before it.
6. A diagnostic, `debug.instance_pass_once` set to false: the pass is run again one instance at a time, twice, and a line for each kind of instance goes to the viewer's output every 600 frames (ns for transform, bounds, view tests, projector tests, cascade tests; first then second run). It slows the frame while it is on.

### Measured (club, seconds apart, 7 s each, alternating)

| Median ms | All on (`233247`, `233313`) | All off (`233300`, `233326`) |
|---|---:|---:|
| `draw_prepare_instances_work_ms` (summed across threads) | 4.90, 4.78 | 8.48, 8.15 |
| `draw_prepare_instances_ms` | 0.96, 0.99 | 1.47, 1.47 |
| `draw_prepare_objects_open_ms` | 0.45, 0.46 | 1.46, 1.38 |
| `draw_prepare_objects_ms` | 4.69, 4.63 | 4.73, 4.51 |
| `draw_prepare_retain_ms` | 0.08, 0.07 | 0.21, 0.20 |
| `draw_prepare_admit_ms` | 0.47, 0.46 | 0.64, 0.61 |
| `draw_prepare_ms` | 6.47, 6.41 | 7.29, 7.06 |
| `cpu_renderer_pre_present_ms` | 14.35, 14.05 | 15.01, 14.47 |
| `cpu_app_prepare_ms` | 1.03, 0.91 | 1.00, 0.90 |
| Frame | 15.86, 15.54 | 16.61, 15.87 |
| `gpu_renderer_ms` | 15.28, 15.07 | 15.33, 14.77 |
| Instances, avatars | 21,351 and 98; 21,341 and 97 | 21,341 and 97; 21,141 and 96 |

Each change off with the others on:

| Off | Capture | What moved |
|---|---|---|
| `debug.finite_inline` | `233339` | pass work 6.29 ms against 4.8, the pass 1.20 against 0.97, admission 0.54 against 0.46 |
| `debug.pose_bounds_check` | `233405` | pass work 5.59 against 4.8 |
| `debug.frustum_packed` | `233418` | pass work 5.34 against 4.6 to 4.9 (20,557 instances) |
| `debug.open_slot_places` | `233352` | `draw_prepare_objects_open_ms` 1.54 against 0.46, `draw_prepare_objects_ms` 4.90 against 4.35 to 4.69 |
| `debug.prepared_reset_in_pass` | `233430` | `draw_prepare_retain_ms` 0.20 against 0.07; pass work the same (4.62) |

- **The pass's work is 227 ns an instance, from 390**, and the pass itself 0.97 ms from 1.47. After the changes the timed parts are 25 to 50 ns for the view tests, 55 to 63 for eight projectors and 37 to 40 for the cascades, and a skinned instance's bounds cost what a rigid one's do (21 ns).
- **`draw_prepare_ms` fell by 0.75 ms, less than its parts.** The openness lookup fell by 1.0 ms and the objects phase did not move: that walk had been bringing each skinned instance and its mesh to the render thread, and the walk after it now pays for them. The objects phase is bound by memory in a way the pooled pass is not.
- **The frame fell by about 0.5 ms** (15.7 against 16.2), with the GPU at 14.8 to 15.3 ms beside it.
- Not controlled: the crowd (94 to 98 avatars, 20,557 to 21,351 instances across the set); the outfit thread worked on one core throughout; captures of 7 s; `233405` had the GPU at 16.1 ms where the others had 14.5 to 15.3. The offline replay (`replay_render`) draws as before. Nothing was run under the validation build.

### What it means for the plan

- **The compact per-place records (item 1 of "Not done" under the Sanctuary crowd) were not built.** Their case was that the pass waits for memory; in a crowd it does not. At Sanctuary's emptied square 40% of a 0.33 ms pass was memory, which records would take: about 0.1 ms there.
- **The snapshot copying only what changed would not help the draw**, and saved 0.02 ms of its own 0.3 to 0.5 ms when tried. In a crowd nearly every instance changes every frame.
- **The objects phase is next: 4.3 to 4.7 ms, serial, on the render thread, for 19,000 instances in view** (`draw_prepare_objects_open_ms` 0.46, `draw_prepare_objects_constants_ms` 0.30, `shadow_prepare_ms` 0.35, and about 3.3 ms in the first walk). That walk reads each instance, its mesh, its pose and its retained object to hand out palette, morph and section-centre slots in order. A thread sample in the club puts `GpuSkinPalette::add` at 5.6% of the render thread. This is where records for each place would pay, and it could be divided among the pool once slots are handed out by a count first.
- **Projector shadows are 5.8 ms of the GPU's 15 in the club**: eight tiles, 65,000 to 75,000 casters and 79 M triangles a frame, most of them the same avatars in every tile. The frame cannot fall below the GPU's time there whatever the render thread does.

### Not done

1. The objects phase's first walk, as above. **Done the next day: see "The objects phase: slots from gathered records".**
2. Projector shadow casters: fewer per tile (an avatar well inside a tile's light is drawn in full to every one), or tiles redrawn less often.
3. `std::isfinite` in the files not listed above, the session's protocol and the interface among them: not per-instance work.
4. `ui_record_ms` is 2.2 ms in the club, and `indirect_prepare_ms` 1.4.
5. The switches and the diagnostic are for these comparisons and can go with the earlier ones.

## The objects phase: slots from gathered records (2026-11-22)

The objects phase of `Renderer::draw` hands every instance a view draws its palette, morph and section-centre slots, in list order with what a view shows before shadow-only geometry, so it ran on the render thread: a walk that read each instance, its mesh, its pose and its retained object. In the club (`mystic-crowd`, 95 to 103 avatars, 20,700 to 24,100 instances, 18,800 to 22,200 in view, all avatars in full by an override) that was 3.3 to 4.3 ms, after an admission walk of 0.25 to 0.45 ms that read the same things for three sums.

### What it was spending

- **A dozen cache lines an instance that the render thread did not have**, for a result that in a settled scene is two numbers: the faces its retained object already counts.
- **One palette for nearly every rigged part.** A palette belongs to an avatar and a mesh's binding, so parts share one only when they are the same mesh: `skin_gpu_palettes` is 13,300 a frame at 95 avatars and 16,200 at 101 (17,200 rigged instances), 680,000 to 815,000 matrices and 44 to 52 MB of expanded palettes (`skin_gpu_matrices`, `skin_palette_bytes`). Each one's first use read the pose, its validation, its binding and the table of bindings (`GpuSkinPalette::add`, 5.6% of the render thread in a sample).

### What was changed

1. **The gather (`PreparationState::Admit`, `debug.objects_gather`).** A pooled pass over the instances, after admission and before the walk, writes a 56-byte record for each instance a view draws: whether only shadow maps do, its palette's address, whether its mesh is weighted and has morphs, its section-centre count, the faces and missing shadow masks its retained object holds, and whether its faces have to be walked (no retained counts yet, a changed index page, a HUD attachment, an impostor capture). The walk reads the records in order, hands out the slots and writes them back into the records; the pooled constants pass that follows puts them into each object's constants. An instance whose faces have to be walked is walked by the same code as before (`prepare_faces`), at its place in the order. With the switch off the old walk runs.
2. **Palette jobs found on the pool (`GpuSkinPalette::ready`, `debug.palette_gather`).** The gather asks, for each skinned instance, whether its palette is one the pose's maker certified and whose binding is already kept, and if so records the job: the joints, where the binding lies and how many matrices. The walk adds it from the record (`GpuSkinPalette::add(Ready,…)`). Any other palette goes by its pose as before, which is also what adds a binding the first time.
3. **Openness slots confirmed on the pool (`debug.open_slots_pooled`).** The places that keep their slot (see the section before) are confirmed in the gather; only the ones that do not are looked up on the render thread afterwards. `SkinOpenSlot::seen` is atomic for it: two places may hold one slot.
4. **Admission's sums on the pool (`debug.admit_pooled`).**
5. New capture fields `draw_prepare_objects_gather_ms` and `draw_prepare_objects_walk_ms`. `InstancePass`, the per-range result of the per-instance pass, is aligned to a cache line.

### Measured (club, seconds apart, 7 s each, alternating; the first three captures hold the same 20,734 instances)

| Median ms | All on (`001304`, `001332`) | The four off (`001317`, `001345`) |
|---|---:|---:|
| `draw_prepare_ms` | 2.41, 2.46 | 5.62, 5.12 |
| `draw_prepare_objects_ms` | 1.23, 1.25 | 3.77, 3.31 |
| `draw_prepare_objects_gather_ms` | 0.44, 0.45 | |
| `draw_prepare_objects_walk_ms` | 0.46, 0.46 | |
| `draw_prepare_objects_open_ms` | 0.01, 0.01 | 0.22, 0.18 |
| `draw_prepare_objects_constants_ms` | 0.25, 0.25 | 0.27, 0.27 |
| `shadow_prepare_ms` | 0.18, 0.19 | 0.35, 0.35 |
| `draw_prepare_admit_ms` | 0.06, 0.06 | 0.26, 0.23 |
| `cpu_record_ms` | 9.91, 9.99 | 12.90, 12.74 |
| `frame_slot_wait_ms` | 4.53, 3.91 | 0.90, 1.81 |
| `cpu_renderer_pre_present_ms` | 15.12, 14.55 | 14.82, 15.51 |
| `cpu_app_prepare_ms` | 0.90, 0.89 | 0.91, 0.93 |
| Frame | 16.49, 16.04 | 16.20, 16.87 |
| `gpu_renderer_ms` | 16.30, 15.92 | 16.18, 16.75 |
| Instances, avatars | 20,734 and 95 | 20,734 and 95; 20,953 and 96 |

- **`draw_prepare_ms` 5.4 to 2.4 ms, and the render thread's recording 12.8 to 9.95.** The objects phase is 1.24 ms from 3.5: 0.44 gathering, 0.46 walking, 0.25 forming constants, 0.18 for shadow-only geometry.
- **The frame did not move, and `cpu_renderer_pre_present_ms` no longer says what the render thread costs there.** The GPU takes 16 to 17 ms a frame; the render thread finishes early and waits for a frame slot, 4 to 4.5 ms where it waited 1 to 2. `cpu_record_ms` is its work.
- Each alone, the others on: `debug.palette_gather` off (`001359`) the walk is 1.41 ms against 0.46 and the gather 0.25 against 0.44, 0.78 ms in the phase; `debug.open_slots_pooled` off (`001412`) `draw_prepare_objects_open_ms` is 0.15 against 0.01. An earlier pair without the palette jobs, in a larger crowd (`20261122-000017` on, `000031` off, 24,150 instances, 101 to 103 avatars): `draw_prepare_ms` 3.86 against 6.50, `draw_prepare_objects_ms` 2.40 against 4.29.
- **The same things are drawn.** Across the pairs `skin_gpu_palettes` (13,287), `skin_cpu_upload_bytes`, `draws` (19,310 to 19,315) and `prepared_faces` (29,868 to 29,878) agree. Two pictures of the frozen world with the gather on and off differ as two with it on do (0.28% of pixels by more than 16 of 255, the antialiasing's jitter and a steam emitter); they were taken before the palette jobs were added and with impostors on at 8 full avatars, and no more are taken there: it is a club. The offline replay draws. Nothing was run under the validation build.
- Not controlled: the crowd (95 to 97 avatars over the set); loading had two meshes pending and the count of ready assets drifted throughout; the outfit thread; the person at the viewer moved the camera between sets, and each set starts from the saved spot.

### What limits that frame now

| | ms |
|---|---:|
| GPU, of which projector shadow depth 5.6 to 7.1 (eight tiles, 74 to 79 M triangles) | 16 to 19 |
| Next frame's avatars beside the draw (`overlap_scene_ms`; the application thread waits for them, `overlap_avatar_wait_ms` 6.1 to 8.1) | 6.9 to 8.9 |
| Render thread's recording (`cpu_record_ms`), of which `ui_record_ms` 2.2, `draw_prepare_ms` 2.4, `indirect_prepare_ms` 1.35, `record_segment_skin_resources_ms` 1.15 | 9.9 |

### Seen while in there, not changed

1. **Projector shadows redraw every caster in every tile every frame**: 62,000 to 75,000 casters and 74 to 79 M triangles for eight lights. It is a third of the GPU's frame in a venue. **Corrected the same day: these are not mostly standing scenery.** 62,000 of the 69,000 to 75,000 caster draws are skinned (`projector_shadow_skinned`), and by triangles three quarters are avatars, so depth kept for what does not move would save a quarter at most. See "Shadow casters too small to show" for what the tiles hold and what was done.
2. **A palette for each rigged part of each avatar.** 13,000 to 16,000 palettes and 44 to 52 MB of matrices a frame from 100 avatars' 1 MB of joints. The GPU's expansion is cheap (0.06 ms); what it costs is on the processor: `avatar_pose_palette_ms` is 10 to 12.5 ms a frame summed over the pose workers, of their 22 to 27.5 (`avatar_worker_ms`), the stage that certifies each palette, and the application thread waits 6 to 8 ms for those workers. The vertex shader could take a vertex's joint and its mesh's bind matrix separately, which needs no palette at all; whether its extra multiplications cost the GPU more than this saves is not known and would have to be measured.
3. **The interface is recorded again every frame: `ui_record_ms` 2.2 ms**, a fifth of the render thread's work in the club and the largest single piece of it now, for an interface that mostly has not changed.
4. **Impostors.** With 8 avatars in full and the rest as impostors at the same spot (`20261121-235656`) the median frame is 9.1 ms, but the 95th percentile is 13.4 and the 99th 16.6, and `cpu_renderer_pre_present_ms` goes from 7.7 to 11.7 and 13.8: a wider spread than with every avatar in full (16.5 median, 18.9 at the 95th). Not looked into, by request: the core comes first.

### Not done

1. The four above.
2. `GpuSkinPalette::add` for a binding seen for the first time, and every palette the pose's maker did not certify, still go by the pose on the render thread: the whole crowd on the frame it arrives.
3. The walk still looks each palette up in `frame.skin_offsets` (13,000 lookups, part of its 0.46 ms); an avatar's parts lie together, so a table for one avatar at a time would do.
4. The diagnostic `debug.instance_pass_once` does not cover the objects phase.

## Shadow casters too small to show (2026-11-22)

After the objects phase the club's frame was the GPU's, 16 to 17 ms, with projector shadow depth 5.6 ms of it and the sun's shadow depth 2.4. The plan was depth kept for casters that do not move. The tiles' contents say otherwise.

### What the projector tiles hold (`debug.instance_pass_once` false; 95 avatars, eight tiles, 83 M triangles a frame)

| Tile | Size | Casters | M triangles |
|---|---:|---:|---:|
| 0 | 2048 | 2,425 | 3.1 |
| 1 | 2048 | 5,925 | 6.7 |
| 2 | 2048 | 3,128 | 3.5 |
| 3 | 2048 | 3,577 | 3.1 |
| 4 | 2048 | 3,543 | 6.6 |
| 5 | 2048 | 11,494 | 29.9 |
| 6 | 1024 | 11,421 | 29.9 |
| 7 | 1024 | 838 | 0.4 |

| M triangles a frame, by texels of its tile across the caster's bounds | under 1 | 1 to 2 | 2 to 4 | 4 to 8 | 8 to 16 | more |
|---|---:|---:|---:|---:|---:|---:|
| Skinned | 5.6 | 4.6 | 6.6 | 10.6 | 11.6 | 24.5 |
| Rigid | 3.0 | 1.2 | 2.0 | 3.4 | 2.6 | 7.6 |

- **Three quarters of the triangles are skinned**: avatars, which move every frame. Kept depth for still casters is not the fix.
- **Two lights hold 60 M of the 83 M.** Tiles 5 and 6 each take half the crowd, nearly the same 11,400 casters; they are sixth and seventh in priority.
- **28% of the triangles belong to casters under 4 texels across, 17% to casters under 2**: rings, nails, lashes and the like, small and dense, whose shadow is at most a few texels inside the shadow of the hand or head they are worn on.

### What was changed

1. **`ShadowSettings::small_casters` (Shadows → Smallest caster, `graphics.shadows.small_casters`, 0 to 16 texels, default 4).** In the pooled per-instance pass a caster is left out of a shadow map in which its bounds are narrower than that many texels: for the sun's maps, twice its radius against the map's texel in metres; for a projector's tile, its radius times the tile's size over the light's tangent against its depth from the light, which is the last column of the tile's matrix applied to its centre. 0 leaves none out, which is the comparison.
2. **Draw priority (`debug.draw_priority`).** The thread that draws and the draw's pool run one step above normal priority. The pose workers for the next frame run beside them and have time to spare: the application thread waits 6.5 to 8 ms for them in a frame of 12 to 14.
3. The diagnostic `debug.instance_pass_once` false also prints the two tables above every 600 frames.

### Measured

Smallest caster at 4 against 0 (club, 91 avatars, 22,100 to 22,400 instances, alternating, 7 s each):

| Median | 4 texels (`003840`, `003909`) | 0 (`003855`) |
|---|---:|---:|
| Frame ms | 13.74, 13.95 | 16.13 |
| `gpu_renderer_ms` | 13.90, 14.00 | 15.91 |
| `gpu_projector_shadow_depth_ms` | 4.21, 4.15 | 5.50 |
| `gpu_shadow_depth_ms` | 1.89, 1.90 | 2.44 |
| `projector_shadow_triangles` | 57.0 M, 55.9 M | 75.0 M |
| `projector_shadow_casters` | 52,811, 51,567 | 68,753 |
| `shadow_0_triangles`, `shadow_1_triangles` | 19.5 M and 4.5 M; 19.8 M and 4.5 M | 24.1 M and 7.9 M |
| `cpu_renderer_pre_present_ms` | 12.24, 12.46 | 14.56 |
| `frame_slot_wait_ms` | 0, 0 | 3.28 |
| `cpu_record_ms` | 11.51, 11.56 | 10.39 |
| `draw_prepare_ms` | 4.05, 4.03 | 2.79 |

- **The frame fell by 2.3 ms, the GPU by 2.0.** A quarter of the projector tiles' triangles and a quarter of the sun's went.
- **The render thread's own timers rose as its wait went**: `draw_prepare_ms` 2.8 to 4.0, the gather, the slot walk and the constants pass each about double. With the GPU limiting the frame the render thread waited 3 ms for a frame slot first, and then drew after the pose workers had finished; without the wait it draws beside them, 24 to 27 ms of work a frame across the same cores. **The draw's timers from GPU-limited captures, the objects phase's 2.4 ms among them, are what it costs alone; 3 to 4 ms is what it costs beside the poses.**

Draw priority on and off (79 avatars by then, 19,200 to 19,900 instances; `004601` and `004628` on, `004614` off): `draw_prepare_ms` 3.04 and 3.15 against 3.66, the slot walk 0.60 and 0.63 against 0.97, `overlap_scene_ms` 7.1 and 7.8 against 7.3 (the poses are not slowed measurably). The frame is 12.4 to 12.7 ms in all three, 0.5 ms above the processor's chain: the two sides are level.

- **The frame-rate graph costs the render thread about 1 ms.** It was hidden during that set: `ui_record_ms` is 1.82 in the first capture and 0.90 and 0.78 in the next two. Every capture before that had it showing.
- Not controlled: the crowd (91 avatars for the first set, 78 to 80 for the second); one capture on the off side of each set; the interface as above. The offline replay's picture is the same before and after (no pixel differs by more than 16 of 255). **No picture of shadows with the cutoff on has been looked at**: the club is not photographed, and the replay has no caster that small.

### Behaviour that changed

- A caster narrower than 4 texels of a shadow map no longer casts in it. In a 2048 tile of a light 10 m away that is about 4 cm; in the sun's near map a few centimetres, in its far map some tens. A small object standing alone, far from the sun's near map or from a projector, loses its shadow before it used to.

### Not done

1. **Tiles drawn in turn.** With the two most important tiles drawn every frame and the other six on alternate frames, split so the two heavy ones fall on different frames, a frame would draw 47 M of 83 M triangles. Needs tiles that keep their place in the atlas, a clear for one tile, and the matrix a tile was drawn with kept for receiving. Shadows from the lesser lights would follow their casters a frame late.
2. Coarser avatars in shadow maps (a lower level of detail), for the sun as well: the largest cut on offer, and it needs the lower level resident.
3. The cutoff counts texels of the map, not pixels on screen: a tile is sized from the screen (1.25 texels a pixel), so they are close for projectors, but not for the sun's far map.
4. The frame-rate graph's 1 ms, with the rest of `ui_record_ms`.

## A forest view: the GPU's frame, and a change that gained nothing (2026-11-22)

Spot `mirromere-view` (Mirromere): a stream between grass and trees, 9,700 to 12,100 instances, 3,900 to 4,000 in view, 13 to 16 avatars, 8 in full. 3440x1369 at 75%, VSync off, settled.

| Median ms (`20261122-005927`) | |
|---|---:|
| Frame | 11.73 |
| `gpu_renderer_ms` | 11.66 |
| `cpu_record_ms` (the render thread's work; it waits 6.5 ms for a frame slot) | 3.85 |
| `gpu_transparent_ms` and `gpu_transparency_resolve_ms` | 3.42 and 0.75 |
| `gpu_opaque_ms` | 3.26 |
| `gpu_water_reflection_ms` | 1.22 |
| `gpu_cloud_march_ms` | 1.14 |
| `gpu_shadow_depth_ms` | 0.96 |

- **The opposite of the club: the GPU takes three times the render thread's work.** Nothing done to the draw's preparation shows here.
- **Blended faces are the largest piece, 4.2 ms**: 7.86 M blended fragments a frame (`transparency_fragments`), three for every pixel of the scene, from 1,150 faces in view, most of them `world.blend.automatic.soft_texture` in the manifest: foliage and grass whose textures have soft edges.
- **Tried and taken out: rejected fragments leaving the lit shader before its lighting.** `discard` only marks a fragment, and the lighting below it still ran for back faces of one-sided materials, masked-out texels, and blended texels too faint to be stored. With an early return for those (`20261122-010616`) against without (`010636`): `gpu_transparent_ms` 3.26 against 3.36, `gpu_opaque_ms` 3.22 against 3.21, the frame 10.75 against 10.86. Inside the noise, so it is not in the tree. The 7.86 M are fragments that are stored, each lit in full, at about the cost of an opaque pixel.

### What the blended pass spends, taken apart with shader hot reload

The viewer rebuilds and swaps its shaders when a file under `shaders/` changes, so each of these was an edit to `scene.hlsl`, a capture, and the edit undone. None is in the tree.

| Change to the shader | `gpu_transparent_ms` | `gpu_transparency_resolve_ms` | Fragments stored |
|---|---:|---:|---:|
| None (`011332`) | 3.30 | 0.74 | 8.54 M |
| Blended fragments unlit (`011450`) | 2.08 | 0.74 | |
| Unlit, and nothing stored (`011524`) | 1.17 | 0 | 0 |
| A fragment on the other side of the water returns before anything else (`011332` itself, against `010616` and `010636`) | 3.30 against 3.26 and 3.36 | | |
| Cover from 0.9 opacity, not 0.99 (`011622`) | 3.28 | 0.74 | 8.26 M |
| Cover from 0.5 (`011656`) | 2.99 | 0.63 | 6.13 M |
| Cover never (`012201`) | 3.37 | 0.74 | 8.56 M |
| Fragments under 2% opacity not stored (`012111`) | 3.24 | 0.61 | 6.81 M |

- **Of 4.0 ms: lighting 1.2, storing the fragments 0.9, the composite 0.74, and 1.2 for everything else** (the geometry of four passes, the texture lookups, the cover pass).
- **Fragments that are thrown away cost nothing to speak of.** Returning early for rejected fragments, and for the other side of the water, each changed nothing: the GPU does not go on shading what `discard` has marked.
- **They are not leaves.** By opacity, of the 8.5 M stored: over 0.9, 0.11 M; 0.5 to 0.9, 0.81 M; 0.1 to 0.5, 4.10 M; 0.02 to 0.1, 1.79 M; under 0.02, about 1.7 M. Nine in ten are under half opaque and two in five under a tenth: mist, light shafts, soft shadow planes and the like, in layers. Foliage with on/off alpha is already drawn as a mask (7,700 `world.mask.authored` faces and 780 `world.mask.automatic`).
- **The cover pass hides nothing here**: 24,000 fragments of 8.5 M. It needs fragments at least 0.99 opaque to hide behind, and there are next to none.

### Changed: blended faces drawn once where there is water (`debug.blended_once`)

Where a region has water, which is nearly everywhere, the blended faces were drawn twice, once for each side of its surface, each pass throwing away the other side's fragments: with the cover pass, four passes over every blended face. With exact transparency they are now drawn once. `oit_store` gives a fragment on the far side of the water a negative depth (`waterClip.z` says which side that is), and the two composites take one side each (`oit_resolve_far_ps.dxil`, `oit.hlsl` built with `OIT_FAR`). One cover pass serves both sides: from an eye above the water nothing under it is nearer than anything over it, and the other way about. Without exact transparency the two sorted passes remain.

| Median ms | Once (`012851`, `012930`) | Twice (`012838`, `012917`) |
|---|---:|---:|
| `gpu_renderer_ms` | 10.46, 10.45 | 10.64, 10.65 |
| `gpu_transparent_ms` | 3.20 | 3.39 |
| `gpu_transparency_resolve_far_ms` | 0.17 | 0.01 |
| Frame | 10.54, 10.58 | 10.70, 10.82 |
| `transparency_cover_draws` | 1 | 2 |

- **0.2 ms of the GPU's 10.6, twice over.** Less than four passes becoming two suggests, because the passes that went were the ones whose fragments were all thrown away. The far composite now reads every pixel's list to find its own, 0.17 ms where it had nothing to read.
- Two pictures of the frozen world with it on and off differ as two with it on do (TAA's jitter). `transparency_fragments` is the same (7.86 M).

### Not done

1. **The blended pass's cost is its 8 M faint fragments, and what is left to cut changes the picture a little**: not storing fragments under 2% opacity (0.2 ms measured; stacked faint layers lose some haze); lighting the faint ones more cheaply (they are two fifths of the 1.2 ms of lighting); compositing the faint ones by weighted blending and keeping the lists for the rest (they are two fifths of the 1.6 ms of storing and compositing).
2. The cover pass resting where it hides nothing, as occlusion culling does: one more pass over the blended faces, about 0.1 ms here.
3. The far composite skipped while no fragment has been marked far for some frames.
4. The water's planar reflection, 1.1 ms where the stream shows; the clouds' march, 0.7 to 1.2 ms from one capture to the next at the same spot.

## Impostors thrown away every frame (2026-11-23)

Reported: with 8 avatars in full a crowd ran at 40 to 50 frames a second, and at 80 with every avatar in full. Measured at Mystic Harbor (spot `mystic-crowd`'s region; camera 88.12, 205.68, 2005.04, heading 257.2, pitch -9.9), 66 to 70 avatars, 19,600 to 21,400 instances, 3440x1369, 192 m, VSync off. Medians, 8 s captures.

### What the captures showed

| | Every avatar in full (`034140`) | 8 in full (`034120`) |
|---|---:|---:|
| Frame (ms) | 12.4 | 19.3 |
| `cpu_record_ms` | 10.3 | 17.1 |
| `gpu_renderer_ms` | 11.7 | 11.9 |
| `main_visible_instances` | 17,100 | 16,963 |
| `impostor_cached` / `impostor_fallbacks` / `impostor_updates` | 0 / 0 / 0 | 2 / 56 / 2 |
| `impostor_prepare_ms` | 0.08 | 2.59 |
| `draw_prepare_retain_ms` | 0.07 | 2.93 |
| `indirect_prepare_ms` (`indirect_setup_ms`) | 1.55 (0.23) | 3.56 (1.58) |
| `indirect_content_updates` | 0 | 439 |

The two cached avatars of each frame were the two captured in that frame. `prepare_impostors` marked every capture invalid when the lighting changed, and one of its tests was whether the sun's direction was bit for bit the frame before's. A region whose day runs moves the sun every frame, so every capture lasted one frame: 56 avatars fell back to full geometry, two more were captured, their parts left the retained tables and came back (439 objects published again a frame), and every frame matched every object. Where the sun stands still (a fixed sky, or Settings' own time of day) impostors worked, which is why the captures of 2026-11-14 and 2026-11-21 at other places showed a gain. With `graphics.time_of_day` set to midday in the same session, nothing rebuilt: 54 cached, 0 fallbacks, frame 9.0 ms (`034531`).

### What was changed

- `renderer_impostors.cpp`, `renderer_impostors.h`: the sun's direction no longer invalidates captures. Each capture keeps the direction it was lit by (`Entry::light`), and one more than a degree from the present sun is captured again ahead of the others, still shown meanwhile. A sudden change of sky (a new time of day) therefore shows for a few frames on impostors lit the old way, not as the whole crowd in full geometry.
- The parts of this frame's captures are the end of the draw's list (after the quads, which are in the order they were made), as a picture's already were, not where they stood in the scene's list. `Renderer::draw` matches the places before that tail against last frame's and takes the tail as it comes (`IndirectState::matched_published` replaces `matched_capture_only`). Agent switch `debug.impostor_capture_tail`, false for the list as it was.
- `prepare_impostors` looks an avatar's group up once, not once a part.

### Measured (same session after the rebuild, alternating, the region's own sky, 70 avatars, 8 in full, 60 cached, 0 fallbacks)

| | Tail off (`035801`, `035829`) | Tail on (`035747`, `035815`, `035844`) |
|---|---:|---:|
| Frame (ms) | 10.67, 9.06 | 8.87, 8.65, 8.54 |
| `cpu_renderer_pre_present_ms` | 8.60, 7.67 | 7.38, 7.14, 7.15 |
| `draw_prepare_retain_ms` (`829` against `844`) | 0.57 | 0.06 |
| `indirect_setup_ms` | 0.55 | 0.14 |
| Frames that matched every object | all | 170 of 880 |

Every avatar in full, same minute (`035913`): 12.6 ms, `gpu_renderer_ms` 9.8 against 6.1. Not controlled: the crowd (66 to 70 avatars across the session), the interface (`ui_record_ms` 1.62 in `829` and 0.73 in `844`, so that pair's total is not the tail's alone; the two phase timers are), and `035801` has frames of 30 ms the others do not.

### What the frame is now, 8 in full (`035844`)

The render thread, 6.6 ms of recording against 6.1 ms of GPU: the passes 2.6 (the interface's 387 draws 0.73, impostor captures 0.67), draw preparation 1.2, `impostor_prepare_ms` 0.78, the indirect tables 0.62, skin and other resources 1.0. The avatar thread is done some 4 ms into the draw and is not what the frame waits for. Sampled: `Ui::render` 15.5% of the render thread, `prepare_impostors` 10.2%, the captures' direct draws 9.1%.

### How the Aurora viewer does it (read from its source, commit 68e78e8; nothing measured)

Its rendering is of the same family as this one (GPU culling into indirect draws from shared buffers, a render thread, skinning in the vertex shader in every pass, no skin cache), and its impostors have the same limits as these (two captures a frame). What differs:

1. An avatar's attachments are placed on the GPU from matrices at the end of its palette ("anchors"), and rigged bounds come from joint boxes in a compute pass. Its per-frame CPU work never visits an attachment; this viewer's visits every part of every avatar in several passes.
2. An impostor's parts stay in the retained scene and the cull shader drops every face whose wearer is not drawn in full. Nothing enters or leaves a table when an avatar becomes an impostor or is captured.
3. An impostor is captured again after 0.15 s plus its distance over 60 m, at most a second, so a crowd does not ask for two captures every frame as this one does (0.1 or 0.2 s whatever the distance).
4. Avatars and attachments are left out of reflection probes, and impostors cast no shadows.
5. Sixteen avatars in full by default, and an autotune that lowers that and the draw distance to hold a frame rate.

### Retained parts behind a flag: tried, a loss (2026-11-23)

The first stage of retained avatar groups as "Not done" 1 had it: every part keeps its place in the draw's list and its retained object whatever its avatar is drawn as, a flag for each place keeps a hidden part out of every view, and the quads follow. The list is then the scene's, so the matching never walks it for an impostor's sake. Built, with a switch, and measured against the list without hidden parts in the same session (75 avatars, 22,300 instances, 8 in full, 64 cached):

| | Parts out of the list (`041953`) | Parts kept, hidden (`041937`, `042113`) |
|---|---:|---:|
| Frame (ms) | 8.92 | 9.81, 9.67 |
| `cpu_renderer_pre_present_ms` | 7.43 | 8.17, 8.18 |
| `resource_prepare_ms` | 0.48 | 0.88 |
| `record_segment_sort_bindings_ms` | 0.05 | 0.26 |
| `record_segment_skin_resources_ms` | 0.43 | 0.62 |
| `indirect_prepare_ms` | 0.54 | 0.76 |
| `draw_prepare_ms` | 1.17 | 1.34 |

A hidden place did no transform, bounds, admission or record, and still cost: the TAA motion buffer is one 80-byte record a place, cleared and uploaded whole every frame (1.8 MB against 0.5); the terrain pass, the object records and the fitting each follow a pointer to every place's retained object; and every pooled pass reads every place's prepared record to learn it is not wanted. This draw visits every place in some eight passes a frame, so a place that is in the list costs whatever it draws. Aurora's hidden parts cost nothing because its frame visits no part at all (event-driven sets, culling on the GPU); that is B1's dirty lists, not a flag. **The mode is not in the tree.**

Kept from the same work (`debug.impostor_groups`, false for the walk of every part): `SceneSnapshot` now says for each place whether its content or its pose and place changed in its last update, and whether any instance arrived, left or moved (`SceneLayout`, carried by `InstanceView`). While the list has not moved, `prepare_impostors` goes through only the groups one of whose parts changed, or that had a part not ready, a texture event, or a selection to look for. Measured with the parts kept in the list: `impostor_prepare_ms` 0.78 to 0.52 (`042113` against `041937`). **Built with the parts out of the list again, where it has not been run**: it needs one capture at 8 in full, switch on and off.

### What the frames that match every object are (`041953`, parts out of the list)

196 of 861 frames matched every object, and 184 of them are frames on which the number of cached impostors changed: an impostor's content changed (a texture arriving, a face's content revision), its capture no longer counted, and the avatar was drawn in full until captured again, a frame or two later. Its 300 parts enter the list and leave it again. Those frames: `cpu_record_ms` 8.50 against 6.60, `draw_prepare_ms` 1.86 against 1.11, `indirect_prepare_ms` 1.30 against 0.50, frame 10.5 against 8.7 ms. The capture's size changed on 5 frames and the scene's own list on 4. Whether these are content changes or an avatar found not ready (a part under the pointer, a mesh) the capture does not say; `impostor_fallbacks` counts both.

### A changed impostor kept until captured again (2026-11-23)

What was changed (`prepare_impostors`): a group's `ready` now means only that every part can be captured; what wants the avatar as its parts whatever its rank (selected, under a pointer, across the near plane) is its own flag, `geometry`. An avatar that is not in full, has a capture, and whose content has changed since or has a part not ready keeps its quad; it is counted in `impostor_stale` (a new capture field, within `impostor_cached`). One with no capture at all is captured before one with a stale one (priority 2000 against 1000). One whose part stays not ready is drawn as its parts after 2 s, so that a mesh that cannot be had does not leave a still picture. `debug.impostor_keep_stale` set to false is the behaviour before.

Measured at the same place later the same day, a quieter crowd (57 avatars in view, 8 in full, 49 cached, 3440x1369, VSync off), on and off alternately in one session:

| | On (`142529`) | Off (`142547`) | On (`142625`) | Off (`142658`) | On (`142731`) |
|---|---:|---:|---:|---:|---:|
| Frames | 1427 | 1412 | 3421 | 3025 | 3512 |
| Frame (ms, median) | 6.72 | 6.85 | 6.97 | 7.69 | 6.90 |
| `cpu_renderer_pre_present_ms` | 5.55 | 5.64 | 5.74 | 6.34 | 5.71 |
| Frames with a fallback | 0 | 5 | 0 | 23 | 0 |
| Most avatars fallen back on a frame | 0 | 1 | 0 | 19 | 0 |
| Frames with a stale impostor | 0 | 0 | 32 | 0 | 2 |
| Frames that matched every object | 61 | 66 | 149 | 352 | 20 |

It does what it was made to do: no avatar went back to its parts with it on, and the changed ones were shown stale instead. The 23 fallback frames of `142658` had a median render thread of 13.4 ms against 6.3 for that capture's other frames (19 avatars in full for some ten frames); the 32 stale frames of `142625` had 6.85 against 5.74.

**Not controlled, and why this is not a timing claim.** The events are the crowd's own and differ from run to run: `142658` had avatars arriving (the number in view went between 54 and 58, meshes became ready on most of its match-all frames), and no on run had an event of that size. The camera followed the avatar in all five (the spot's settle wait timed out and the hold was not in place). `gpu_renderer_ms` was 5.75 to 5.84 throughout, close to the frame. The morning's crowd, where a quarter of the frames had a fallback, was not there to measure against.

What the frames that still match every object are, with it on (`142625`, 149 of 3,421): 30 are frames on which a stale impostor appears, so the event that changes an avatar's content also moves the list or makes a mesh ready, and keeping the quad spares drawing the avatar in full but not the match; 37 more are frames on which the instance count changed; on the other 80 the list had the same length and its identities had moved (`indirect_stale_departed` and `indirect_position_misses` non-zero on every one). Those last are the scene's own list changing order, not impostors, and are not looked into.

### The camera going round a crowd (2026-11-23)

The person's capture `143907` (their own session, 8 in full, 31 to 41 cached, 16,500 instances, 3440x1369, VSync off): 1.4 s still, then 2.5 s of the camera going round the crowd (29 m of path, 150 degrees of yaw, 167 frames), then still again. Medians, still against moving:

| | Still | Moving |
|---|---:|---:|
| Frame (ms) | 8.40 | 13.76 (17.9 in its worst half second) |
| `cpu_renderer_pre_present_ms` | 7.11 | 10.55 |
| `cpu_app_prepare_ms` | 0.68 | 1.89 |
| `gpu_renderer_ms` | 8.43 | 10.38 |
| `impostor_prepare_ms` | 0.47 | 1.48 |
| `record_segment_before_prepare_ms` | 0.79 | 2.31 |
| `draw_prepare_retain_ms` | 0.05 | 0.54 |
| `indirect_prepare_ms` | 0.71 | 1.03 |
| `ui_record_ms` | 0.57 | 1.12 |
| `overlap_layout_ms` | 0.62 | 1.94 |
| `avatar_worker_ms` (summed) | 4.40 | 6.37 |
| `indirect_matched_objects` | 0 | 9,513 |

Still, the frame is the GPU's; moving, it is the application thread's preparation and then the render thread.

Within the moving frames:

- **Impostor textures made and destroyed.** `impostor_bytes` changed on 72 of 167 frames. On those, `impostor_prepare_ms` was 2.2 (grew) and 2.5 (shrank) against 0.96 on the others, and the render thread 12.3 and 12.7 against 9.6. An avatar leaving the view had its capture destroyed, one coming back had one made, and the size asked for changes with every doubling of the avatar on screen and with how many avatars share the budget, which was the number in view.
- **Every object matched on 122 of 167 frames**: render thread 11.3 against 8.6 ms on the 45 that did not. The cached count changed on 27 frames and the scene's instance count on 30; the rest are a quad given a new identity with each new texture, which moved it among the quads, an avatar out of view put back in the list as its parts (300 places), and avatars changing between full and impostor as the nearest eight in view changed.
- **Not the impostors' doing**: the interface (name tags laid out again as they move: `overlap_layout_ms` +1.3 beside the draw, `ui_record_ms` +0.56 on the render thread); the shadow maps and probes drawn again (`gpu_renderer_ms` +1.95, `shadow_1_triangles` 1.0 M to 2.5 M); the occlusion raster run again (+0.27); four to six more avatars posed a frame; textures arriving for what came into view.

What was changed (`prepare_impostors`, all behind `debug.impostor_steady`, false for the behaviour before):

1. A texture an avatar gives up goes to a list of spares (up to 16, counted in the budget) and the next avatar that wants that size takes one; none is made while a spare fits.
2. An entry's quad keeps its identity for as long as the entry lives; another texture is a new content revision.
3. A larger size is kept until the avatar would fit the next one down at half as large again on screen.
4. An avatar out of view and more than 6 m away keeps its capture, its parts stay out of the list and its quad in it (`impostor_held`); an impostor in view casts no shadow either. Its share of the budget is counted whether or not it is in view.
5. A capture made from more than 60 degrees round the avatar is not shown; the avatar is drawn as its parts and captured before the others.

**Run by the person in a new session (`150246`: 11.7 s of the camera going round, 965 frames; the viewer had just been started and textures were still arriving, 8 decoding and 16 fetching throughout, and the sweep is another one, so this is not like for like):**

| Moving frames | Before (`143907`) | After (`150246`) |
|---|---:|---:|
| Frame (ms, median) | 13.76 | 11.17 |
| `cpu_renderer_pre_present_ms` | 10.55 | 8.48 |
| `cpu_app_prepare_ms` | 1.89 | 1.34 |
| `impostor_prepare_ms` | 1.48 | 0.70 |
| `draw_prepare_retain_ms` | 0.54 | 0.09 |
| Frames on which a capture texture was made or destroyed | 43% | 2% |
| Frames that matched every object | 73% | 34% |
| `impostor_held` (median) | - | 5 |

The still frames before the sweep were 8.4 ms then and 9.3 now (streaming), so the cost of moving went from 5.4 ms to about 1.9. `150305`, taken after it, is a still camera at another view that the GPU limits (11.5 ms) and says nothing about this.

**What the dips that are left are** (`150246`, the 100 moving frames over 16 ms against the other 865):

- The application thread, not the render thread, is the longer on them: `overlap_scene_ms` 3.2 to 10.9 (the wait for the avatar thread 2.2 to 4.6, then the next frame's world update and avatar content), `avatar_finish_ms` 2.5 to 5.4, `avatar_preparation_ms` 0.09 to 1.85 (avatars rebuilt because an outfit, shape or mesh changed), `overlap_ms` 9.1 to 16.1.
- 79 of the 100 matched every object, and on 62 of those `ready_meshes` changed from the frame before: a mesh finished loading. Over all the moving frames, 226 of the 330 that matched every object had `ready_meshes` change. Render thread 8.3 to 11.0 on the dips.
- So: meshes arriving while the camera moves (levels of detail, presumably; which meshes and why is not established), each one rebuilding an avatar on the avatar thread and matching every object in the draw.

**Changed for the second of those (`Renderer::draw`'s `find_changes`, `debug.mesh_event_matching`, false for the walk as before):** a mesh that became ready, had a page published or was removed since the last matching no longer takes the walk over every object. All such a place needs is to be matched again (its faces are counted once its mesh is ready), so the places whose mesh is one of them join the changed places. More than 64 such meshes at once, or events the matching did not see, still take the walk. **Compiled; not linked (the viewer was open) and not run.** It should also spare the walk on most frames while a place loads.

**Run since, with scripted camera steps (`152234`, `152311`, `152400`, `152449`; 30 steps in 21 s, so mostly still frames, and the first run fetched meshes the others had: no timing is taken from them).** They show each switch doing what it says: with `debug.mesh_event_matching` on, 14 of 3,159 frames matched every object while `ready_meshes` changed on 119; off, 99 of 3,310 with it changing on 83. With `debug.impostor_steady` off a capture texture was made or destroyed on 50 frames, on 1 to 6 with it on.

### Why meshes arrive as the camera turns, and what out of view still costs (2026-11-23)

**Levels of detail by depth.** `avatar::project_avatar` took an avatar's size on screen from its depth along the view while it was in view, and from its distance when it was not. In a 3440x1369 view the depth of an avatar at the edge is 0.57 of its distance, so an avatar going from the centre to the edge grew 1.7 times by that measure, and one leaving the view shrank back at once: turning the camera alone took avatars across the level-of-detail boundaries (32, 96 and 256 pixels, kept between 0.75 and 1.15 of each) and back. Each crossing asks for every attachment's mesh at the other level, and when they arrive the avatar is rebuilt in its job (`Actor::evaluate`, `avatar_preparation_ms`), which the frame waits for. Now by distance always (`QualityView::by_distance`, `debug.avatar_lod_by_distance`, false for the measure as before). An avatar at the far edge of a very wide view can be one level lower than it was. **Not measured.**

**Out of view, in the shadow maps.** The person's second sweep on the build with `debug.impostor_steady` (`152554`, 12 s moving, 1,124 frames): moving frame 10.8 ms median against 6.7 still, 108 frames over 16 ms, every object matched on 10% of moving frames (34% in `150246`, 73% in `143907`). Still against moving: `shadow_0_skinned` 603 to 3,312, `shadow_0_triangles` 6.0 M to 22.5 M, `skin_gpu_palettes` 1,851 to 7,082, `prepared_instances` 5,779 to 11,670, `draw_prepare_instances_work_ms` 1.25 to 3.54, `avatar_pose_palette_ms` 1.09 to 2.34. It ended still, turned away from the crowd, with 8 in full, 1 cached, 10 held and the other 39 avatars in the list as their parts: `shadow_0_triangles` 26.8 M, render thread 7.2 ms against 5.5 facing all 57. An avatar in view beyond the nearest eight is an impostor and casts no shadow; out of view it was in the list in full unless it had a capture (the ones that had been in full when they left had none) or was within 6 m of the camera (in a crowd, many are).

Changed (`debug.impostor_away_hidden`, needs `debug.impostor_steady`; `impostor_away` counts them): an avatar out of view and more than 6 m from the camera is out of the list whether or not it has a capture, and of those within 6 m only the nearest half as many as are in full in view (at least one) stay in it. Coming into view without a capture it is drawn as its parts until it has one, as before. **What a person may notice: the shadow of an avatar among the nearest eight goes when the avatar leaves the view more than 6 m away.**

One pair at a still camera turned away from the crowd from 14 m, all 68 avatars out of view, 63 with captures (`154731` on, `154745` off): frame 4.13 against 4.37 ms, `shadow_0_skinned` 175 against 748, `skin_gpu_palettes` 294 against 1,316: five avatars' worth, because only five had no capture there. The pairs taken from inside the crowd (`155557` on 6.0 ms, `155608` off 12.5, `155621` on 10.2) are not a comparison: the person was moving the camera meanwhile and the number in view went from 11 to 63 to 40.

**The person's third sweep, on the build with it (`155759`: 79 avatars, 22,700 instances, 10.6 s moving; the session was six minutes old).** Moving frames against the second sweep's (`152554`, 57 avatars, a session that had already been swept four times):

| Moving frames | `152554` | `155759` |
|---|---:|---:|
| Frame (ms, median) | 11.73 | 15.47 |
| `cpu_renderer_pre_present_ms` (still, then moving) | 5.53, 9.17 | 7.00, 9.43 |
| `shadow_0_triangles` | 22.5 M | 8.9 M |
| `skin_gpu_palettes` | 7,082 | 2,610 |
| `prepared_instances` | 11,670 | 6,746 |
| `cpu_app_prepare_ms` | 1.43 | 2.58 |
| `overlap_avatar_wait_ms` | 2.22 | 5.35 |
| `avatar_preparation_ms` | 0.09 | 2.01 |
| `avatar_begin_ms` | 1.50 | 3.46 |
| Mesh requests during the capture | 114 | 1,872 |

So what is out of view no longer costs the draw: the render thread's cost of moving is 2.4 ms where it was 3.6, with a third more avatars. The frame is longer all the same, and it is the avatar thread's: `mesh_http_requests` rose by 1,872 during the capture (and by 1,075 more in the 15 s after it with the camera still, `155816`), the avatars were rebuilt on 549 of 661 moving frames, and the application thread waited for them. `152554` had none of that because four scripted sweeps had already brought every level of detail in; `155759` is what the first look round a crowd costs.

**Changed for it (`avatar::QualityView::hold_impostors`, `debug.avatar_lod_hold`, false for the behaviour before):** an avatar the renderer draws as an impostor or holds out of view keeps the level of detail it has, for its attachments' meshes and its system body, when its size on screen would allow a lower one; it still goes up. A lower level spares an impostor nothing in the frame (it is drawn into its capture, twice a frame for the whole crowd), and taking it costs every attachment's mesh at that level and a rebuild the frame waits for; then the camera comes back and it goes up again. An avatar in full follows its size both ways as before. What it costs: the meshes of an avatar that was once near stay at that level while it is an impostor.

**The person's fourth sweep, on the build with it (`160749`: 72 avatars, 20,000 instances, 11 s moving, a session five minutes old; the third sweep's numbers over the same kind of window in brackets, another crowd and another sweep):** mesh requests during the capture 482 (1,872); frames with an avatar rebuilt 252 of 867 (549 of 661); `avatar_preparation_ms` in total 1,021 (1,997); moving frame 12.3 ms median (15.0); frames over 16 ms 194 of 867 (286 of 661); render thread 8.7 (9.3).

**What its worst frames were.** The camera stood in the crowd, turned away from it (59 cached to 0 in half a second) and back. Turned away, 61 avatars were out of the list and 18 of them had a capture; turning back, 45 were drawn as their parts at once: one frame of 62 ms, then 22 to 41 ms for half a second while two a frame were captured. The captures had gone as the avatars left the view: the few nearest ones out of view within 6 m stay in the list, an avatar that stayed there gave its capture up, and as the camera turned a nearer one took its place among those few and it was out of the list with nothing. Changed: an avatar keeps its capture for as long as it is not in full in view (`keep` in `prepare_impostors`, with `debug.impostor_steady`), and while any avatar has nothing to show up to six are captured in a frame, not two. **Built and running; not measured.**

**The person's fifth sweep, on the build with that (`161656`: 79 avatars, 14 s moving, 1,026 frames, a session five minutes old and the club filling; "felt more stable").** Moving frame 12.5 ms median, 249 frames over 16 ms, render thread 8.3. Turned away from the crowd it had 68 to 71 avatars out of the list and 24 of them with a capture; turning back, 24 were drawn as their parts (worst frame 39 ms), and 17 the second time (44 ms). The 44 without a capture had been in full when they left: as a view empties the last few avatars in it are the nearest in it, so the camera turning away takes most of a crowd through the nearest eight on its way out, and an avatar in full gave its capture up. The same avatars leaving without one moved the list: every object was matched on 227 frames, 167 of them frames on which `impostor_cached` changed (76 with `ready_meshes` changing). Changed (`debug.impostor_steady`): an avatar keeps its capture for as long as it is in the scene, and one in full, in view with every part ready, is captured once a second (8 captures a second among some 200) so that it has one when it leaves. Dropping out of the nearest eight while in view it is its parts until captured as it is, as before (`Group::was_full`). **Built and running; a still capture facing 79 avatars (`162238`) shows 8 in full and 65 cached, 6.6 ms.**

**The person's sixth sweep, on the build with that (`162655`: 83 avatars, 14.8 s moving, 1,180 frames; the camera flew some 40 m through the crowd and back as well as turning).** Moving frame 11.1 ms median, 229 frames over 16 ms, render thread 7.8. `impostor_held` equals `impostor_away` all through (55 of 55, 67 of 67): every avatar out of view had its capture. A capture texture was made or destroyed on 6 frames (121 in `161656`); every object was matched on 155 frames, 13% (22%). The camera turning back to the crowd in place: 2 or 3 avatars as their parts (24), the worst frame 39 ms and that one an avatar rebuilt. **The camera coming back to it from the other side, 40 m from where it had last seen it: 28 avatars as their parts at once, since a capture taken from more than 60 degrees round an avatar is not shown; 13,000 instances in the list where there had been 6,000, the render thread 20 to 55 ms, frames of 23 to 59 ms for the 0.3 s it took to capture them six a frame.** And the matching: 125 of the 159 frames that matched every object were frames on which `impostor_cached` changed, with no avatar short of a capture. That is the nearest eight in view: as the view turns they are other avatars, each 300 parts into the list and out.

**Changed for those two (both need `debug.impostor_steady`):**

- `debug.impostor_defer` (`impostor_pending` counts them): an avatar that comes into view with no capture to show, none or one from the other side, and that can be captured (every part ready, not wanted as its parts), is left out of the list while it waits, 0.3 s at most, then drawn as its parts as before. It is first in line and six a frame are captured, so 28 wait five frames. One that was on screen the frame before is never left out (`Group::was_shown`). **What a person may notice: avatars at the edge of a fast turn appearing a few frames late.**
- `debug.impostor_settle`: while the camera turns faster than 0.5 rad/s or travels faster than 4 m/s (on any frame of the last 0.15 s) no avatar joins those in full; those that are stay so while in view until nearer ones join; one that has waited a second among the nearest joins anyway. When the camera slows, the nearest in view are in full that frame as before. **What a person may notice: during a fast turn a near avatar that has just come into view is an impostor until the camera slows.**

**Built and running; a still capture facing 72 avatars (`164044`: 8 in full, 60 cached, none pending, 5.7 ms) shows nothing broken.**

**The person's seventh sweep, on the build with both (`164616`: 86 avatars, 13.5 s moving, 1,156 frames; the camera flew 48 m through the crowd, turned right round and came back).** Moving frame 10.9 ms median, 128 frames over 16 ms (229 of 1,180 in `162655`, 249 of 1,026 in `161656`; other sweeps and a filling club, so an indication), render thread 7.7. Coming back to the crowd from its other side: `impostor_pending` up to 17 for five frames, `impostor_fallbacks` 3 at most, where `162655` had 28 as their parts. `impostor_full` fell to 1 or 2 while the camera moved fast and was 8 again within the half second after. Every object was matched on 171 frames (15%, as before): those frames go with `impostor_held` and `impostor_away` changing (102 of 175), so with avatars leaving and joining the few kept in the list near the camera as it travels, and with the full set changing when it slows. Not looked into further; the render thread is not what the slow frames wait for. The person has not said how it looked.

**The frames over 16 ms in it (130 against 1,208) are the application thread's:** `overlap_scene_ms` 11.4 against 2.5, of which the wait for the avatar thread 4.8 against 1.7; render thread 9.6 against 7.4. Two things:

- **Avatars rebuilt.** The seven worst frames (34 to 48 ms, at 4.8 to 5.4 s, as the camera reached the far side of the crowd and turned to it) each had 96 to 116 ms of `avatar_preparation_ms` and waited 20 to 29 ms for the avatar thread, with `ready_meshes` rising by 124 in that second: avatars that had become near taking a higher level of detail, their meshes arriving, each rebuilt inside its job. 69 of the 130 slow frames had an avatar rebuilt.
- **6.5 ms a frame with no timer.** `overlap_scene_ms` less the wait is the next frame's `WorldScene::update` and `publish_avatars`: 0.6 ms on most frames, over 6 ms on 132 (80 of the 130 slow ones). Those frames are the ones on which the texture visibility scan ran (118 frames, though `texture_visibility_ms` itself is 1.5 ms of it), `ready_meshes` changed (91) or the world worker had changes waiting (95); 11 had none of those. Timers added to say which: `overlap_world_ms` (the update), `world_apply_ms` (within it, taking the worker's changes and the pending ones) and `overlap_publish_ms` (the avatars' arrivals, departures and content). **Built and running.**

**Two sweeps with the timers (`170035` and `170059`: 83 avatars, 21,700 instances, 111 and 126 frames over 16 ms of 1,363 and 1,380).** On the slow frames the application thread's work beside the draw was longer than the draw on 85 and 109. By which part was most above its usual: the wait for the avatar thread 41 and 39, `overlap_publish_ms` 29 and 37, the render thread 21 and 15, `overlap_world_ms` 15 and 27. `world_apply_ms` is nothing (0.3 ms at the 99th percentile). What they are:

- **Every avatar's components looked up again after any change to the scene.** `WorldScene::publish_avatar_frame` keeps, for each avatar component, where its instance is in the scene, and trusted that only while the scene's one count of objects replaced or removed (`object_topology_`) stood still. A world prim taking another level of detail moves it, and the camera flying through a place has that on a third of its frames (386 and 425). Each time, the next publication looked all 20,000 components up again, two or three hash lookups each: on the avatar thread, where the poses are published ahead (`avatar_scene_ms` 4.8 ms the frame after a change against 1.2, over 3 ms on 256 and 286 frames, and `overlap_avatar_wait_ms` over 5 on 242 and 259), and again on the application thread when an avatar's content had changed in the same frame (`overlap_publish_ms` over 2 on 63 and 89 frames, 5.3 ms each at the median). **Changed:** each avatar counts its own components replaced or removed (`AvatarPublication::changes`, `WorldScene::avatar_changed`), and its components are looked up again only when that moved. A world object changing touches no avatar; an avatar rebuilt has its own 300 looked up, not all 20,000.
- **The texture visibility scan.** Four times a second `update_texture_visibility` builds the scan's input from every object with a texture (20,000) and every texture: `texture_visibility_ms` 6 to 9 ms on those frames (over 2 ms on 92 and 85 frames, 25 and 38 of them slow). Not changed.
- **Avatars rebuilt** (`avatar_preparation_ms` 1,177 and 743 ms in all, the worst frames of each sweep): not changed.

**After the change, `170700` (still camera, 85 avatars, the place still loading after the restart, so 4,062 ms of avatars rebuilt in 10 s and nothing to compare frames with):** `avatar_scene_ms` 0.87 ms the frame after a world change against 0.51 otherwise, 0.99 at the 90th percentile (5.5 before), over 3 ms on 3 frames of 1,195; `overlap_publish_ms` over 2 on 18. 

**The person's sweep on it (`171427`: 95 avatars, 23,000 instances, 13.1 s moving; "felt pretty smooth with still some dips").** The lookups are gone: `avatar_scene_ms` 1.25 ms the frame after a world change against 1.14 otherwise (4.8 against 1.2), over 3 ms on 14 frames (256, 286); `overlap_avatar_wait_ms` over 5 on 90 (242, 259) and 13.9 at most (33.8, 28.6); `overlap_publish_ms` over 2 on 32 (63, 89). Frames over 16 ms: 122 of 1,274 (111 and 126, with 83 avatars), worst 33 ms (49, 36), moving median 11.1. By which part was most above its usual: the render thread 57 (45 of those matched every object, 21 had more than three avatars as their parts), `overlap_world_ms` 31 (the texture scan), the avatar thread 20, the interface's layout 12.

**The hardest case the person can make: the camera deep in the club, then Escape, which brings it back to the avatar in half a second (50 m and a half turn; 1.0 to 1.5 s in `171427`).** 21 frames in that half second, 23.5 ms median, 33 at worst, the render thread 20 to 29 ms: `impostor_full` 0 (no avatar joins those in full while the camera moves), `impostor_pending` up to 27, and 20 to 23 avatars as their parts from the first frame, 10,000 instances where there had been 4,600, with 68 meshes arriving. Those 20 were not ones the wait covers. Two kinds, not told apart by the capture: avatars already on screen that the camera went round faster than six a frame are captured (a capture from more than 60 degrees round is not shown, and one that was on screen is never left out); and avatars that came into view with a part not ready, their meshes on the way at a higher level of detail for the nearer camera, whose capture was more than two seconds old because they had been out of view (the limit that keeps a part that never arrives from leaving a still picture).

**Changed for both (`prepare_impostors`):** while the camera moves fast, an avatar that was on screen the frame before and whose capture is from too far round keeps its card, turned to face the camera, until it is captured (with `debug.impostor_defer`); and the two seconds run from the avatar's coming into view (`Group::visible_since`), not from the capture. **What a person may notice: during a fast camera move, an avatar shown for a few frames as it looked from where the camera was.** Built and running; not seen with the camera moving.

**Changed for the texture scan (`WorldScene::update_texture_visibility`):** the input's textures are listed in one frame and its objects taken a millisecond at a time over the frames that follow, by id (`visibility_cursor_`), the scan starting when the last is in; the next begins 250 ms after this one began, as before. A still capture with the place loading (`172035`, 84 avatars): `texture_visibility_ms` 3.6 at most and over 2 ms on 29 frames of 1,220 (13.3 and 107 of 1,274 in `171427`), some 5,300 objects a frame. What is left of it is listing the textures and taking the results in.

**The person's sweep on that build (`172531`: 96 avatars, 21,700 instances, 14.9 s moving, the same Escape at 2.0 s).** Frames over 16 ms: 77 of 1,378 moving (119 of 1,174 in `171427`), 95th percentile 16.3 ms (18.6), moving median 10.5 (11.1), render thread 7.8. The half second of the Escape: 14.3 ms median and 23.8 at worst (23.5 and 33.2), `impostor_fallbacks` 8 at most (23), `impostor_pending` 17, render thread 11.5 median (20.3). Other sweeps of other crowds; an indication. The person has not said how the cards looked.

By which part was most above its usual on the 79 slow frames: the render thread 44 (28 of them matched every object, 7 had more than three avatars as their parts), `overlap_world_ms` 13, the avatar thread 9, the layout 5, `overlap_publish_ms` 4. The application thread's work was longer than the draw on 26 of them (60 of 122 in `171427`, 109 of 126 in `170059`). The two worst frames, 47 and 33 ms, were each one avatar rebuilt (`avatar_preparation_ms` 125 and 98, the wait 39 and 27).

**The texture scan in it:** the frame that began an input was 4 to 8 ms (listing 9,250 textures, then a millisecond of objects) and the frame that took a result in 2 to 5 ms (59 frames); `overlap_world_ms` over 4 on 67 frames, as before. **Changed:** both go a millisecond a frame from where the frame before stopped, like the objects (`visibility_listing_`, `visibility_result_`, one budget for all three in `update_texture_visibility`). A still capture with the place loading (`173010`, 94 avatars): `texture_visibility_ms` 1.8 ms at most and never over 2, `overlap_world_ms` 2.4 at most, `ready_textures` 959 to 1,566 in the 10 s, so textures still come. **The person's sweep on this build is owed.**

The frames over 16 ms in `162655` (230 against the other 967): `overlap_scene_ms` 10.4 against 2.7, `overlap_avatar_wait_ms` 5.3 against 2.1, render thread 11.4 against 7.3; an avatar rebuilt on 99, every object matched on 87. 1,833 ms of `avatar_preparation_ms` in the capture, `ready_meshes` changing on 208 frames: the club was filling and meshes arriving. `162715`, still, in the middle of the crowd after it (8 in full, 20 cached, 47 held): 9.8 ms, and it is the GPU's (`gpu_renderer_ms` 9.3, `shadow_0_triangles` 13.4 M against 3.4 M facing the crowd from outside it).

On the 255 frames over 16 ms in `161656` against the other 851: `overlap_scene_ms` 11.8 against 3.3, `overlap_avatar_wait_ms` 5.9 against 2.5, `avatar_finish_ms` 7.0 against 3.1, render thread 10.9 against 7.9; an avatar was rebuilt (`avatar_preparation_ms` over 1) on 99 of them and every object matched on 120. So about half of what the application thread spends on them is not the wait for the avatar thread; what it is has not been looked at (a thread sample during a sweep would say).

**The dips outside that in `160749` (156 of 656 moving frames over 16 ms)** are meshes arriving, as before: `overlap_scene_ms` 2.9 to 11.1, of which the wait for the avatar thread 1.9 to 4.6, `avatar_preparation_ms` 0.11 to 1.06, and `ready_meshes` changing on most of them. With the levels of detail held this is what is left of a first look round a crowd: each avatar's meshes arriving once, and its rebuild inside its job. **One avatar (two later) was drawn as its parts throughout this capture, the still frames included (`impostor_fallbacks` 1 on 623 of 867 frames): under the pointer, or with a part that never became ready; not established.**

### Not done

1. **Done 2026-11-23, gain not measured** ("A changed impostor kept until captured again", above): an impostor whose content changed kept on screen until it is captured again. Owed: a capture pair in a crowd as busy as the morning's.
1c. **The camera going round a crowd**: the person's sweep on the build with all seven switches, the first in a session and a later one, then each off in turn (`debug.impostor_steady`, `debug.mesh_event_matching`, `debug.avatar_lod_by_distance`, `debug.impostor_away_hidden`, `debug.avatar_lod_hold`, `debug.impostor_defer`, `debug.impostor_settle`). Then the list as avatars go between in full, near the camera and away (every object matched on 16% of moving frames, and those are most of the slow frames the render thread leads). Then the rebuild itself, which is what the worst dips that are left are: it runs inside the avatar's job and the frame waits (`overlap_avatar_wait_ms`, `overlap_scene_ms`), where it could be made beside the frame and swapped in. And the one avatar that stays in fallback. After that, by what the first capture showed: name tags laid out again every frame the camera moves; the nearest eight in view changing as the camera turns, each change 300 parts in or out of the list (a list whose avatar parts are its tail, matched apart from the rest, would confine it).
1b. **The frames on which the scene's list keeps its length and its identities move** (80 of 3,421 in a quiet crowd): the draw matches every object on each. What moves them is not known.
1a. **Retained avatar groups** are worth having only with a draw that does not visit every place (B1: dirty lists, compact per-place records, the TAA motion record by drawn object and not by place). A flag alone was tried and is a loss; see below.
2. Captures through the retained records, not one state set and one constant-buffer write a face (D1): 0.67 ms a frame for two.
3. The capture interval by distance, as Aurora's, which would halve the captures in this crowd: a change to how distant avatars move, so it wants a setting and a look.
4. The interface's draws: each has its own buffers and its own `setGraphicsState`, 0.7 to 1.6 ms of the render thread, the largest single thing on it at 8 in full.
5. The outfit thread ran at 98% of a core throughout, ten minutes into the session and again seven minutes after a restart, with jobs being destroyed and made (`OutfitJob::run`, `mesh::skin_depth`). Whether a rig that is rebuilt asks for its measurement again without end is not established.
6. A full-avatar limit by triangles or cost, not a count (D6).

## A mist shell around the camera (2026-12-03)

At Shadows (a monochrome parcel sky with a near-overcast volumetric deck) the person saw low frame rates and the clouds at about 3.3 ms in Feature Costs. Measured in their viewer at 3440×1369 (scene at 0.75), VSync off, camera held:

- **The clouds were the smaller part.** The march was 1.5 ms looking level and 2.5 ms pitched 25° up at High, against 0.45 and 0.72 ms at Medium. High marches every pixel of its target each frame with 96 steps and 6 toward the light, and on a deck of cover 0.92 nearly every step is lit (the veil gives every covered point a density floor), so no step is skipped and few rays end early. Detail 3 against 1 is worth about 0.2 ms.
- **Blended faces were 11 to 12 ms.** One world object 0.2 to 0.3 m from the camera covers the view: 36.4 M stored fragments at the level view, 44.9 M pitched, 119,000 pixels holding more than 32. Taken apart with temporary shader edits (hot reloaded, then removed), at 36.4 M: no append at all 9.2 ms (from 11.6, almost all of it the two resolves), no shading either 4.4 ms. Counting every fragment that reached the store shader: 80 M front faces and 80 M back faces a frame. The object is single-sided, so every back face was shaded up to its maps and then discarded, and 44 M of the front fragments were clear and lit in full before `oit_store` dropped them. Volumetric fog and reflection probes off changed nothing.
- **Changed.** Under `PRISM_OIT` (the lists' store and cover shaders only), `shade` in `scene.hlsl` discards a rejected back face before any map is read, as Second Life culls them, and discards a quad whose four fragments are all clear (alpha at most 1/1024, as `oit_store` drops) before the lighting. The quad test uses fine derivatives, which agree across a quad only when all four lanes do, so the derivatives after it stay sound; a `QuadReadAcross` version measured 10.45 ms against this one's 9.93 and adds a gradient warning per variant. Not while Show Transparent or the skin view draws clear faces. In `clouds.hlsl` the march's two samples straight above each lit step (`over`, `near`) take that step's cover (`cloud_shape`) instead of reading it again: it depends only on the position across the layer and the footprint, which they share.
- **Measured** with the world frozen (Freeze world stops the clouds, texture animations and the day), one camera pose, alternating: `20261203-011816` (both off) 12.22 ms blended, `011923` (blended on) 9.93, `012023` (both on) 9.49 blended and 1.92 cloud march against 2.27; stored fragments 40.39 M in all. Unfrozen, the clouds drift enough to move the march from 1.5 to 2.3 ms within minutes, which first made the cloud change look like a loss.
- **Tried and taken out:** one counter add per wave in `oit_store` (`WaveActiveCountBits`, `WavePrefixCountBits`): the same 36.40 M fragments and no change in time (11.58 against 11.83 ms), so the single counter was not the limit.
- **Changed, second step (C++ and shaders, rebuilt).** Back faces culled by the rasterizer: a blended face whose surface is legacy or PBR and not double-sided (what `reject_face` in `scene.hlsl` rejects) carries bit 5 in its draw record's `index_data.z`; with exact transparency on and a culled pipeline made, `GpuVisibility::build` is told to split (`sort.z`) and `visibility.hlsl` puts those faces in a third category in the main view only, which `draw_main` draws after the two-sided blended list with CullBack variants of the indirect store and cover pipelines (`Transparency::store_culled`, `cover_culled`, and their temporal ones). The rasterizer's facing is what `SV_IsFrontFace` reports, so the culled fragments are exactly the ones the shader discarded. What does change is the order fragments reach a pixel's list: the single-sided faces now arrive after all the two-sided ones, where all were one back-to-front run. The composite sorts and does not care; the temporal antialiasing resolve follows the most opaque of a list's first 16 layers, and took the first on a tie, so it now takes the nearer (`temporal_aa.hlsl`), as the old order gave. Which 16 layers it reads where a pixel holds more, and which fragments a full pool drops, still follow the new order. Probes, the planar reflection, shadows, the direct renderer and the CPU-built lists are unchanged (their faces keep the shader's discard). The far composite: `oit_store` sets a byte per pixel (`Transparency::far_flags`, R8_UINT, store UAV u3 in space 7) where it stores a fragment beyond the water, cleared before the fill where both sides share one (`debug.blended_once`), and `oit.hlsl` under `OIT_FAR` discards a pixel whose byte is clear before reading its list; where nothing lies beyond the water the composite has nothing to add there.
- **Measured** in a fresh session (rebuilt viewer, logged in again), world frozen, the same camera pose as above, VSync off, alternating with both switches off and on: off `20261203-014749` and `014822`, on `014734` and `014807`. Blended faces 10.34 and 10.31 ms off, 7.80 and 7.87 on; the far composite 0.629 against 0.006 ms (nested in the blended faces); the GPU frame 16.33 and 16.34 against 13.78 and 13.81 ms. The near composite stayed at 1.60 ms. Stored fragments matched exactly: the same minimum and maximum over each capture, 40,369,869 and 40,391,111. `capture_compare` lists only the two switches as differing. The flag write itself: with it hot-swapped out (`015005`, both off) blended faces were 10.40 ms, so it costs nothing measurable. Not controlled: with both off this session measured 10.3 ms where the first session measured 9.49 at the same pose and shaders (a new login, a later day position, the scene's frozen moment); and in `015005` the cloud march fell from 2.41 to 1.35 ms with the world frozen, for no reason found, so its frame total is not comparable.
- **Changed, third step: High clouds march one pixel of each 2 × 2 a frame, in turn**, as Low and Medium do (`cloud_quality_levels` in `renderer_clouds.cpp`); High keeps its 96 steps and 6 toward the light, so it now differs from Medium only in those. Softer while the camera turns, as Medium is. The agent switch `debug.cloud_high_quarter` set to false marches every pixel, as before. Measured at the person's pose in a rebuilt viewer, world frozen, VSync off, alternating: on `20261203-021252` and `021322`, off `021307` and `021339`. The march 1.014 and 1.013 ms against 2.284 and 2.284; the GPU frame 10.78 and 10.87 against 12.06 and 12.08 ms; nothing else moved by more than 0.05 ms on the GPU, and `capture_compare` lists only the switch as differing.
- **Changed, fourth step: deep lists shaded once per 2 × 2 (variable-rate shading, C++ and shaders, rebuilt).** The near composite (`oit.hlsl`, not under `OIT_FAR`) sets a byte per pixel (`Transparency::deep_flags`, R8_UINT, resolve UAV u1, cleared at the stage's start) where it walked 8 fragments or more and no one layer shows through by more than 0.35 (its alpha times what the layers in front let through): a mist of thin layers, not hair or glass, where one layer stands out. At the stage's end `oit_rate.hlsl` makes a tile of the shading rate image (`Transparency::rate`, the tile size the hardware reports, 16 here) 2 × 2 where at least half its pixels had the flag, else 1 × 1. The next frame's store pass draws into framebuffers with that image attached (`coarse_framebuffer`, `coarse_temporal_framebuffer`) with the image combiner on Override; the cover pass stays per pixel, as its depth must. Under a coarse rate `oit_store` is run once per 2 × 2 with `SV_Coverage` (after the early depth test) naming the block's pixels that pass, and stores the one shaded colour as a node in each of those pixels' lists, so the lists hold the same fragments as before and the composite is unchanged. The rates lag a frame. A surface's alpha is read at the block's centre, so a texture's holes are a block coarser in those tiles (stored fragments 38.65 M to 38.93 M). Without a shading rate image in the hardware nothing is made and nothing changes; the agent switch `debug.blend_coarse` set to false shades every pixel as before. **The first build was 2× slower, not faster** (GPU 14.9 ms on against 29.5 off, every OIT pass doubled): the store's counter add of a variable count (`countbits(mask)`) is no longer one the driver folds into one atomic per wave, so every lane contended for the counter and neighbouring pixels' nodes scattered through the pool, which slowed the composite and the temporal resolve too. `oit_store` now sums the wave's counts itself (`WaveActiveSum`, one `InterlockedAdd` from the first lane, `WavePrefixSum` for each lane's start). The constant add before needed no such help, which is why the earlier per-wave try changed nothing.
- **Measured** at the person's pose in a rebuilt viewer, world frozen, VSync off, alternating: off `20261203-024750` and `024938`, on `024808` and `024957`. Blended faces 7.09 and 7.14 ms off, 5.07 and 4.92 on; the near composite 1.53 against 1.45 (the flag write included; the rate pass is in the blended faces only); the GPU frame 10.53 and 10.81 against 8.84 and 8.39 ms; the frame interval 10.84 to 8.48 ms in the second pair, which is the 118-a-second ceiling seen before, so the frame cannot show more here. `capture_compare` lists only the switch and two blended-face classification counts (104 against 102) as differing. Pictures on and off with the world frozen (`build/agent/pictures/20261203-025045`, `025048`, and `025054` off again for the noise of the antialiasing's jitter): 19 of 4,494 32-pixel tiles differ by a mean over 2 levels on against off, 15 off against off; the largest are bare branches in front of the mist, and they look the same at 2× zoom. Not looked at: hair or a soft-edged texture inside a deep tile while moving, where the one-frame lag and the coarser alpha would show if anywhere.
- **Next, by estimate:** 16-byte list nodes (0.2 to 0.4 ms; since replaced by fixed layers, "Willows at ChicLand" below). For the clouds: baking the cover around the eye once a frame (35 to 50% of the march, a rewrite).

## Willows at ChicLand: layers per pixel, nearest first (2026-12-03)

After the coarse shading above, the person saw their avatar's hair vanish at some angles, and found a skybox at ChicLand with willow trees at 29 a second. Spot `chicland-transparency`, 3440×1369 at 0.75 (2580×1027 scene), VSync off, camera held, one avatar (theirs).

- **Measured first** (`20261203-054536`): GPU 33.3 ms, blended faces 27.6, their composite 12.8; 109 M fragments offered a frame against a pool of 42.4 M (16 a pixel, the most it grew to), 67 M dropped. Coarse shading off: 38.9 ms (`054626`).
- **The hair was the pool, not the coarse shading.** GPU visibility sorted the main view's blended draws farthest first (`depthKey`, right for sorted blending), so the one global pool filled with the far willows and the nearest fragments, drawn last, found it full. Drawing nearest first alone (a prototype, `055444`, 26.5 ms) only moved the loss: the far willows and the sky behind them went instead.
- **Changed (C++ and shaders, rebuilt).**
  1. *Fixed layers per pixel.* The pool is layers × pixels nodes of 20 bytes (`OitNode` in `oit.hlsli`: colour as four halves, depth, id with glow, motion; no next pointer), laid out layer by layer (`oit_node`: layer × pixels + y × width + x). The heads texture now counts the fragments that reached each pixel (`InterlockedAdd`), and the first `layers` of them are stored. The composite, the temporal antialiasing resolve and the depth of field read the slots directly; nothing is chased. Layers lie between a floor (4, or 32 M ÷ pixels if fewer) and a ceiling (16, or 96 M ÷ pixels if fewer), grow by 4 when more than 1 pixel in 1,000 had every layer taken and shrink by 4 after 600 frames with fewer than 1 in 4,000 within 4 of the limit, judging only frames drawn with the current count (`Transparency::recorded`, `transparency_pool`). 16 layers at 2580×1027 are 850 MB (895 MB with the per-pixel textures); 4 are 212 MB.
  2. *Nearest object first.* `GpuVisibility::build` takes `nearest_first` (`sort.w`) for the main view with exact transparency, and `visibility.hlsl` inverts the blended faces' primary key, so the layers keep the nearest objects.
  3. *The tail.* A fragment with no layer (all once the layers are taken, and faint ones, alpha under 1/64, once half are) adds its cover as optical depth (`oit_cover`, 1/4096ths of a halving) to a per-pixel R32_UINT (`Transparency::tail`; store u4 in space 7, resolve t3). Stored fragments add theirs too, so it holds the pixel's whole near-side cover. The composite takes the stored layers' cover away and puts the rest behind the layers, coloured by their alpha-weighted average; tail adds stop once 1/256 shows through. Without it and the faint rule (`060452`, 13.2 ms) the canopy looked thin: the layers filled with the near-clear backgrounds of the strands' textures, and a debug view showed full pixels letting more than a tenth through.
  4. *Leaving before lighting* (`oit_route` in `scene.hlsl`). A fragment whose every pixel has all its layers taken and 1/256 showing through leaves before any map is read. Otherwise only the base map's alpha is read (`oit_alpha`), and a fragment that would only add to the tail leaves with its cover added. Both tests hold for a whole quad or none (`quad_all`, quad reads), so lanes that go on to be lit keep sound derivatives; a lane that would have left is stored or put in the tail by `oit_store` after it is lit.
- **Measured at the spot** (one row per change, the last three in one session):

  | Capture | State | GPU | Blended faces | Composite |
  |---|---|---|---|---|
  | `054536` | before | 33.3 | 27.6 | 12.8 |
  | `055444` | nearest first, global pool | 26.5 | 20.5 | 13.0 |
  | `060452` | layers, no tail (looks wrong) | 13.2 | 7.34 | 0.78 |
  | `061147` | tail, leaving per lane | 16.69 | 10.66 | 0.63 |
  | `061949` | leaving per quad | 15.72 | 10.04 | 0.65 |
  | `062216` | stored cover counted, so hidden fires | 15.53 | 9.94 | 0.66 |

  Not controlled: opaque moved 2.37 to 1.87 ms between `061147` and `061949` with nothing changed there; a fresh session at the same pose measured 16.36 (`062810`).
- **Where the rest goes** (temporary shader edits, removed). Every blended fragment discarded at once: blended faces 2.74 ms (`062309`; rasterizing 133 M fragments and the cover pass). No lighting (a constant colour with the real alpha): 6.94 against 10.41 (`062915` against `062810`), so lighting the ~15 M stored fragments is about 3.5 ms and leaving, the alpha read and storing about 4.2. Coarse shading off: GPU 19.7 against about 16 ms (`063507`). Of 729 k pixels with every layer taken, 529 k end the frame hidden (counted with a temporary composite edit, `063330`).
- **Shadows' mist on the new layers** (the person's earlier pose): blended faces 4.92 to 5.12 ms, the near composite 1.45 to 0.81 (`024957` to `063659`). The GPU frame was 8.39 against 10.63, but the pitch differed (−10.6° against 4.1°), four avatars against one, and the scene was still loading: the cloud march +0.54 ms and particles +0.35. The mist looked right.
- **The hair** was looked at from behind, from below with the canopy behind it, and in profile: whole each time.
- **Fine derivatives froze the GPU.** `quad_all` written with `ddx_fine`/`ddy_fine`, first after a short-circuit `&&` and then taken unconditionally, slowed a running viewer to a frame every 87 s, twice, once long enough for the region to drop the session; a thread sample showed the render thread waiting on the GPU. The quad-read version has run since without trouble. Why is not known: the clear-quad test in `shade` uses the same derivatives and has not done it.
- **Hot reload:** once a variant that discards every fragment was swapped in, every later variant, the real shader included, was refused ("Failed to create a graphics pipeline state object") until a restart. Experiments behind a test the compiler cannot fold (`debugView.y>=0`) keep every resource in use and reloaded fine.
- **Not done.** The temporal antialiasing resolve, depth of field, particles and nameplates read only the stored layers, not the tail. The direct comparison renderer's CPU-built lists are still farthest first. Lighting behind thick cover was tried and gained nothing (next section). Not tried: reading the routing alpha with the trilinear sampler (`causticSampler`) instead of the 16× anisotropic one.

## Lighting behind cover, and the water's sliver (2026-12-03)

The first and fourth items of the list after the willows. Same machine, 3440×1369 at 0.75, VSync off, camera held.

### Water: a minimum share of the view

- **Changed (C++, built).** The planar reflection was gated on 1/8192 of the view's pixels being water (`water_query_data_`). It now also needs `WaterSettings::planar_minimum` percent, 2 by default (Settings → Graphics → Water → Planar reflection min. water %, 0 to 10; `graphics.water.planar_minimum`; capture metadata `water_planar_minimum`). Water already reflecting keeps it down to three quarters of that, not half as before, so 2% means a strip under 1.5% stops. The cause was Kona Beach (`20261129-204750`): 1.46% of the view water, and the reflection 2.17 ms.
- **Measured at `mirromere-stress`**, pitched up to 12° so the water was 118 k pixels (4.5%), minimum 2 against 10, alternating: GPU 14.18 / 14.12 against 13.16 / 13.26 ms (`20261203-071758`, `071809` against `071804`, `071815`). At 10 the reflection's pass stopped three frames into the capture (the readback lag) and `water_showing` read 0. At 5° pitch the water was 9.1% and the reflection stayed, as it was already in (`071726` to `071743`). Not controlled: the 2 and 10 runs differ in one setting only; the band was half then and is three quarters now (built, not captured).

### Lighting fragments behind thick cover: nothing to catch

- **Tried and taken out.** The near composite wrote, per pixel, the depth of the first layer less than 1/64 of which showed (an R32_FLOAT kept between frames); the next fill lit a fragment behind it in every pixel it covered (3% + 5 cm margin, whole quads) with the sky and the unshadowed sun only. At `chicland-transparency` on against off: GPU 14.78 / 15.08 against 14.75 / 14.69 ms (`072121` to `072138`): nothing.
- **Why** (temporary shader edits keyed to the held camera's height, removed): discarding the fragments the test picked removed none of the 133.8 M offered (`072407`); with a 1 cm margin none either, per quad or per lane (`072749`, `072911`). About 9 M fragments fall in pixels that have a cut (`072616`), but every lit one is in front of it. What lies behind thick cover is already gone before lighting: the depth pass takes what is behind the opaque texels of blended faces, and `oit_hidden` what is behind a pixel with every layer taken and its tail full. The stored layers are what is left, and less than 1/64 of a pixel shows only at its last one. Cutting at 1/8 instead: 15.67 / 15.10 against 15.51 / 14.92 (`073054` to `073107`).
- **What lighting the stored layers costs:** every stored fragment lit by the cheap path: GPU 13.69 / 13.20 against 15.23 / 15.87 ms (`072402`, `072416` against `072358`, `072411`), so about 2 ms of the 15.
- **Faint fragments instead** (alpha from the base map under a threshold, whole quads): under 1/8, 15.12 / 15.22 ms; under 1/4, 14.91 / 14.97; against 15.51 / 15.61 (`073237` to `073259`). With the world frozen, pictures at 1/4 differ from the normal one by what a 3 cm camera move makes (mean absolute difference 8.5 in the canopy, 2 to 3 on the shop windows, 9.8 on the avatar, both ways), with the same mean colour. **Not in the tree:** the cheap path has no shadow, local lights, specular or reflections, so faint glass would lose its reflection and hair tips in shade would be lit by the sun, neither of which this spot shows. If it is wanted: legacy materials without environment shine only, and the sun's shadow kept.

## UI layout: one change laid out every window (2026-12-20)

Reported: serious frame stutters with a direct message window open, gone when it is closed. The person's capture `20261220-230747-964-29492-0` (373 frames in 6.2 s, 3440x1417 at 0.5, DLSS, frame generation 2x, VSync off, logged in) and three samples of that viewer's main thread with `tools/sample_threads.py`.

### What the capture says

| | median | p90 | p99 | max |
|---|---|---|---|---|
| `ui_context_ms` | 2.24 | 2.60 | 41.4 | 59.7 |
| `ui_session_ms` | 0.36 | 0.54 | 0.76 | 1.49 |
| `ui_record_ms` | 0.55 | 0.71 | 1.47 | 1.89 |
| `gpu_ui_ms` | 0.08 | 0.14 | 0.22 | 0.43 |

25 of the 373 frames had `ui_context_ms` between 37.7 and 42.5 ms (one of 59.7, two of 23.9), 1 to 35 frames apart: four a second. Drawing the interface is not the cost (274 draws, 0.55 ms to record, 0.08 ms on the GPU). The cost is layout, and between layouts a steady 2.2 ms a frame.

### Why a layout cost 38 ms

Two things multiply.

**One document, one layout.** Every window is a template inside `ui/hud.rml`, and RmlUi 6.3 formats a whole document when anything in it is dirty (`ElementDocument::UpdateLayout`). So new text anywhere laid out every open window. The top bar's frame rate is one such change, twice a second (`Ui::record_frame`); what else dirtied the document in the capture was not looked for.

**Nested flex boxes.** In the sample, layout was 14.3% of the main thread and all of it one path: `ElementText::GenerateLine` under four nested `FlexFormattingContext::Format`, under the DM window. RmlUi formats a flex item of automatic size once to measure it and again to place it (`FlexFormattingContext.cpp`: the flex base size, the hypothetical cross size, the final format), and a scroll container twice when its scrollbar appears. The DM window was a column (`prism-window`) holding a column (`.window-content`) holding a column that scrolls (`.dm-history`) holding rows (`.dm-row`) holding the bubble: by that reading about 30 formats of every bubble's text for one layout (read from the source, not counted).

### What changed

**Layout reuse, in RmlUi** (`third_party/rmlui/layout-reuse.patch`, described in `third_party/rmlui/README.md`, applied by `prism_apply_patch` in `CMakeLists.txt`). An absolutely positioned element is not formatted again while nothing inside it has dirtied the layout and its containing block has kept its size. Every `prism-window`, nameplate, hover text and menu is such an element, so a change in one window lays out that window and the HUD's own boxes, and a change in the HUD lays out no window. Old viewer: not a reference here, its interface is not RmlUi. Dev action `layout_reuse` (agent control `dev_run`) turns it off and on; `metrics` reports `ui.layout_reuse`, `ui.layouts_formatted`, `ui.layouts_reused`.

**The DM window's styles** (`ui/direct-message.rcss`). The window has a height, so `.window-content` and `.dm-history` take `flex-basis: 0` (nothing to measure, they grow into the space), and the history is a block, which formats each row once for each scrollbar pass. By the same reading: 6 formats of a bubble's text where there were about 30. The rule's top margin went from 4 to 12dp, since block margins collapse where flex margins add.

**Three searches on every frame with a DM window open**, found in the third sample (`Rml::ElementUtilities::GetElementById` 7.0% of the main thread, `chat_selection::paint` 4.0%):
- `dm_control` found a window's controls by id. RmlUi's search is breadth first and queued every row of the conversation before reaching a control that follows the history. Kept for each window now.
- `Ui::sync_top_menus` asked `kept_element(const char*)`, which keeps by the pointer, with a temporary string's pointer: a miss and a search of the whole document for each top menu on every frame (2.7%). It asks by name now.
- A click in a history leaves a selection anchor, and from then on the selection's boxes were placed again on every frame (a search for every bubble, a key string for each). They are placed after a layout of the window (`UiWindow::LayoutSerial`) and when the selection changes.

**A new bubble's first layout** (`UiChatBubble::OnUpdate`, `src/ui_elements.cpp`). A bubble gives itself a width from its text, and could not on the frame it was made: its properties are computed after `OnUpdate`, so it had no font to measure with. Without a width its row laid it out one character a line. Logged where the history folds (`Ui::fold_direct_history`), with the sample conversation: opening it, the 60 rows kept in layout were 477,054 px tall (12,782 px after the change); a new line of 408 characters made 9 rows 9,891 px tall (1,832 px after). The history then scrolled to the end of that, every other row was more than three views away and was folded, the next layout held one row and so brought 40 back, and the one after folded about 35 of them again: four layouts for a message, one of them of 40 rows, and one frame that showed the new message alone. Now a bubble with no font computes its own properties in `OnUpdate` (`Element::UpdateProperties`), so its width is in its first layout: one layout for a message, one or two rows folded, none brought back. Whether the first layout was this tall before the history became a block was not established (the row's own layout did not change, so probably).

Also new: dev action `dm_sample` opens a conversation of 300 lines without a login, and adds a line each later run.

### Measured

**The style change, live.** The person's viewer reloaded the interface when the style file was saved (the old executable, stock RmlUi). Layout's share of the main thread, sampled for 8 s each time: 14.3% before, 3.8% after. Not controlled: the second sample was 25 minutes later and the main thread was 3.4 times busier (34% of a core against 10%), so the scene or the frame rate had changed; layouts come from events, not frames, so the comparison holds only if those events came as often.

**Layout reuse, offline.** A test copy of the build (`build\release\AgentTest`), `--test-scene shadows`, 3440x1417, not in the foreground (so 15 frames a second), Settings open, `dm_sample`'s conversation open. The same steps recorded with reuse off (`20261220-233826-928-8912-0`) and on (`20261220-233832-928-8912-0`): `ui_context_ms` on the frames where a top menu opened or closed was 2.8 to 3.8 ms off and 1.6 to 2.2 ms on, against 1.0 ms on a frame with no layout. By then `metrics` had counted 150 elements formatted and 162 left as they were. Offline the windows are cheap to lay out (about 2 ms for all of them), so this shows the mechanism and not the gain: the 38 ms case needs the person's viewer with a real conversation, which has not been run on the new build.

**Reuse against a full layout.** One state (Settings and the sample conversation open, after two changes of Settings page, a new line and menus opened and closed), one picture with reuse on and one after turning it off and forcing a layout: in the DM window, the top bar and the dock no pixel differed by more than 8 of 255; in Settings 11 did and none by more than 32. After changes of the viewport (3440x1417, 1920x1080, 1600x900) both windows were laid out again and Settings was moved back into view.

The three searches and the bubble's first layout: no capture after the change (the bubble's numbers above are from a log line since removed).

### Not done

- **The walk over hidden elements.** `Rml::Context::Update` visits every element on every frame (`Element::Update`: 5.8% of the main thread in the first sample, 17.4% in the third, when the thread was busier). The HUD document holds 4,575 elements before anything is filled in (Settings 1,191, Build 722, About land 415, Inventory 307), nearly all of them inside closed windows, and a long conversation adds a few thousand, most of them in folded rows. Skipping the children of an element with `display: none` would remove most of it, but RmlUi resolves a select box's selection in that walk (`WidgetDropDown::OnUpdate`), so a hidden select whose options change would report no value until shown: it needs either a check of every select Prism reads while its window is closed, or the skip made opt-in for each subtree.
- **Rows in normal flow.** Reuse covers absolutely positioned elements. A new message still formats every unfolded row of its conversation. Reusing in-flow boxes needs the result of several formats of one element kept at once (the measuring passes and the scrollbar pass each use a different width).
- **`UiChatBubble::OnUpdate`** gathers each bubble's text on every frame to see whether it changed (1.4% in the third sample).
- **The top bar's frame rate** still dirties the layout twice a second; with reuse it lays out the HUD's own boxes only. `live_text` would avoid that as well.

### Rules for interface styles

- A list that can grow is a block (`display: block`), not a flex column: a flex item of automatic size is formatted twice.
- A flex item that fills a parent of known size takes `flex: 1 1 0`, not `1 1 auto`.
- Keep text out of flex boxes nested more than two deep, or give the boxes between them sizes.
- A window whose content changes often should not hold a second, expensive thing: each window is laid out whole.

## Capturing

F4 in the viewer, or Settings → Graphics → Performance. Captures land in `build/performance/<timestamp>/` with `frames.csv`, `summary.json`, `manifest.json`. Use VSync off, stand still, and wait for streaming to settle. Field meanings and nesting rules are in `doc/performance/captures.md`; nested timers must not be added to their parents.

Saved spots (`tools/spots/`, `spot_go` with `settle`):

| Spot | Region | What it loads |
|---|---|---|
| `chicland-transparency` | ChicLand | Willow canopy in a skybox: the worst blended foliage found (GPU 33 ms before the layers, 15 after). One avatar. |
| `mirromere-stress` | Mirromere | Saved 2026-12-03 by the person. Everything at once: GPU 13.74 ms (`20261203-065935`): opaque 5.02, blended 3.19 + composite 0.40, sun shadows 1.33, water reflection 1.22 with 12% of the view water; 11,600 instances, 10 avatars, 12.5 M blended fragments. |
| `mirromere-view` | Mirromere | A stream between grass and trees; GPU-bound forest. |
| `shadows-monochrome` | Shadows | A mist shell around the camera. |
| `venue-2` | Kona Beach | A beach club, 86 avatars; a pool's sliver of water. |
| `away-20261129`, `christmas-expo`, `christmas-expo-crowd` | Christmas Expo | Crowds, 73 avatars at the first. |
| `cuddle-cove-crowd`, `mystic-crowd`, `sanctuary-crowd` | Cuddle Cove, Mystic Harbor, Sanctuary | Crowds. |
| `warehouse21-boards` | Mystic Harbor | |
