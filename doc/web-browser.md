# Embedded web browser

Research note, 2026-11-15. No code exists yet. This note covers how the previous viewer did it, which embedding options exist, and how a browser would draw inside Prism's RmlUi interface and on prim faces.

## Short answer

Yes, it can be drawn on the UI. Every SL viewer runs Chromium "windowless" through CEF (Chromium Embedded Framework). Windowless means Chromium never owns a window and hands every frame to the host. CEF can deliver each frame as a D3D11 shared GPU texture, which D3D12 can open directly. Prism can then show that texture in an RmlUi element or on a prim face like any other texture. Windows z-order, glass blur, clipping and scaling all still work, because the page is just a texture to our renderer.

Recommendation: use **CEF directly** (not Dullahan), with the **shared-texture output**. Run the CEF browser process **inside prism.exe** on its own threads, with a small `prism_web.exe` for Chromium's sub-processes. Drive its frames from our render loop.

## How BoxxyViewer did it

This is the stock Linden design, unchanged in shape since the LLQtWebKit days:

- **Separate host process.** `SLPlugin.exe` loads `media_plugin_cef.dll` (`indra/media_plugins/cef/media_plugin_cef.cpp`). The viewer talks to it through `llplugin`, which uses a loopback socket for messages (`LLPluginMessage`, LLSD-style key/values) and named shared memory for pixels (`llpluginsharedmemory.cpp`). One SLPlugin runs per media instance.
- **Dullahan.** The plugin does not call CEF itself. It uses Dullahan, Linden's wrapper around CEF (`indra/cmake/CEFPlugin.cmake`, package `dullahan 1.26.0`, CEF 139.0.40, Chromium 139.0.7258.139). `dullahan_host.exe` is the CEF sub-process.
- **CPU pixels, full copies.** Dullahan uses CEF's software `OnPaint`, which hands over a BGRA buffer. `onPageChangedCallback` `memcpy`s the whole page into shared memory and marks the whole rect dirty, even when CEF reports a small dirty region. The viewer then uploads the full image to a GL texture with `setSubImage`, on a media worker thread when `RenderGLMultiThreadedMedia` is on (`llviewermedia.cpp`, `doMediaTexUpdate`). The settings are `flip_pixels_y = true`, `frame_rate = 120` and `background_color` white.
- **Input** goes over the message pipe as mouse events plus raw Win32 `WM_KEY*`/`WM_CHAR` (`nativeKeyboardEventWin`).
- **Audio** goes out through Chromium's own output (`force_wave_audio`). Volume is controlled by a "volume catcher" that hooks waveOut in the plugin process. Nothing is positional.
- **Other callbacks** are forwarded as messages: title, status text, cursor, tooltip, file dialogs, downloads, JS dialogs, auth, custom `secondlife://` URLs, cookies, proxy.
- **Video** for parcel media streams is a separate `media_plugin_libvlc` (VLC) plugin, not the browser.

**Measured limits** (`E:\BoxxyViewer\doc\performance\browser-scroll-cadence-2026-10-15.md`): Chromium painted about 120 times/s, but the viewer received only about 89 distinct frames/s. About a third of the gaps spanned 2 to 3 viewer frames, which made scrolling visibly uneven. The cause was the plugin servicing loop, which ran on Windows timer granularity, plus copies through two processes. The design itself is the bottleneck: CPU readback inside Chromium, then shared memory, then a CPU upload.

**Footprint:** the old `llplugin/` folder is 488 MB with VLC. `libcef.dll` alone is 233 MB, and `resources.pak` plus `icudtl.dat`, locales, SwiftShader and ANGLE make up most of the rest.

## Where SL needs a browser

- **UI pages**: Search, Destination Guide, Marketplace, profile web tab, help, login splash page, ToS and critical-message dialogs, and the "Web content" floater opened by `llLoadURL` and chat links.
- **Media on a prim (MOAP)**: a web page textured onto a prim face, interactive when clicked in-world. `has_media` already exists in `texture_entry.cpp`. The media URL itself comes from the `ObjectMedia` capability, which Prism does not fetch yet.
- **Parcel media**: usually a video URL. Today's sites play fine in Chromium, but raw RTSP/MMS streams needed VLC before. This is a separate decision, and most parcel media today is either a web page or a stream Chromium can play.

## Options

| Option | Into our D3D12 UI? | Notes |
| --- | --- | --- |
| **CEF, shared texture** | Yes, GPU to GPU | Windowless + `shared_texture_enabled`. `OnAcceleratedPaint` gives a D3D11 texture handle. BSD licensed, prebuilt binaries available. Recommended. |
| CEF, `OnPaint` (what Dullahan uses) | Yes, via CPU upload | Simple and robust. Costs a GPU→CPU readback in Chromium and a full upload per frame (a 1920×1080 page is 8 MB per frame). Good fallback when shared textures fail. |
| Dullahan | Yes, CPU only | Saves little over CEF directly. It hides the accelerated path and is tied to Linden's packaging. |
| WebView2 (Edge) | No, not cleanly | No offscreen rendering API. It composites through DirectComposition above our swap chain, so our UI windows can't draw over it and glass can't blur it. Capture workarounds (Windows Graphics Capture) add a frame of latency and aren't a supported API. Small install, since it uses the system Edge runtime, but the wrong shape for us. |
| Ultralight / other WebKit-based | Yes | Small and GPU-friendly, but not Chromium. Video, WebGL and site compatibility (Marketplace, YouTube) are not good enough for SL use. |

