# Prism MCP server

Status (2026-11-20): all five steps of section 11 are built and checked through the bridge over MCP. Step 1 against a viewer the bridge launched (launch, status, camera hold, metrics, a capture, quit; no pipe without the flag; a second client is refused) and against a logged-in viewer whose Agent control was turned on from the Dev menu, which showed the Agent pill while attached. Step 2 against a launched viewer: pictures of the scene and of the interface, setting overrides (including the render thread) with their errors and reset, a persisted setting changed and put back, a login with a saved login, a picture in the world, and a logout. Step 3 live: a frames wait, a window size, a spot saved, a teleport across the region and `spot_go` back (teleport, held camera, 100 s to settle), a capture with requests made during it (recorded in its manifest), `capture_run`, `capture_compare` of the two (within 0.4%), thread sampling, a refused teleport with the simulator's reason, and `crash_report`. Step 4 live: replay renders plain and with flags, Dev menu actions, the freeze, picks of what is under pixels, a restart that logged back in and put the place and the held camera back, and a restart with a rebuild. Step 5 live: windows and controls listed on the login screen (all refused there, the password's value never given) and in the world; the World Map and Settings opened by clicking menu items by their text; Log out by click and submitting the chat bar refused; text typed into the chat bar and cleared without being sent; local chat read; no false refusals among Settings' and the dock's controls.

An MCP server that lets an agent (Claude Code, Codex, anything that speaks MCP) start the viewer, log in, move the camera, change graphics settings, take pictures, record F4 captures and read live metrics. Off unless someone turns it on.

## 1. MCP in Claude Code, for a Codex user

An MCP server is a process that offers named tools with JSON-schema inputs. The client lists the tools when a session starts and the model calls them like its built-in ones. Both Claude Code and Codex can launch a server as a child process and talk JSON-RPC over its stdin and stdout (the stdio transport), which is what this design uses, so one server serves both.

