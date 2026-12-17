# Frame generation

A prototype, added 2026-12-01. **Settings → Graphics → Resolution → Frame generation** (`graphics.frame_generation`, `--frame-generation`) has AMD's FSR frame generation show a generated frame between each two the viewer draws. NVIDIA DLSS frame generation can take its place (**Generator**, [DLSS](dlss.md#frame-generation)). It needs temporal antialiasing or resolution scaling, since it reads what they leave, and it is off on any frame without the interface or the lit scene (the loading screen, frames drawn while logged out).

## Where it comes from

AMD FSR SDK v2.4.0 (`third_party/fidelityfx`): the DX12 API headers, `amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_framegeneration_dx12.dll`, signed by AMD. The build copies both DLLs beside `prism.exe`; `src/frame_generation.cpp` loads the loader by its full path at run time and takes its five entry points, so a viewer without them presents as before. All of these files are MIT-licensed (`third_party/fidelityfx/docs/license.md`, `third_party/licenses/AMD-FidelityFX-MIT.txt`).

The library picks the version for the GPU. On AMD RX 9000 cards that is FSR Frame Generation 4 (a learned model) with driver-assisted pacing; on everything else, NVIDIA included, FSR 3.1 frame generation with its own pacing. The log says which (`Frame generation: on, frame generation ..., swap chain ...`).

## How it fits

- **Swap chain.** With the setting on, the window's swap chain is AMD's (`Renderer::make_swapchain`), which implements `IDXGISwapChain4`: the renderer draws into its back buffers and presents through it as before. Turning the setting on or off releases every target and makes the swap chain again, as a resize does. AMD's generation context is made for one window size, so a resize remakes it.
- **What it reads.** After tone mapping, before the build handles, selection outline and HUD objects are drawn over the scene, the scene is copied (`hudless`). Where the back buffer differs from it, AMD's library takes the pixel for interface and does not warp it; HUD objects and handles are kept steady that way, as is the interface itself. `shaders/frame_generation.hlsl` writes the motion (RG16F, the scene's size, in the scene's UV, without the jitter) and depth (R32F) AMD's library takes. The motion is the temporal antialiasing's, except that the sky, which writes none, is given the camera's turn as the resolve reprojects it.
- **Each frame.** Before the frame's command list closes, the library is configured (frame number, the copy) and its preparation recorded into that list from the motion, depth, jitter, the camera and the frame interval; a jump the antialiasing drops its history for resets it. Present then records the generated frame on the same queue (`allowAsyncWorkloads` off) and AMD's threads pace the two.

## Not done

- Particles write no motion: in a generated frame they move with what is behind them.
- Texture animation and scrolling textures carry no motion of their own; AMD's optical flow is all that follows them.
- Nameplates and hover text are interface, so they hold still in the generated frame while the avatar under them moves.
- Captures count drawn frames only (`frame_generation` in [captures](performance/captures.md)).
- Checked offline only (2026-12-01, `--world-replay fixtures/m3.events --taa --frame-generation`, RTX 5090, 1280×720 in a window, VSync off): AMD's library chose frame generation 3.1.6 and swap chain 3.1.7; drawn frames went from 8.47 ms (118 a second, the rate this display holds) to a steady 16.95 ms (p99 17.1), so about 118 a second still reach the screen, half of them generated. Turning it off and on while running, a resize to 1600×900, resolution scaling at 50% and closing the viewer all went through. Not yet looked at by a person, not measured in a busy place, and not run under the D3D12 debug layer. In particular, the back buffers are written through sRGB views; DXGI's own allow that, AMD's are unchecked.
- AMD's swap chain holds the drawn rate to half what the display shows: where the viewer already reaches the display's rate, frame generation halves the frames drawn and adds latency for no smoothness. It pays only where the drawn rate is below the display's.
- A slow state with VSync on, cause unknown (2026-12-01, the first look by a person, RTX 5090, 120 Hz, 3440×1369, a skybox that draws at 119 a second without frame generation): 28 drawn a second (36 ms, p99 44). The GPU took 10 ms and the CPU 4, but Present waited 25 ms and AMD's presenter thread spun a whole core. Turned off and on again from the agent pipe, with the viewer behind other windows, it held 16.9 ms (59 drawn, about 118 shown) with VSync on or off, with or without a cap of 60, through two 400 ms hitches and a resize. Not yet seen with the viewer in front, where G-Sync and direct flip apply: an F4 capture there is owed.

The agent switch `debug.frame_generation_output` off shows AMD's debug view in place of the generated frames.

## Manual only

Decided 2026-12-01: frame generation stays a checkbox, with no automatic switching. AMD's library makes one frame per drawn frame and its swap chain holds the drawn rate to half the display's, so only below half the refresh rate (60 on 120 Hz, 120 on 240 Hz) does it add frames without costing drawn ones; above that it trades drawn frames for generated ones, which a person may still want on a display of 200 Hz or more. An automatic mode would keep AMD's swap chain in place and switch generation per frame (`enableFrameGeneration`): on below half the refresh rate, off once the frame's CPU and GPU time show room (the drawn rate cannot, being held at half), with seconds between switches. Each switch shows once: half a drawn frame of slowed motion going on, the same skipped going off.