## Proposed design for Prism

### Process and threading

- CEF always runs Chromium's renderer, GPU and network work in sub-processes, so page crashes are already isolated. The SLPlugin layer on top of that mostly duplicates this, and costs a copy and a pacing hop.
- Run the CEF browser process **in prism.exe** with `multi_threaded_message_loop = true` (Windows only, which suits us). CEF then owns its own UI thread and never touches our main thread or render thread. `browser_subprocess_path` points at a tiny `prism_web.exe` (a `CefExecuteProcess` stub), so prism.exe never re-launches itself.
- **Initialize lazily**, the first time a page is opened, so startup and memory are untouched for anyone who never uses it.
- **Cost of in-process:** about 233 MB of DLL mapped into our address space, and a crash in CEF's browser-process code takes the viewer down. If that turns out to be a problem, the same design moves into an out-of-process host. The shared texture handle can be `DuplicateHandle`d into prism.exe, so the GPU path survives the move.

### Getting frames onto the GPU

1. Create each browser with `SetAsWindowless(nullptr)` and `shared_texture_enabled = true`.
2. In `OnAcceleratedPaint`, open the handle on our D3D12 device (`ID3D12Device::OpenSharedHandle`, wrapped as an nvrhi texture with `createHandleForNativeTexture`). Then `CopyResource` it into a texture we own. CEF reuses its textures from a pool, so we copy rather than hold them. This is a GPU-to-GPU copy, about 8 MB for 1080p, a few microseconds of GPU time.
3. **Synchronization** is the open question. BGRA shared textures carry no keyed mutex. Chromium signals completion before the callback, but whether a D3D12 queue sees the finished write without a shared fence needs checking in a spike, under the validation preset too.
4. **Fallback:** if opening the handle fails (driver, remote desktop, a GPU-blocklisted machine running CEF with `--disable-gpu`), switch that browser to `OnPaint` and upload only the reported dirty rects.
5. **Pacing:** set `external_begin_frame_enabled` and call `SendExternalBeginFrame` once per frame from our render loop. Chromium then produces exactly one frame per Prism frame, which fixes the irregular cadence the old viewer measured at the source. Hidden and offscreen browsers get no begin-frames, so they cost nothing. `SetWindowlessFrameRate` limits background pages. There is no upper frame-rate cap. Older CEF clamped `windowless_frame_rate` to 60, but that limit was removed in March 2021 ([commit 47f15dd](https://github.com/chromiumembedded/cef/commit/47f15dd307), issue #3077). `osr_util::ClampFrameRate` now only replaces values below 1 with the default of 30. Stale copies of the header still say "maximum 60". The old viewer asked for 120 and got about 120 paints/s, which matches. With external begin-frames the rate also isn't a timer setting: `SendExternalBeginFrame` produces a frame each time we call it, once the previous frame has been acknowledged. `windowless_frame_rate` then only sets the interval and deadline Chromium is told about, so it should match our real frame rate (`SetWindowlessFrameRate` when the display rate or our FPS cap changes). Page `requestAnimationFrame` and CSS animations run at whatever rate we drive.

### Drawing it in RmlUi

`UiRenderer` (`src/ui_renderer.h`) currently assumes every texture is immutable CPU pixels uploaded once. Its `Texture` struct holds `pixels`, a lazily created `nvrhi::TextureHandle` and a binding set. Needed changes:

- **An external texture kind:** a `Texture` with no `pixels` that wraps a GPU texture owned elsewhere. It rebuilds its binding set when the browser resizes, and is excluded from the UI texture budget.
- **A custom element**, say `<web src="…"/>`, registered with an `Rml::ElementInstancer`. It sizes the CEF view to its box (times the DPI scale), draws a quad with the browser's texture, and forwards input. Every web page in the UI (search, profiles, the browser floater) becomes ordinary RML plus this element, so it gets window chrome, glass and z-order for free.
- **Colour:** UI textures are stored as sRGB-encoded linear-premultiplied (`encoded_linear_premultiplied`). CEF gives sRGB BGRA premultiplied in gamma space. For opaque pages, which is nearly all of them, the two are identical, so the copy can go straight in as `BGRA8_UNORM`. Transparent pages (HUD-style MOAP) need a small conversion pass during the copy.
- **Popups:** `<select>` dropdowns and similar arrive as a separate `PET_POPUP` paint (`OnPopupShow`/`OnPopupSize`). The element draws that rect on top of the view.

### Input

Input reaches the element through RmlUi, so focus and window stacking decide who gets it. The element translates to `SendMouseMoveEvent`, `SendMouseClickEvent`, `SendMouseWheelEvent` and `SendKeyEvent`. Keys need Win32 `WM_KEYDOWN`/`WM_CHAR` detail (virtual key, scan code, modifiers) that RmlUi's key events drop, so the element needs the raw messages from our window procedure while it has focus. `main.cpp` already routes `WM_IME_*` and `WM_CHAR`. IME goes through `ImeSetComposition`/`ImeCommitText`. `OnCursorChange` sets our cursor, and `OnTooltip` should use our own tooltip.

### On prim faces (MOAP)

The same per-browser texture can stand in for a face's diffuse texture in the scene. The face draws the live texture instead of its asset. Clicking a media face focuses that browser: a pick gives the face UV, which maps to page coordinates. Media-on-a-prim also needs the `ObjectMedia` capability (URLs, permissions, autoplay, whitelist) and the prim media controls. That work is bigger than the browser itself and can come second.

### Audio

`CefAudioHandler` hands over the decoded PCM stream (`OnAudioStreamStarted`/`OnAudioStreamPacket`). We feed it into an OpenAL Soft streaming source (`audio.cpp` already uses OpenAL). Browser volume then obeys our media volume slider, and MOAP audio can be **positional** at the prim, which the old waveOut volume catcher could never do.

### Profile, cookies, security

- Use one `CefRequestContext` with a cache directory under our user data folder, so logins to Marketplace and similar sites persist.
- Handle `secondlife://` and `x-grid-location-info://` links in `OnBeforeBrowse` and route them to our own handlers (teleport, profile, group).
- Turn off what SL doesn't need: no remote debugging port by default, and WebRTC media off unless we add a permission prompt, which the old viewer also turned off (MAINT-6060).
- Send downloads and file pickers through our own dialogs, or block them.

### Packaging

- Prebuilt CEF "minimal" Windows x64 distributions (the Spotify CDN builds) come with headers and `libcef_dll_wrapper` source, and build with CMake. We fetch them like our other dependencies.
- Expect about 250 to 300 MB on disk next to `prism.exe`, in a `cef/` subfolder.
- **Codecs:** stock CEF builds leave out proprietary codecs (H.264, AAC, MP3). VP9, AV1 and Opus work, which covers YouTube. MP4/H.264 parcel media and some streaming sites won't play. Enabling those codecs means building CEF ourselves (hours of build, a large machine) and carries patent-licensing exposure on distribution. Decide this before the MOAP work, not before the UI browser.

## Work needed, in order

1. **Spike.** Fetch CEF, put up one windowless browser rendering a page into a texture shown in a test RML window, with mouse and keyboard working. Confirm `OpenSharedHandle` + copy on D3D12, synchronization, that external begin-frames keep up with our frame rate at 120 Hz and above, and the frame cost in an F4 capture.
2. `UiRenderer` external textures and the `<web>` element. A browser floater (address bar, back/forward, reload) built from it, and `llLoadURL` / chat links opening there.
3. Search, Destination Guide, profile web tabs and Marketplace on top of it. This closes the `todo.md` item "Search (Only legacy search until we add a browser)."
4. Audio through OpenAL.
5. MOAP: `ObjectMedia` cap, live texture on faces, in-world interaction, media controls. Then the codec decision and parcel media.

## Unknowns to settle in the spike

- Whether D3D12 needs an explicit shared fence to read CEF's texture safely, or whether the order of the callback is enough.
- How fast Chromium's GPU process actually turns out frames at high refresh rates (144–240 Hz) for a large page. The API has no cap, so the limit is real work: Chromium's rasterization and compositing plus the cross-process handoff.
- CEF's memory per browser (each page is a renderer process, roughly 50 to 150 MB), and how many MOAP faces can be live at once before we need a limit like the old viewer's media priority tiers.
- Startup cost of lazy CEF initialization (first page open).

## Sources

- [CEF `cef_render_handler.h`](https://third-party-mirror.googlesource.com/cef/+/refs/heads/master/src/include/cef_render_handler.h): `OnPaint` vs `OnAcceleratedPaint`, popup callbacks.
- [CEF `cef_accelerated_paint_info_t` (135 docs)](https://cef-builds.spotifycdn.com/docs/135.0/structcef__accelerated__paint__info__t.html): shared texture handle, no keyed mutex.
- [cefclient D3D11 OSR renderer](https://third-party-mirror.googlesource.com/cef/+/0323cd1b9e64b7ad9ee2301d2e98121ca694310c/src/tests/cefclient/browser/osr_render_handler_win_d3d11.cc): reference consumer of shared textures.
- [cef-mixer](https://github.com/twobrainsgmbh/cef-mixer): sample compositing CEF shared textures in a D3D11 app.
- [Electron shared texture handle](https://electronjs.org/docs/latest/api/structures/shared-texture-handle): same Chromium mechanism, NT handle local to the process, keyed mutex only for NV12.
- [CEF general usage](https://chromiumembedded.github.io/cef/general_usage): process model, licensing.
- [CEF issue on proprietary codecs](https://github.com/chromiumembedded/cef/issues/3559).
- [WebView2 offscreen rendering request](https://github.com/MicrosoftEdge/WebView2Feedback/issues/20) and a [community offscreen workaround](https://gist.github.com/pabloko/5b5bfb71ac52d20dfad714c666a0c428).