| | Claude Code | Codex CLI |
| --- | --- | --- |
| Where the server is declared | `.mcp.json` at the repo root (project scope, checked in), or `claude mcp add` for user/local scope | `[mcp_servers.prism]` in `~/.codex/config.toml`, or `.codex/config.toml` in a trusted project |
| First use | Asks once to approve the servers in a project's `.mcp.json` | A project's `.codex/config.toml` is read only in a trusted project |
| Per-call approval | `permissions` in `.claude/settings.json`; tools are named `mcp__prism__<tool>`, so `mcp__prism__*` covers all of them | Its approval settings |
| Call timeout | stdio: none in practice (`MCP_TOOL_TIMEOUT` defaults to about 28 h; a call is dropped after 30 min with no reply and no progress). A per-server `timeout` in `.mcp.json` can cap it | `tool_timeout_sec`, default 60 s |
| Startup timeout | `MCP_TIMEOUT`, default 30 s | `startup_timeout_sec`, default 10 s |
| Result size | Warns at 10,000 tokens, cuts at 25,000 (`MAX_MCP_OUTPUT_TOKENS`); images count | Not documented |
| Images in results | Supported | Supported since October 2025 ([openai/codex#5600](https://github.com/openai/codex/pull/5600)) |
| Restart a server | `/mcp`, Reconnect (CLI); `claude mcp list` from a terminal shows status | |

## 2. Shape

```
Claude Code / Codex
      |  stdio, MCP (JSON-RPC)
      v
tools/prism_mcp.py      the bridge: MCP protocol, viewer lifetime, files on disk
      |  \\.\pipe\prism-agent-<pid>, one JSON object per line
      v
prism.exe AgentControl  pipe thread -> command queue -> served on the application thread once a frame
```

- **Bridge**, `tools/prism_mcp.py`: Python with the official MCP SDK. The agent client starts it with the session and it outlives any number of viewer runs. It launches and quits `prism.exe`, notices crashes, reads captures, dumps and logs from disk, runs `sample_threads.py` and offline replays, and forwards viewer tools over the pipe.
- **AgentControl**, `src/agent_control.{h,cpp}`: a named-pipe server inside the viewer that exists only when enabled. Its handlers run on the application thread at one point in the frame loop.

Why not an MCP server inside `prism.exe`:

1. The viewer restarts all the time (rebuilds, crashes, experiments). An in-process server dies with it; Claude Code then shows a failed server until someone reconnects it by hand, and nothing is left to report the crash or start the viewer again.
2. `build.bat` cannot replace `prism.exe` while it runs. The bridge can quit the viewer, let the agent build, and launch again.
3. Many useful tools need no running viewer: captures on disk, crash evidence, offline replay renders, thread sampling.
4. MCP's protocol surface (initialisation, capability negotiation, schemas, content types, spec revisions) stays in a maintained SDK. The viewer parses one-line JSON commands with nlohmann/json, which it already links. No HTTP server in the viewer.
5. A named pipe with a user-only ACL is reachable only by the user's own processes. A localhost HTTP port is reachable by every local process and, without care, by web pages (DNS rebinding).

The cost is Python and uv on the machine; both are installed (Python 3.12, uv 0.7). Dependencies are declared inline in the script (PEP 723), so `uv run --script` makes an isolated environment on first launch with no venv to manage.

## 3. Turning it on

- Off by default. Nothing listens, and the frame loop pays one null check.
- Dev menu (shown with Settings > Interface > Overlays > Show Dev menu), **Agent control**: a checkbox item that opens the pipe for this run. Not saved; every launch starts with it off.
- `--agent-control` on the command line does the same. The bridge passes it when it launches the viewer.
- While a client is connected the top bar shows an **Agent** pill.
- The person at the keyboard wins: their camera input releases an agent's camera hold, and closing the viewer is never blocked.

`viewer_status` lists running viewers with an open pipe (the bridge enumerates `\\.\pipe\` for `prism-agent-*`). If the person turned control on in a viewer they are using, the agent attaches to it; otherwise it calls `viewer_launch`.

## 4. Viewer side

### Pipe server

- One thread, named `Agent control`.
- `CreateNamedPipeW` on `\\.\pipe\prism-agent-<pid>` with `PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`, one instance, and an explicit security descriptor that grants only the current user's SID (the default pipe DACL gives Everyone read access). `FILE_FLAG_FIRST_PIPE_INSTANCE` fails if another process already holds the name.
- Overlapped I/O, waiting on {I/O done, stop event}, so turning control off or quitting never waits on a blocked read.
- One client at a time. Lines up to 1 MB; a malformed line gets an error reply and the connection stays.

### Commands run in the frame, on the application thread

- The pipe thread parses each line into `{id, method, params}`, pushes it on a mutex-guarded queue and sets an atomic flag.
- The frame loop calls `agent->serve(host)` right after `pump()` at the top of the `while (pump() ...)` loop, and in the minimized branch, before the settings and override block. With nothing queued it is one atomic load.
- Handlers are lambdas registered with `agent.handle("camera.set", ...)` in `main()`, beside the other wiring (`ui->set_performance_capture(...)` and the like), and capture the frame loop's state by reference: window, camera, ui, the session, renderer, world worker, assets, performance capture. They run only inside `serve()`, never on the pipe thread.
- A handler answers at once or returns a pending job, `{deadline, poll()}`, that `serve` polls each frame: waiting for a session state, a teleport's arrival, streaming to settle, a frame count, a readback, a capture to save. A job that reaches its deadline answers `timeout` with what it last saw.
- Several requests can be in flight; replies carry the request's id and come back in any order. Claude Code runs tools marked read-only in parallel, so a long `wait_for` must not hold up a `camera_get`.

### Effect on measurements

- Disabled: none. Enabled and idle: one atomic load a frame.
- With an agent attached, or settings it overrides, `manifest.json` gains `"agent": {"connected": true, "overrides": {...}}`, and the requests served while it recorded, by method, as `agent_requests` (`PerformanceCapture::annotate`); so a capture an agent drove says so. `captures.md` documents both.
- `screenshot` refuses while a capture records, since a readback stalls the frame.
- The bridge launches the viewer with `--no-activate`, so whatever had the keyboard keeps it. A saved placement shows the window as it was left, maximized included, which Windows cannot do without activating it, so the viewer gives the keyboard straight back to the window that had it.

### Settings: an override layer

An agent's settings changes are applied where the command-line benchmark overrides are applied today, after `graphics=ui->graphics_settings()`. They are not saved, the Settings window keeps showing the person's own values, and `settings_reset` or a disconnect removes them. With `persist: true` a change instead goes through `Ui::set_graphics_settings`, as if the person made it in Settings, for when they ask the agent to change their settings. A run with no Settings window (`--world-replay`) takes overrides too, over the values it started with, so a setting can be compared offline; `persist` is refused there.

Keys are the `graphics.*` preference keys the viewer already uses (`graphics.clouds.altitude`, `graphics.sun_shadows`). The control tables that already carry a key, range and default (`cloud_controls` and the bloom, ambient occlusion, physical sky and avatar physics controls) are reused. The rest of `GraphicsSettings` and the Performance page (render thread and the like) get one table of the same shape, so `settings_list` is generated rather than kept by hand.

### Camera

`window.camera` is in the viewer's frame, y up. Tools use Second Life's region coordinates (x east, y north, z up, metres), `region = (x, -z, y)`, the mapping `update_view` already uses for `AgentInput`. `camera_set` snaps (resets `camera_smoothing`) and holds: neither the avatar-follow camera nor the free camera moves it until `camera_release`, or until the person moves the camera.

### Pictures

`Renderer::draw(..., capture=true, ..., capture_scene_only)` returns the frame's RGBA, as for `--capture`; that frame is drawn without the render thread, and is left out of the frame statistics. The viewer writes it with the same BMP writer to `build/agent/pictures/<UTC>.bmp`, which is fast and needs no COM; the bridge turns it into a PNG beside it and returns a scaled JPEG.

### Login

Saved logins only (`LoginMemory` over the Windows Credential Manager). The tool takes an account name and never a password. MFA codes and Terms of Service stay with the person: `login` returns `mfa` or `tos`, and the viewer shows its usual prompt.

Agents log in without asking, since tests may run while nobody is at the machine.

## 5. Pipe protocol

```
-> {"id":7,"method":"camera.set","params":{"position":[128,96,24],"look_at":[140,100,22]}}
<- {"id":7,"result":{"position":[128,96,24],"forward":[0.94,0.31,-0.15],"held":true}}
<- {"id":8,"error":{"code":"offline","message":"Not logged in"}}
```

- UTF-8, one JSON object per line.
- On connect the viewer sends `{"hello":{"protocol":1,"pid":...,"exe":"...","built":"<PE timestamp>"}}`. The bridge refuses another protocol number, and checks with `GetNamedPipeServerProcessId` that the pipe belongs to that pid.
- Error codes: `invalid`, `unknown_method`, `offline`, `busy`, `timeout`, `not_found`, `refused`.
- Methods are `group.verb` and map one to one onto MCP tools; the bridge adds the schemas and descriptions.

## 6. Bridge

```python
# /// script
# requires-python = ">=3.12"
# dependencies = ["mcp>=1.9,<2"]
# ///
```

Pillow joins the dependencies with `screenshot` (step 2).

- One file, FastMCP from the official Python SDK (`@mcp.tool()` functions; an `Image` return becomes an image block).
- Finds the repository from its own path, not the working directory.
- Owns the viewer it launched: starts `build\release\Release\prism.exe --agent-control ...` with stdout and stderr in `build/agent/viewer-<UTC time>.log` (unbuffered with `--agent-control`), then waits for the pipe and `hello`.
- Closes the viewers it launched when it shuts down, at the end of the agent's session, with WM_CLOSE as their close button does, so they log out. uv runs the bridge inside a job object, so anything still running when it exits is ended without logging out. Viewers it only attached to are left alone.
- Notices exits. A call to a viewer that has gone returns `viewer_exited` with the exit code and where to look: the newest `%LOCALAPPDATA%\CrashDumps\prism.exe.<pid>.dmp`, the matching `build/fatal-errors.log` entry, the last rows of `build/session-evidence.jsonl`.
- Pictures: turns the BMP the viewer wrote into a full-size PNG, and returns a JPEG scaled to 1568 px on the long edge (`max_edge` changes that) as an image block, with the PNG's path. Claude Code and Codex both pass the image to the model; a client that does not can still open the path.
- Large results (capture rows, logs) go to files; tools return paths and short summaries, well under Claude Code's 25,000-token cap.
- Every waiting tool takes `timeout_s` (default 60, at most 300), so no call runs past 300 s. Codex's `tool_timeout_sec` must be set above that (section 9).
- Tool descriptions state units, coordinate frames and side effects. They are all the documentation an agent gets.
- Children it starts (the thread sampler, PowerShell) get an empty stdin. The server's own stdin is the MCP connection: a child that inherits it can hang waiting on it (`undname.exe`, under the sampler, did) or swallow the client's messages.
- `--check` imports everything and exits, to resolve dependencies once before the first session.

## 7. Tools

B: the bridge alone. V: forwarded to the viewer.

### Viewer

| Tool | | Does |
| --- | --- | --- |
| `viewer_status` | B | Running viewers: pid, pipe open, build time of the running exe and whether the exe on disk is newer, session state, region, frame rate. |
| `viewer_launch {args?, view_size?}` | B | Starts `prism.exe --agent-control` plus `args` (`--direct`, `--no-render-thread`, ...); returns once the pipe answers. Refuses a second viewer unless asked. |
| `viewer_attach {pid}` | B | Talks to that viewer from now on, for one whose Agent control was turned on from the Dev menu. With a single viewer listening, every tool attaches to it by itself. |
| `viewer_quit {force?}` | B | Asks the viewer to close, logging out cleanly; `force` ends the process after a grace period. |
| `viewer_log {since?, grep?}` | B | Lines from the launched viewer's stdout and stderr. |
| `crash_report {pid?}` | B | For a viewer that died: exit code, crash dump, its `fatal-errors.log` entry from the last day (pids come round again), the Windows Application Error event with the fault offset, the session's last state rows from `session-evidence.jsonl`, and the end of its log. |

### Session

| Tool | | Does |
| --- | --- | --- |
| `session_status` | V | State (offline, authenticating, mfa, tos, connecting, online, logging_out, failed), failure, account, region, parcel, position, saved account names. |
| `login {account?, start?}` | V | Logs in with a saved login, by default the one the login screen fills in; `start` is `last` or `home` (the login request takes no other place yet). Returns once the avatar is in the region, or at mfa, tos or failure. |
| `logout` | V | Returns when offline. |
| `teleport {to}` | V | SLURL, `Region/x/y/z` or `home`. Returns once the new circuit is up, the avatar placed and a second has passed without a failure, or with the simulator's reason (which the person also sees in the viewer's dialog). |

### Camera and window

| Tool | | Does |
| --- | --- | --- |
| `camera_get` | V | Position, forward, heading and pitch in degrees, the point under the centre of the view, draw distance, held or following. |
| `camera_set {position, look_at?, heading_deg?, pitch_deg?, fov_deg?}` | V | Snaps and holds the camera, with its own lens while held when `fov_deg` is given. |
| `camera_release` | V | Back to following the avatar. |
| `window_set {width, height}` | V | Client area in pixels. Captures compare only at the same viewport. |
| `spot_save {name}`, `spot_go {name, settle?}`, `spot_list` | B | Region, avatar position, camera and viewport in `tools/spots/<name>.json`. `spot_go` also takes the old viewer's saved camera poses in `doc/performance/artifacts/` by path. Going teleports when the avatar is in another region or more than 32 m away, sets the viewport and the held camera, and can wait for loading to settle. |

### Pictures

| Tool | | Does |
| --- | --- | --- |
| `screenshot {ui?, max_edge?}` | V+B | The next frame, scene only unless `ui`. A scaled JPEG plus the path of the full-size PNG. |
| `world_freeze {on}` | V | Photo mode's Freeze world, for still pictures. |
| `replay_render {frames?, camera?, width?, height?, args?, scene?, view?, settings?, fov_deg?}` | B | Offline, no login: `prism.exe --world-replay fixtures/m3.events --frames N --capture <file> --view-size W H --background`, or `--test-scene <scene> --test-view <view>` in its place, plus `--camera-local` from `camera` ([x, y, z, fx, fy, fz]), `--set key=value` from `settings`, `--fov` and graphics flags from `args`. A second process beside any viewer, without taking focus; returns the last frame, the same every time, for before/after checks around a rebuild. PNG under `build/agent/replays/`. |

### Test scenes

Offline worlds of flat-coloured prims and terrain for checking rendering features (`doc/test-scenes.md`), read from `data/scenes/`.

| Tool | | Does |
| --- | --- | --- |
| `scene_list` | B | Each scene with its views: position, look_at, lens, settings, and a note on what the view shows. |
| `scene_open {name, view?, width?, height?}` | V+B | With no viewer listening, starts one in the scene (`--test-scene`, `--test-view`); a viewer started in a test scene changes scene or view in place (`scene.open`). Refuses a viewer at the login screen or logged in. The view's lens and settings are held until another view or the person changes them. |

### Graphics settings

| Tool | | Does |
| --- | --- | --- |
| `settings_list {filter?}` | V | Every Graphics setting and the render thread: key, kind, range or choices, `value` in effect, `user_value` (the person's), overridden or not. `graphics.time_of_day` and `graphics.day_position` are not saved; the render thread can only be overridden. |
| `settings_set {values, persist?}` | V | Several at once; returns the effective, clamped values. Override layer unless `persist`. Keys under `debug.` (`debug.incremental_matching`) are switches for measuring a change against what it replaced: on unless set false, override only, listed by `settings_list`. |
| `settings_reset {keys?}` | V | Drops overrides. |

### Performance

| Tool | | Does |
| --- | --- | --- |
| `capture_start {seconds?}` | V | F4. Returns the capture folder; `busy` while one saves. |
| `capture_stop` | V | Stops, waits for the save, returns the folder and headline medians from `summary.json`. |
| `capture_run {seconds, settle?}` | B | Waits for loading to settle (by default), records, and returns as `capture_stop`. |
| `capture_compare {a, b}` | B | Between two captures (folder names, paths, or `previous` and `latest`): medians and p99 of the main timings, the 15 other timings whose medians moved most (0.05 ms or more), median scene counts from `frames.csv` (avatars, instances, visible instances, draws, impostors, pending resources), the starting camera, and every manifest difference (settings, viewport, VSync, build files, agent overrides): what was not controlled. |
| `metrics {seconds?, detail?}` | V | Now: frame rate and frame interval median/p99/max over the last `seconds`, scene counts (prims, meshes, sculpts, avatars, attachments), avatars not drawn with the reason for each and the last avatar evaluation error (the Asset streaming window's list), streaming queues (fetch, decode, world worker, meshes pending and failed, pending/ready/failed per asset type), the scene's own textures (`scene_textures`: records kept, ready, pending, and `refused_objects`, `refused_material_objects`, `refused_legacy_objects`: objects refused a record, which draw without it; `evictions`, `step_downs` and `in_view`, a capture's `texture_detail` read live; the per-type rows are the decoded cache's and say nothing of these), draws and triangles while the frame-rate display records them, and process memory. With the resource monitor on, also its last half-second sample: the frame split into CPU and GPU parts and what limits it, processor use, video memory by kind against budget, network, disk and the busiest threads. `detail: true` turns the monitor on, `false` off again, and so does the agent disconnecting; the person's own Resource Monitor window keeps it on. It costs frame time while it runs, so it should be off during a capture. |
| `wait_for {condition, timeout_s, quiet_s?}` | V | `settled`, `online` or `frames:N`. Returns how long it took or, at the timeout, what was still busy. |
| `sample_threads {seconds?}` | B | `tools/sample_threads.py <pid> --seconds N` on the viewer; the report is saved under `build/agent/samples/` and its first lines returned. |

`settled` follows `captures.md`: no fetch, decode or world-worker queue, and the ready counts of every asset type unchanged for `quiet_s` (3 s), checked every 250 ms. Some assets stay pending for good, so pending counts are reported, not waited out.

### Inspecting and restarting

| Tool | | Does |
| --- | --- | --- |
| `object_at {x, y}` | V | What is under a window pixel, by the camera's own pick (as Alt+click): the point in region coordinates, its distance, and terrain, a world object (its id, local id and region handle), or an avatar or attachment. Names and owners need a properties request to the simulator: not yet. |
| `dev_actions`, `dev_run {name}` | V | The Dev menu's actions, from one table in `ui.cpp` that the menu and the server both read (Agent control itself aside). Two more are not on the menu and are for measuring the interface: `layout_reuse` turns RmlUi's layout reuse (`third_party/rmlui/README.md`) off and on, and `dm_sample` opens a conversation of 300 lines without a login, adding a line each later run (`group_chat_sample` does the same with a group chat and a conference, two people in voice, `chat_object_sample` says a line of nearby chat as an object, and `profile_sample` opens a profile with a partner); `metrics` reports `ui.layout_reuse`, `ui.layouts_formatted` and `ui.layouts_reused`. Three more are not on the menu, for looking at the login screen without logging in: `login_sample` shows it with the cards under `%LOCALAPPDATA%\Prism\accounts-sample` (`python tools/login_sample_cards.py [picture]` writes some) in place of the saved logins, `login_transit` shows its transit view, and `login_leave` plays its fade into the world. `update_sample`, also not on the menu, turns a made-up newer version (9.9.9) on and off, to see the login screen's button and the Help menu's item. |
| `rlv_command {object?, text?, line?}` | V | An RLV command as a scripted object would give it, or a line of the script language in `src/rlv_script.h` (`wait 11`, `absent collar`, `ask held sendchat`, `state`), and the changes, answers and results it had. Only in a viewer without a session, such as a test scene, and refused in any other: nothing can pass for a logged-in person's object. The first one turns RLV on for the run without touching the setting. |
| `rlv_state` | V | What objects hold over RLV, each with its entries as given. Refused with a session too. |
| `viewer_restart {rebuild?, restore?}` | B | Quit; optionally build (`cmake --build --preset release --target prism`, refused while another build runs, errors returned and the viewer left closed when it fails); start again with the same arguments; and with `restore` log back in with the same account, teleport back if more than 8 m away, and put a held camera back. |

### Interface and chat

| Tool | | Does |
| --- | --- | --- |
| `ui_windows` | V | The windows on screen (every `prism-window` that is open), and the top bar, dock, location bar and any open top menu, with rectangles in window pixels. |
| `ui_elements {window, limit?}` | V | A window's controls in order: tag, id, text, value (never a password's), checked, disabled, selected, rectangle, and `refused` on those an agent may not use. |
| `ui_click {id?, text?, window?}` | V | Clicks a control by id, or by its visible text for generated controls without one (`Element::Click`, as the mouse). |
| `ui_type {id, text, submit?}` | V | Sets a field's or a list's value; `submit` presses Enter in it. Never a password field, a field in a window `ui_click` refuses, or the RLV setting. |
| `chat_read {since?, limit?}` | V | Local chat as the viewer shows it, newest last, with a serial to read on from. Read only. |

The deny list is at the top of `src/ui_agent.cpp`. A click is refused when the control is inside a window made of grid actions (pay or buy, delete, give, build, object contents, item properties, the editors that save assets, outfits, profile editing, poses and the animation overrider, notifications with their offers, the login screen, RLV's Restrictions) or when its id or text has a word that acts on the grid as the person (pay, buy, delete, send, give, accept, decline, wear, take, rez, save, friend, group, touch, sit, ...). The RLV setting is refused too: whether scripts may restrict them is the person's to say. Submitting the chat bar or a direct message is refused; typing into them is not. The refusals err wide: a refused control is the person's to use.

### Later

| Tool | | Does |
| --- | --- | --- |
| `object_at` names | V | Ask the simulator for the picked object's properties (name, owner, description), as the object menu does. |

## 8. What agents cannot do

- Send passwords, MFA codes or Terms acceptance. Saved logins only.
- Act as the person on the grid in this version: chat, IMs, payments, buying, giving, rezzing, deleting inventory, friend and group actions. If any are added later, it is behind a second switch of their own. `ui_click` and `ui_type` refuse the controls that do these (section 7, Interface and chat).
- Choose file paths: the viewer writes only under `build/agent/` and `build/performance/`.
- Run code in the viewer. There is no evaluate command.

### Second Life's scripted agent policy

Linden Lab's [Scripted Agent Policy](https://wiki.secondlife.com/wiki/Linden_Lab_Official:Bot_policy) (last revised April 2023) covers "any script or program that automates access to Second Life". A viewer driven by an agent is one while the agent drives it.

- **Registration.** An account "primarily operating as a Scripted Agent" must be declared on its Scripted Agent Status page (secondlife.com, My Account). Operating an undeclared bot can lead to suspension or termination. There are no naming or profile requirements.
- **What a registered account gets.** Since 13 April 2023 scripts see it: `llGetAgentInfo` sets [`AGENT_AUTOMATED`](https://wiki.secondlife.com/wiki/AGENT_AUTOMATED) (0x4000). It is counted apart in statistics and search. Since 28 March 2023 an estate can turn on "Must Not Be A Scripted Agent" (`deny_bots`), which refuses registered agents unless they are on the estate's access list or are estate managers.
- **Prohibited.** Inflating parcel traffic; more than 5,000 messages a day across all of one person's agents; unreasonable load on search or regions; automating Mainland land purchases; getting round privacy controls; collecting residents' data outside privacy law.
- **Not covered.** An account that a person uses most of the time and an agent drives now and then. The policy speaks only of accounts "primarily" operated by software.

Decided 2026-11-20: agents use the person's own accounts. Agent sessions are a small share of those accounts' use (about 1%) and the person is usually watching, so the accounts stay ordinary, unregistered accounts. Revisit this if agents start running long unattended loops.

For Prism this means:

- The tools in this version send no chat or IMs, so the message limit is not in play. Long loops that teleport repeatedly should pause between teleports rather than hammer a region.
- Nothing the tools read is stored about other residents beyond what captures already record (counts, not identities).

## 9. Setup

### Claude Code

`.mcp.json` at the repo root:

```json
{
  "mcpServers": {
    "prism": {
      "command": "uv",
      "args": ["run", "--script", "${CLAUDE_PROJECT_DIR:-.}/tools/prism_mcp.py"]
    }
  }
}
```

`.claude/settings.json`, so every tool, `login` included, runs without a prompt:

```json
{ "permissions": { "allow": ["mcp__prism__*"] } }
```

- The first session in the repository asks to approve the server. `claude mcp list`, run in `E:\Prism`, shows whether it started.
- No timeout settings are needed; the bridge caps its own waits.
- After editing `prism_mcp.py`, reconnect it (`/mcp`, Reconnect). Viewer restarts need nothing.

### Codex

```toml
[mcp_servers.prism]
command = "uv"
args = ["run", "--script", "E:/Prism/tools/prism_mcp.py"]
cwd = "E:/Prism"
startup_timeout_sec = 60   # the first launch resolves dependencies
tool_timeout_sec = 320     # waits run up to 300 s; the default is 60
```

### CLAUDE.md

A short "Driving the viewer" section: the tools exist; a performance claim comes from `spot_go` with `settle`, alternating `capture_run`s and `capture_compare`, as under "Measuring"; a visual change gets a `screenshot` or `replay_render` before and after; quit the viewer before building.

## 10. Typical sessions

**A/B performance.** `viewer_launch`, `login`, `spot_go club settle=true`, `settings_set` A, `capture_run 15`, `settings_set` B, `capture_run 15`, twice more alternating, `capture_compare` on each pair, report medians and the uncontrolled differences.

**Shader or lighting change.** `spot_go`, `world_freeze on`, `screenshot`; edit the shader (development builds reload it); `screenshot` again and compare. For C++ changes, `replay_render` before the change and again after the rebuild draws the same frame both times.

**Crash.** `viewer_launch`, the steps that crash it, a `viewer_exited` reply, `crash_report`, then the dump-reading procedure already used for this viewer.

## 11. Order of work

1. Pipe server, Dev menu item, pill, `--agent-control`; bridge with `viewer_status`, `viewer_launch`, `viewer_attach`, `viewer_quit`, `viewer_log`, `session_status`, `camera_get`, `camera_set`, `camera_release`, `capture_start`, `capture_stop`, `metrics`. Proves the threading and the lifetimes.
2. `screenshot`, `settings_list`, `settings_set`, `settings_reset` (override layer, generated from the Settings window's own control tables in `agent_settings.cpp`), `login`, `logout`; the manifest's `agent` field.
3. The measuring loop: `wait_for`, `teleport`, `spot_save`, `spot_go`, `spot_list`, `window_set`, `capture_run`, `capture_compare`, `sample_threads`, `crash_report`; the requests served during a capture in the manifest.
4. `replay_render`, `object_at`, `dev_actions`, `dev_run`, `world_freeze`, `viewer_restart`.
5. `ui_windows`, `ui_elements`, `ui_click`, `ui_type` with the deny list (`ui_agent.cpp`), `chat_read`.

Each step is checked by using it: an agent session drives the viewer through the new tools.

## 12. Open questions

- Should Agent control be remembered across launches? Proposed: no.
- Does the desktop app's Code tab load `.mcp.json` the same way as the CLI? Its documentation does not say.

Decided 2026-11-20: agents log in without asking, with the person's own saved accounts (section 8).
