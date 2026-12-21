# /// script
# requires-python = ">=3.12"
# dependencies = ["mcp>=1.9,<2", "pillow>=11"]
# ///
"""Prism MCP server: lets an agent drive the Prism viewer (doc/mcp-server.md).

Claude Code or Codex starts this over stdio (`uv run --script tools/prism_mcp.py`). It launches and quits prism.exe and
forwards the viewer's tools to its agent-control pipe, \\\\.\\pipe\\prism-agent-<pid>, which the viewer opens with
--agent-control or Dev > Agent control. `--check` imports everything and exits, to resolve the dependencies once.
"""
import asyncio, ctypes, ctypes.wintypes as wt, io, itertools, json, os, re, subprocess, sys, time
from datetime import datetime, timezone
from pathlib import Path
from typing import Annotated, Any, Literal

from PIL import Image as PILImage
from pydantic import Field
from mcp.server.fastmcp import FastMCP, Image

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "build" / "release" / "Release" / "prism.exe"
AGENT_DIR = ROOT / "build" / "agent"
SCENES = ROOT / "data" / "scenes"  # test scenes, written by tools/test_scenes.py (doc/test-scenes.md)
PIPE_DIR = "\\\\.\\pipe\\"
PIPE_PREFIX = "prism-agent-"
PROTOCOL = 1

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.OpenProcess.restype = wt.HANDLE
kernel32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
kernel32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
kernel32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
kernel32.GetProcessTimes.argtypes = [wt.HANDLE] + [ctypes.POINTER(wt.FILETIME)] * 4
kernel32.CloseHandle.argtypes = [wt.HANDLE]
user32 = ctypes.WinDLL("user32", use_last_error=True)
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.IsWindowVisible.argtypes = [wt.HWND]
WINDOW_CALLBACK = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user32.EnumWindows.argtypes = [WINDOW_CALLBACK, wt.LPARAM]


class PrismError(Exception):
    pass


def exit_code(pid: int) -> int | None:
    """None while the process runs; its exit code once it has ended (-1 when it cannot be opened at all)."""
    handle = kernel32.OpenProcess(0x00100000 | 0x1000, False, pid)  # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return -1
    try:
        if kernel32.WaitForSingleObject(handle, 0) != 0:
            return None
        code = wt.DWORD()
        kernel32.GetExitCodeProcess(handle, ctypes.byref(code))
        return code.value
    finally:
        kernel32.CloseHandle(handle)


def started(pid: int) -> float | None:
    """When the process started, as a Unix time."""
    handle = kernel32.OpenProcess(0x1000, False, pid)
    if not handle:
        return None
    try:
        times = [wt.FILETIME() for _ in range(4)]
        if not kernel32.GetProcessTimes(handle, *[ctypes.byref(t) for t in times]):
            return None
        ticks = (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime
        return ticks / 1e7 - 11644473600
    finally:
        kernel32.CloseHandle(handle)


def listening() -> list[int]:
    """Pids of viewers with an open agent pipe."""
    try:
        names = os.listdir(PIPE_DIR)
    except OSError:
        return []
    return sorted(int(m.group(1)) for name in names if (m := re.fullmatch(PIPE_PREFIX + r"(\d+)", name)))


def close_windows(pid: int) -> bool:
    """Sends WM_CLOSE to the process's visible windows, as their close buttons do; false when it has none."""
    found = []

    def each(hwnd, _):
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(WINDOW_CALLBACK(each), 0)
    for hwnd in found:
        user32.PostMessageW(hwnd, 0x0010, 0, 0)
    return bool(found)


def close_launched():
    """On the way out: viewers this server launched are closed as their window's close button does, logging out.
    (uv runs this server in a job object, so whatever is still running when it exits is ended without that.)"""
    for pid, (process, _) in launched.items():
        if process.poll() is None and close_windows(pid):
            try:
                process.wait(20)
            except subprocess.TimeoutExpired:
                pass


def iso(seconds: float) -> str:
    return datetime.fromtimestamp(seconds, timezone.utc).isoformat(timespec="seconds")


def tail(path: Path, lines: int, grep: str | None = None) -> list[str]:
    try:
        text = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return []
    if grep:
        pattern = re.compile(grep, re.IGNORECASE)
        text = [line for line in text if pattern.search(line)]
    return text[-lines:]


class Connection(asyncio.Protocol):
    """One line of JSON each way; replies matched to requests by id."""

    def __init__(self):
        self.buffer = b""
        self.pending: dict[int, asyncio.Future] = {}
        self.hello = asyncio.get_running_loop().create_future()
        self.lost = False

    def data_received(self, data: bytes):
        *lines, self.buffer = (self.buffer + data).split(b"\n")
        for line in lines:
            try:
                message = json.loads(line)
            except ValueError:
                continue
            if "hello" in message:
                if not self.hello.done():
                    self.hello.set_result(message["hello"])
            elif (future := self.pending.pop(message.get("id"), None)) and not future.done():
                future.set_result(message)

    def connection_lost(self, exc):
        self.lost = True
        for future in [*self.pending.values(), self.hello]:
            if not future.done():
                future.set_exception(ConnectionResetError("The viewer closed its agent pipe"))
        self.pending.clear()


class Viewer:
    def __init__(self, pid: int, process: subprocess.Popen | None = None, log: Path | None = None):
        self.pid, self.process, self.log = pid, process, log
        self.connection: Connection | None = None
        self.transport = None
        self.hello: dict = {}
        self.ids = itertools.count(1)

    @property
    def alive(self) -> bool:
        return self.connection is not None and not self.connection.lost

    async def connect(self, timeout: float):
        loop = asyncio.get_running_loop()
        deadline = time.monotonic() + timeout
        while True:
            try:
                # asyncio retries a busy pipe for ever, so a pipe another client holds needs a limit of its own.
                self.transport, self.connection = await asyncio.wait_for(
                    loop.create_pipe_connection(Connection, PIPE_DIR + PIPE_PREFIX + str(self.pid)), max(1.0, deadline - time.monotonic()))
                break
            except TimeoutError:
                raise PrismError(f"Viewer {self.pid}: another client holds its agent pipe (another agent session's server, "
                                 "which that session must end or detach)")
            except OSError as error:
                if exit_code(self.pid) is not None:
                    raise PrismError(self.gone())
                if time.monotonic() > deadline:
                    busy = getattr(error, "winerror", None) == 231
                    raise PrismError(f"Viewer {self.pid}: " + ("another client holds its agent pipe" if busy else
                                     "its agent pipe did not open (is Dev > Agent control on?)"))
                await asyncio.sleep(0.25)
        self.hello = await asyncio.wait_for(self.connection.hello, 10)
        if self.hello.get("protocol") != PROTOCOL:
            self.transport.close()
            raise PrismError(f"Viewer {self.pid} speaks agent protocol {self.hello.get('protocol')}, this server {PROTOCOL}")

    def gone(self) -> str:
        """What is known about a viewer whose pipe went away."""
        code = exit_code(self.pid)
        if code is None:
            return f"Viewer {self.pid} closed its agent pipe but is still running (Agent control turned off?)"
        parts = [f"Viewer {self.pid} exited with code {code} (0x{code & 0xFFFFFFFF:08X})."]
        dump = Path(os.environ.get("LOCALAPPDATA", "")) / "CrashDumps" / f"prism.exe.{self.pid}.dmp"
        if dump.exists():
            parts.append(f"Crash dump: {dump}")
        fatal = [line for line in tail(ROOT / "build" / "fatal-errors.log", 200) if str(self.pid) in line]
        if fatal:
            parts.append("fatal-errors.log: " + fatal[-1])
        if self.log:
            parts.append(f"Log {self.log}, last lines:\n" + "\n".join(tail(self.log, 15)))
        parts.append("crash_report gathers the rest (dump, Application Error event, session evidence).")
        return "\n".join(parts)

    async def call(self, method: str, params: dict | None = None, timeout: float = 70) -> Any:
        if not self.alive:
            raise PrismError(self.gone())
        request = next(self.ids)
        future = asyncio.get_running_loop().create_future()
        self.connection.pending[request] = future
        self.transport.write((json.dumps({"id": request, "method": method, "params": params or {}}) + "\n").encode())
        try:
            message = await asyncio.wait_for(future, timeout)
        except TimeoutError:
            self.connection.pending.pop(request, None)
            raise PrismError(f"{method}: no reply from the viewer in {timeout:g} s")
        except ConnectionResetError:
            await asyncio.sleep(0.5)
            raise PrismError(self.gone())
        if "error" in message:
            error = message["error"]
            text = f"{error.get('code')}: {error.get('message')}"
            if "last" in error:
                text += f" (last seen: {json.dumps(error['last'])})"
            raise PrismError(text)
        return message.get("result")


current: Viewer | None = None
launched: dict[int, tuple[subprocess.Popen, Path]] = {}
launch_args: dict[int, list[str]] = {}  # what each launched viewer was started with, for viewer_restart
last_pid: int | None = None  # the last viewer talked to, for crash_report after it has gone


async def viewer() -> Viewer:
    """The viewer this server talks to, attaching to the only one listening when there is no current one."""
    global current
    if current and current.alive:
        return current
    if current:
        message, current = current.gone(), None
        raise PrismError(message)
    pids = listening()
    if len(pids) != 1:
        raise PrismError("No viewer is listening: call viewer_launch, or turn on Dev > Agent control in a running viewer."
                         if not pids else f"Several viewers are listening ({pids}); choose one with viewer_attach.")
    global last_pid
    current = Viewer(pids[0], *launched.get(pids[0], (None, None)))
    await current.connect(5)
    last_pid = current.pid
    return current


mcp = FastMCP("prism", instructions=(
    "Drives the Prism Second Life viewer in this repository. Positions are Second Life region coordinates: metres, "
    "x east, y north, z up. Start with viewer_status; viewer_launch starts the viewer if none is running. "
    "A performance claim needs a capture: capture_start/capture_stop record what F4 records (doc/performance/captures.md)."))

Seconds = Annotated[float, Field(description="Seconds to wait at most")]
Vector = Annotated[list[float], Field(min_length=3, max_length=3, description="[x, y, z] in region metres, z up")]


@mcp.tool()
async def viewer_status() -> dict:
    """Viewers with an open agent pipe, and the state of the one this server talks to: renderer, view size, VSync,
    frame rate, session, capture. `stale` is true when prism.exe on disk was built after the running viewer started."""
    out: dict[str, Any] = {"listening": listening(), "exe": str(EXE)}
    if EXE.exists():
        out["exe_built"] = iso(EXE.stat().st_mtime)
    try:
        v = await viewer()
    except PrismError as error:
        out["attached"] = None
        out["note"] = str(error)
        return out
    status = await v.call("viewer.status")
    status["exe"] = v.hello.get("exe")
    if (since := started(v.pid)) is not None:
        status["started"] = iso(since)
        status["stale"] = Path(status["exe"] or EXE).exists() and Path(status["exe"] or EXE).stat().st_mtime > since
    status["launched_here"] = v.pid in launched
    out["attached"] = status
    return out


@mcp.tool()
async def viewer_launch(
        args: Annotated[list[str] | None, Field(description='Extra command-line arguments, e.g. ["--direct"] or ["--no-render-thread"]')] = None,
        width: Annotated[int | None, Field(description="Window client width in pixels (with height)")] = None,
        height: Annotated[int | None, Field(description="Window client height in pixels (with width)")] = None,
        allow_second: Annotated[bool, Field(description="Start one even though another viewer is listening")] = False,
        timeout_s: Seconds = 60) -> dict:
    """Starts build/release/Release/prism.exe with --agent-control and returns once its agent pipe answers. Its output
    goes to build/agent/viewer-<UTC time>.log (viewer_log). It opens at the login screen, and closes (logging out)
    when this server shuts down, at the end of the agent's session."""
    global current
    if not EXE.exists():
        raise PrismError(f"{EXE} does not exist; build first (build.bat --no-pause)")
    others = listening()
    if others and not allow_second:
        raise PrismError(f"A viewer is already listening ({others}); use it, quit it, or pass allow_second")
    extra = [*(args or [])] + (["--view-size", str(width), str(height)] if width and height else [])
    # --no-activate: the window opens without taking the keyboard from whoever has it.
    command = [str(EXE), "--agent-control", "--no-activate", *extra]
    AGENT_DIR.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
    log_path = AGENT_DIR / f"viewer-{stamp}.log"
    with open(log_path, "wb") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
    launched[process.pid] = (process, log_path)
    launch_args[process.pid] = extra
    v = Viewer(process.pid, process, log_path)
    global last_pid
    last_pid = process.pid
    await v.connect(timeout_s)
    current = v
    return {"pid": process.pid, "log": str(log_path), "command": command[1:], "hello": v.hello}


@mcp.tool()
async def viewer_attach(pid: Annotated[int, Field(description="Process id from viewer_status's `listening`")]) -> dict:
    """Talks to this viewer from now on (one whose Agent control was turned on from the Dev menu, say)."""
    global current
    v = Viewer(pid, *launched.get(pid, (None, None)))
    await v.connect(5)
    if current and current.alive and current.transport:
        current.transport.close()
    global last_pid
    current, last_pid = v, pid
    return {"pid": pid, "hello": v.hello}


@mcp.tool()
async def viewer_quit(force: Annotated[bool, Field(description="End the process if it has not closed by the timeout (only one this server launched)")] = False,
                      timeout_s: Seconds = 30) -> dict:
    """Closes the viewer as its window's close button does (logging out), and waits for the process to end."""
    global current
    v = await viewer()
    await v.call("viewer.quit")
    deadline = time.monotonic() + timeout_s
    while (code := exit_code(v.pid)) is None and time.monotonic() < deadline:
        await asyncio.sleep(0.25)
    if code is None and force and v.pid in launched:
        launched[v.pid][0].kill()
        await asyncio.sleep(1)
        code = exit_code(v.pid)
    current = None
    launched.pop(v.pid, None)
    if code is None:
        raise PrismError(f"Viewer {v.pid} is still running after {timeout_s:g} s")
    return {"pid": v.pid, "exit_code": code}


@mcp.tool()
async def viewer_log(lines: Annotated[int, Field(ge=1, le=500)] = 40,
                     grep: Annotated[str | None, Field(description="Only lines matching this regular expression")] = None,
                     pid: Annotated[int | None, Field(description="A viewer this server launched; default the current one")] = None) -> dict:
    """The last lines of what a viewer this server launched printed (stdout and stderr)."""
    pid = pid or (current.pid if current else None) or (max(launched) if launched else None)
    if pid not in launched:
        raise PrismError("Only the output of viewers this server launched is kept")
    path = launched[pid][1]
    return {"pid": pid, "log": str(path), "lines": tail(path, lines, grep)}


@mcp.tool()
async def session_status() -> dict:
    """Login state (offline, authenticating, mfa, tos, critical, connecting, online, logging_out, failed), the failure
    if any, the region, and the avatar's position in it."""
    return await (await viewer()).call("session.status")


@mcp.tool()
async def login(account: Annotated[str | None, Field(description="A saved login's name as session_status lists it; default the one the login screen fills in")] = None,
                start: Annotated[Literal["last", "home"], Field(description="Where to arrive")] = "last",
                timeout_s: Annotated[float, Field(ge=5, le=300)] = 120) -> dict:
    """Logs in with a login saved in the viewer (only those: there is no password parameter) and returns once the
    avatar is in the region. Returns early at mfa, tos or critical: the person answers those in the viewer."""
    params: dict[str, Any] = {"start": start, "timeout_s": timeout_s}
    if account:
        params["account"] = account
    return await (await viewer()).call("session.login", params, timeout=timeout_s + 10)


@mcp.tool()
async def logout() -> dict:
    """Logs out, as the Log out button does, and returns once the viewer is offline. The viewer stays open."""
    return await (await viewer()).call("session.logout")


@mcp.tool()
async def screenshot(ui: Annotated[bool, Field(description="Include the interface; default the 3D scene alone")] = False,
                     max_edge: Annotated[int, Field(ge=256, le=4096, description="Longest side of the image returned, in pixels")] = 1568):
    """Takes the next frame as a picture and returns it, scaled to max_edge, with the path of the full-size PNG in
    build/agent/pictures/. Refused while a capture records (the readback stalls a frame)."""
    result = await (await viewer()).call("picture.take", {"ui": ui}, timeout=30)
    bitmap = Path(result["path"])
    full = bitmap.with_suffix(".png")
    with PILImage.open(bitmap) as picture:
        picture = picture.convert("RGB")
    picture.save(full, optimize=False)
    bitmap.unlink(missing_ok=True)
    scaled = picture.copy()
    scaled.thumbnail((max_edge, max_edge), PILImage.Resampling.LANCZOS)
    buffer = io.BytesIO()
    scaled.save(buffer, "JPEG", quality=88)
    info = {"path": str(full), "width": result["width"], "height": result["height"], "returned": list(scaled.size)}
    return [Image(data=buffer.getvalue(), format="jpeg"), json.dumps(info)]


@mcp.tool()
async def settings_list(filter: Annotated[str | None, Field(description="Only keys containing this text, e.g. shadows or clouds")] = None) -> dict:
    """Every Graphics setting by the preference key Settings saves it under: kind (number, bool, choice), `value` in
    effect now, `user_value` (the person's own), range or choices, and `overridden` when this agent set it."""
    return {"settings": await (await viewer()).call("settings.list", {"filter": filter} if filter else {})}


@mcp.tool()
async def settings_set(values: Annotated[dict[str, Any], Field(description='Keys from settings_list and their values, e.g. {"graphics.draw_distance": 256, "graphics.temporal_aa": true}')],
                       persist: Annotated[bool, Field(description="Change the person's own settings (saved, shown in Settings) instead of overriding them for now")] = False) -> dict:
    """Changes graphics settings. By default an override: in effect at once, never saved, shown nowhere in Settings,
    and gone when this server disconnects or settings_reset clears it. Captures record overrides in their manifest.
    All values are checked before any is applied. graphics.render_thread can only be overridden."""
    return await (await viewer()).call("settings.set", {"values": values, "persist": persist})


@mcp.tool()
async def settings_reset(keys: Annotated[list[str] | None, Field(description="Keys to stop overriding; default all")] = None) -> dict:
    """Drops this agent's setting overrides, so the person's own settings apply again."""
    return await (await viewer()).call("settings.reset", {"keys": keys} if keys is not None else {})


@mcp.tool()
async def camera_get() -> dict:
    """The camera as drawn: position, forward vector, compass heading (0 north, 90 east) and pitch in degrees, draw
    distance, and mode (avatar: following the avatar; free: orbiting a point; held: put there by camera_set; fly)."""
    return await (await viewer()).call("camera.get")


@mcp.tool()
async def camera_set(position: Vector,
                     look_at: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Point to face, region metres")] = None,
                     heading_deg: Annotated[float | None, Field(description="Compass heading: 0 north, 90 east")] = None,
                     pitch_deg: Annotated[float | None, Field(ge=-89.9, le=89.9, description="Up positive")] = None,
                     fov_deg: Annotated[float | None, Field(ge=1, le=140, description="Vertical field of view while held; default the person's")] = None) -> dict:
    """Moves the camera there at once and holds it: it stops following the avatar until camera_release, or until the
    person at the viewer moves the camera. Give look_at, or heading and pitch; without either the direction is kept."""
    params: dict[str, Any] = {"position": position}
    if fov_deg is not None:
        params["fov_deg"] = fov_deg
    if look_at is not None:
        params["look_at"] = look_at
    if heading_deg is not None:
        params["heading_deg"] = heading_deg
    if pitch_deg is not None:
        params["pitch_deg"] = pitch_deg
    return await (await viewer()).call("camera.set", params)


@mcp.tool()
async def camera_release() -> dict:
    """Lets the camera follow the avatar again."""
    return await (await viewer()).call("camera.release")


@mcp.tool()
async def capture_start(seconds: Annotated[float, Field(ge=1, le=600, description="Length of the capture")] = 15) -> dict:
    """Starts a performance capture, as F4 does. It stops by itself after `seconds`; capture_stop ends it sooner and
    returns its results. Captures go to build/performance/<timestamp>/ (fields: doc/performance/captures.md)."""
    return await (await viewer()).call("capture.start", {"seconds": seconds})


def headline(directory: Path) -> dict:
    out: dict[str, Any] = {"directory": str(directory)}
    try:
        summary = json.loads((directory / "summary.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        out["summary_error"] = str(error)
        return out
    statistics = summary.get("statistics", {})
    out["frames"] = summary.get("frames")
    for key in ("frame_interval_ms", "cpu_app_prepare_ms", "cpu_renderer_pre_present_ms", "gpu_renderer_ms", "cpu_present_ms", "draw_prepare_ms"):
        if key in statistics:
            out[key] = {k: statistics[key].get(k) for k in ("median", "p95", "p99", "max")}
    try:
        manifest = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
        out["conditions"] = {k: manifest[k] for k in ("viewport", "vsync", "source", "render_thread", "draw_distance", "max_full_avatars") if k in manifest}
    except (OSError, ValueError):
        pass
    return out


@mcp.tool()
async def capture_stop(timeout_s: Seconds = 120) -> dict:
    """Stops the capture that is recording (or waits for the one saving) and returns its folder, frame count, the
    median/p95/p99/max of the main frame timings, and the conditions it ran under. Full data: summary.json, frames.csv."""
    result = await (await viewer()).call("capture.stop", timeout=timeout_s)
    return headline(Path(result["directory"]))


@mcp.tool()
async def teleport(to: Annotated[str, Field(description='A SLURL, "Region Name/x/y/z", or "home"')],
                   timeout_s: Annotated[float, Field(ge=5, le=300)] = 90) -> dict:
    """Teleports the avatar and returns once it has arrived (region and position), or the simulator's reason if it
    refused. Estates can refuse; a failure also shows the person its usual dialog."""
    return await (await viewer()).call("teleport", {"to": to, "timeout_s": timeout_s}, timeout=timeout_s + 10)


@mcp.tool()
async def wait_for(condition: Annotated[str, Field(description='"settled" (loading finished), "online" (in the world), or "frames:N"')],
                   timeout_s: Annotated[float, Field(ge=1, le=300)] = 60,
                   quiet_s: Annotated[float, Field(ge=0, le=60, description="settled: how long nothing may change")] = 3) -> dict:
    """Waits for a condition. "settled" is what a comparable capture needs: no fetch, decode or world-worker queue and
    the ready counts unchanged for quiet_s (assets that stay pending are listed, not waited out). On timeout the error
    says what was still busy."""
    return await (await viewer()).call("wait.for", {"condition": condition, "timeout_s": timeout_s, "quiet_s": quiet_s}, timeout=timeout_s + 10)


@mcp.tool()
async def window_set(width: Annotated[int, Field(ge=64, le=8192)], height: Annotated[int, Field(ge=64, le=8192)]) -> dict:
    """Sets the window's client area (the viewport) in pixels; captures compare only at the same viewport. Leaves full
    screen and maximised first. The size is not remembered for the person's next launch."""
    return await (await viewer()).call("window.set", {"width": width, "height": height})


SPOTS = ROOT / "tools" / "spots"


def spot_path(name: str) -> Path:
    """A saved spot by name (tools/spots/<name>.json), or a path to one, such as the saved camera poses under
    doc/performance/artifacts/."""
    if re.fullmatch(r"[\w .-]+", name) and not name.endswith(".json"):
        return SPOTS / f"{name}.json"
    path = Path(name)
    return path if path.is_absolute() else ROOT / path


def read_spot(path: Path) -> dict:
    data = json.loads(path.read_text(encoding="utf-8"))
    if "position_global" in data:  # the old viewer's camera poses (doc/performance/artifacts/*-camera.json)
        origin = data.get("region_origin_global", [0, 0, 0])
        position = [data["position_global"][i] - origin[i] for i in range(3)]
        return {"region": data["region"], "camera": {"position": position, "forward": data["forward"]},
                "view": [data["width"], data["height"]] if "width" in data else None, "avatar": None}
    return data


@mcp.tool()
async def spot_save(name: Annotated[str, Field(pattern=r"^[\w .-]+$", description="Letters, digits, spaces, dots, dashes")]) -> dict:
    """Saves where the avatar and camera are now, and the viewport, as tools/spots/<name>.json, for spot_go to return
    to: the same spot, view and window for comparable captures and pictures."""
    v = await viewer()
    session = await v.call("session.status")
    if not session.get("online"):
        raise PrismError("Log in first: a spot is a place in a region")
    camera = await v.call("camera.get")
    status = await v.call("viewer.status")
    spot = {"region": session.get("region"), "avatar": session.get("position"),
            "camera": {"position": camera["position"], "forward": camera["forward"]}, "view": status["view"],
            "saved": datetime.now(timezone.utc).isoformat(timespec="seconds")}
    SPOTS.mkdir(parents=True, exist_ok=True)
    path = SPOTS / f"{name}.json"
    path.write_text(json.dumps(spot, indent=2) + "\n", encoding="utf-8")
    return {"path": str(path), **spot}


@mcp.tool()
async def spot_list() -> dict:
    """Saved spots (tools/spots/), and the old viewer's saved camera poses that spot_go also takes by path."""
    spots = {p.stem: read_spot(p).get("region") for p in sorted(SPOTS.glob("*.json"))} if SPOTS.exists() else {}
    poses = [str(p.relative_to(ROOT)).replace("\\", "/") for p in sorted((ROOT / "doc" / "performance" / "artifacts").rglob("*camera*.json"))]
    return {"spots": spots, "camera_poses": poses}


@mcp.tool()
async def spot_go(name: Annotated[str, Field(description="A spot_save name, or a path to a camera pose JSON")],
                  settle: Annotated[bool, Field(description="Wait for loading to settle afterwards")] = False,
                  settle_timeout_s: Annotated[float, Field(ge=5, le=300)] = 120) -> dict:
    """Goes to a saved spot: teleports when the avatar is in another region or far from the spot, sets the viewport
    when one was saved, puts the camera there and holds it (camera_release lets it go), and can wait for loading to
    settle. Needs the viewer logged in."""
    path = spot_path(name)
    if not path.exists():
        raise PrismError(f"No spot {name} ({path}); spot_list names them")
    spot = read_spot(path)
    v = await viewer()
    session = await v.call("session.status")
    if not session.get("online"):
        raise PrismError("Log in first")
    done: dict[str, Any] = {"spot": str(path)}
    target = spot.get("avatar") or spot["camera"]["position"]
    here = session.get("position") or [1e9, 1e9, 1e9]
    far = sum((here[i] - target[i]) ** 2 for i in range(2)) ** 0.5 > 32
    if (session.get("region") or "").lower() != (spot.get("region") or "").lower() or far:
        x, y = (min(max(target[i], 0), 255) for i in range(2))
        done["teleport"] = await v.call("teleport", {"to": f"{spot['region']}/{x:.0f}/{y:.0f}/{max(target[2], 0):.0f}", "timeout_s": 120}, timeout=130)
    if spot.get("view"):
        status = await v.call("viewer.status")
        if status["view"] != spot["view"]:
            done["window"] = await v.call("window.set", {"width": spot["view"][0], "height": spot["view"][1]})
    position, forward = spot["camera"]["position"], spot["camera"]["forward"]
    done["camera"] = await v.call("camera.set", {"position": position, "look_at": [position[i] + forward[i] for i in range(3)]})
    if settle:
        done["settled"] = await v.call("wait.for", {"condition": "settled", "timeout_s": settle_timeout_s}, timeout=settle_timeout_s + 10)
    return done


@mcp.tool()
async def capture_run(seconds: Annotated[float, Field(ge=1, le=120)] = 15,
                      settle: Annotated[bool, Field(description="Wait for loading to settle before recording")] = True,
                      settle_timeout_s: Annotated[float, Field(ge=5, le=180)] = 120) -> dict:
    """Waits for loading to settle (unless settle is false), records a capture of `seconds`, and returns what
    capture_stop does. For an A/B comparison, alternate runs of each side at the same spot and compare the pairs."""
    v = await viewer()
    out: dict[str, Any] = {}
    if settle:
        out["settled"] = await v.call("wait.for", {"condition": "settled", "timeout_s": settle_timeout_s}, timeout=settle_timeout_s + 10)
    await v.call("capture.start", {"seconds": seconds})
    await asyncio.sleep(seconds + 0.5)
    result = await v.call("capture.stop", timeout=120)
    return {**out, **headline(Path(result["directory"]))}


def capture_dir(name: str) -> Path:
    root = ROOT / "build" / "performance"
    if name in ("latest", "previous"):
        found = sorted(p for p in root.iterdir() if (p / "summary.json").exists())
        if len(found) < (2 if name == "previous" else 1):
            raise PrismError("Not enough captures in build/performance")
        return found[-1] if name == "latest" else found[-2]
    path = Path(name)
    path = path if path.is_absolute() else (root / name if (root / name).exists() else ROOT / name)
    if not (path / "summary.json").exists():
        raise PrismError(f"No capture at {path}")
    return path


COUNTS = ("avatars", "instances", "main_visible_instances", "draws", "impostor_full", "pending_resources", "world_input_queued")


def count_medians(directory: Path) -> dict:
    import csv, statistics
    try:
        with open(directory / "frames.csv", newline="", encoding="utf-8") as file:
            rows = list(csv.DictReader(file))
    except OSError:
        return {}
    out = {}
    for key in COUNTS:
        values = [float(r[key]) for r in rows if r.get(key) not in (None, "")]
        if values:
            out[key] = statistics.median(values)
    return out


def flatten(value: Any, prefix: str = "") -> dict:
    if isinstance(value, dict):
        out = {}
        for key, item in value.items():
            out.update(flatten(item, f"{prefix}{key}."))
        return out
    return {prefix[:-1]: value}


@mcp.tool()
async def capture_compare(a: Annotated[str, Field(description='Capture folder name or path, or "previous"')],
                          b: Annotated[str, Field(description='Capture folder name or path, or "latest"')]) -> dict:
    """Compares two captures: medians of the main timings and every timing whose median moved by 0.05 ms or more, b
    against a; median scene counts from frames.csv; and every manifest difference (settings, viewport, VSync, build
    files, agent overrides): what was not controlled. Report medians and those differences."""
    da, db = capture_dir(a), capture_dir(b)
    sa = json.loads((da / "summary.json").read_text(encoding="utf-8"))
    sb = json.loads((db / "summary.json").read_text(encoding="utf-8"))
    ta, tb = sa.get("statistics", {}), sb.get("statistics", {})
    main = ("frame_interval_ms", "cpu_app_prepare_ms", "cpu_renderer_pre_present_ms", "gpu_renderer_ms", "cpu_present_ms")
    timings, moved = {}, []
    for key in sorted(set(ta) & set(tb)):
        if not key.endswith("_ms"):
            continue
        ma, mb = ta[key].get("median"), tb[key].get("median")
        if ma is None or mb is None:
            continue
        row = {"a": round(ma, 4), "b": round(mb, 4), "delta": round(mb - ma, 4)}
        if ma >= 0.01:
            row["percent"] = round((mb - ma) / ma * 100, 1)
        if key in main:
            row["p99"] = [ta[key].get("p99"), tb[key].get("p99")]
            timings[key] = row
        elif abs(mb - ma) >= 0.05:
            moved.append((abs(mb - ma), key, row))
    moved.sort(reverse=True)
    ca, cb = count_medians(da), count_medians(db)
    ma_, mb_ = flatten(json.loads((da / "manifest.json").read_text(encoding="utf-8"))), flatten(json.loads((db / "manifest.json").read_text(encoding="utf-8")))
    ignore = re.compile(r"^(timestamp_utc|elapsed_seconds|expected_frames|saved_frames|files\..*|camera_start(\..*)?|timing_contract\..*|gpu_stage_bits\..*)$")
    differences, build = {}, 0
    for key in sorted(set(ma_) | set(mb_)):
        if ignore.match(key) or ma_.get(key) == mb_.get(key):
            continue
        if key.startswith("build."):
            build += 1
            continue
        differences[key] = [ma_.get(key), mb_.get(key)]
    if build:
        differences["build"] = f"{build} fingerprinted files differ"
    camera = [ma_.get("camera_start"), mb_.get("camera_start")]
    return {"a": str(da), "b": str(db), "frames": [sa.get("frames"), sb.get("frames")], "main": timings,
            "moved": {key: row for _, key, row in moved[:15]},
            "counts": {k: [ca.get(k), cb.get(k)] for k in COUNTS if k in ca or k in cb},
            "camera_start": camera if camera[0] != camera[1] else "same",
            "manifest_differences": dict(list(differences.items())[:80])}


@mcp.tool()
async def sample_threads(seconds: Annotated[float, Field(ge=2, le=60)] = 10) -> dict:
    """Samples the viewer's busiest threads for `seconds` with tools/sample_threads.py and returns where they spend
    their time, including in or waiting for the heap: for when a capture says a thread is slow but not why. The full
    report is saved under build/agent/samples/."""
    v = await viewer()
    command = [sys.executable, str(ROOT / "tools" / "sample_threads.py"), str(v.pid), "--seconds", str(seconds)]
    # Never the server's own stdin, which is the MCP connection: a child waiting on it hangs (undname.exe did).
    process = await asyncio.create_subprocess_exec(*command, cwd=ROOT, stdin=asyncio.subprocess.DEVNULL,
                                                   stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
    try:
        output, _ = await asyncio.wait_for(process.communicate(), seconds + 90)
    except TimeoutError:
        process.kill()
        raise PrismError("sample_threads.py did not finish")
    text = output.decode("utf-8", errors="replace")
    folder = AGENT_DIR / "samples"
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f"{datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}-{v.pid}.txt"
    path.write_text(text, encoding="utf-8")
    lines = text.splitlines()
    return {"pid": v.pid, "exit_code": process.returncode, "report": str(path), "lines": lines[:160],
            "truncated": max(0, len(lines) - 160)}


@mcp.tool()
async def crash_report(pid: Annotated[int | None, Field(description="Default: the last viewer this server launched or talked to")] = None) -> dict:
    """What is known about a viewer that ended: exit code, its crash dump, its fatal-errors.log entry, the Windows
    Application Error event with the fault offset, the last rows of build/session-evidence.jsonl, and the end of its
    log. Reading a dump without a PDB: see the crash-dump notes in the project memory."""
    pid = pid or (current.pid if current else None) or last_pid
    if not pid:
        raise PrismError("Which viewer? Pass its pid")
    out: dict[str, Any] = {"pid": pid}
    code = launched[pid][0].poll() if pid in launched else exit_code(pid)
    out["running"] = code is None
    if code is not None and code != -1:
        out["exit_code"] = code
        out["exit_code_hex"] = f"0x{code & 0xFFFFFFFF:08X}"
    dump = Path(os.environ.get("LOCALAPPDATA", "")) / "CrashDumps" / f"prism.exe.{pid}.dmp"
    if dump.exists():
        out["crash_dump"] = {"path": str(dump), "bytes": dump.stat().st_size, "written": iso(dump.stat().st_mtime)}
    # Pids come round again: only entries from the last day count.
    since = datetime.now(timezone.utc).timestamp() - 86400
    def recent(line: str) -> bool:
        try:
            return datetime.strptime(line[:20], "%Y-%m-%d %H:%M:%SZ").replace(tzinfo=timezone.utc).timestamp() >= since
        except ValueError:
            return False
    fatal = [line for line in tail(ROOT / "build" / "fatal-errors.log", 500) if f"pid {pid}:" in line and recent(line)]
    if fatal:
        out["fatal_errors"] = fatal[-3:]
    script = ("Get-WinEvent -FilterHashtable @{LogName='Application';Id=1000;StartTime=(Get-Date).AddDays(-7)} -ErrorAction SilentlyContinue | "
              f"Where-Object {{ $_.Message -match 'prism.exe' -and $_.Message -match '0x{pid:x}\\b' }} | Select-Object -First 1 -ExpandProperty Message")
    try:
        event = (await asyncio.to_thread(subprocess.run, ["powershell", "-NoProfile", "-Command", script], stdin=subprocess.DEVNULL,
                                         capture_output=True, text=True, timeout=30)).stdout.strip()
        if event:
            out["application_error"] = event[:1200]
    except (OSError, subprocess.TimeoutExpired):
        pass
    # The session's state rows: when it went offline or failed, and why (protocol_site names the line that ended a circuit).
    states = []
    for line in tail(ROOT / "build" / "session-evidence.jsonl", 3000):
        try:
            row = json.loads(line)
        except ValueError:
            continue
        if row.get("kind") == "state":
            states.append({k: row[k] for k in ("generation", "elapsed_ms", "state", "failure", "detail", "protocol_site") if k in row})
    if states:
        out["session_states"] = states[-4:]
    if pid in launched:
        out["log_tail"] = tail(launched[pid][1], 20)
    return out


@mcp.tool()
async def object_at(x: Annotated[int, Field(ge=0, description="Window pixels from the left, at full size (a screenshot's `width` scale)")],
                    y: Annotated[int, Field(ge=0, description="Window pixels from the top")]) -> dict:
    """What is under a pixel of the window, by the camera's own pick (as Alt+click uses): the point hit in region
    coordinates and its distance from the camera, and whether it is terrain, a world object (with its id and local id,
    for the person or the simulator to look up), or an avatar or attachment."""
    return await (await viewer()).call("object.at", {"x": x, "y": y})


@mcp.tool()
async def world_freeze(on: bool) -> dict:
    """Photo tools' Freeze world: holds animations, avatars and moving objects still, so pictures taken before and
    after a change match."""
    return await (await viewer()).call("world.freeze", {"on": on})


@mcp.tool()
async def dev_actions() -> dict:
    """The Dev menu's actions, by the names dev_run takes."""
    return await (await viewer()).call("dev.actions")


@mcp.tool()
async def dev_run(name: Annotated[str, Field(description="A name from dev_actions")]) -> dict:
    """Runs a Dev menu action, as clicking it does."""
    return await (await viewer()).call("dev.run", {"name": name})


@mcp.tool()
async def rlv_command(object: Annotated[str, Field(description="A short name for the object that speaks (or a UUID)")] = "object",
                      text: Annotated[str, Field(description="What it says: \"@detach=n,sendchat=n\". {name} in it is another object's id")] = "",
                      line: Annotated[str, Field(description="Instead of the two: a line of the script language in src/rlv_script.h, such as \"wait 11\", \"absent collar\", \"ask held sendchat\" or \"state\"")] = "") -> dict:
    """Gives an RLV command as a scripted object would, in a viewer without a session (a test scene), and returns the
    changes, answers and results. Refused where there is a session: nothing here can pass for a logged-in person's object."""
    params = {"line": line} if line else {"object": object, "text": text}
    return await (await viewer()).call("rlv.command", params)


@mcp.tool()
async def rlv_state() -> dict:
    """What objects hold over RLV, in a viewer without a session: each object with its entries as given."""
    return await (await viewer()).call("rlv.state")


def scene_index() -> list[dict]:
    """The test scenes in data/scenes, in the order the viewer lists them."""
    scenes = []
    for path in SCENES.glob("*.json"):
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if not (SCENES / str(data.get("events", ""))).exists():
            continue
        views = [{key: view[key] for key in ("name", "label", "note", "position", "look_at", "fov", "settings") if key in view}
                 for view in data.get("views", [])]
        scene = {"name": path.stem, "title": data.get("title", path.stem), "order": data.get("order", 1000), "views": views}
        for key in ("size", "water", "day_position", "sun", "settings"):
            if data.get(key) is not None:
                scene[key] = data[key]
        scenes.append(scene)
    return sorted(scenes, key=lambda s: (s["order"], s["name"]))


def find_scene(name: str, view: str | None) -> dict:
    scene = next((s for s in scene_index() if s["name"] == name), None)
    if not scene:
        raise PrismError(f"No test scene {name!r}; scene_list names them (python tools/test_scenes.py writes them)")
    if view and not any(v["name"] == view for v in scene["views"]):
        raise PrismError(f"Scene {name} has no view {view!r}: {', '.join(v['name'] for v in scene['views'])}")
    return scene


@mcp.tool()
async def scene_list() -> dict:
    """Test scenes (doc/test-scenes.md): offline worlds of flat-coloured prims and terrain, each showing rendering
    features clearly, with named views (position, look_at, lens, settings, and a note on what to look for). No login.
    shadows: cascades and rings by distance, detail map, thin casters, terrain shadows on hills. lighting: ambient
    occlusion and screen-space GI (Cornell box, gaps, colour bounce, a lamp). ocean: sky, water, haze and fog."""
    return {"folder": str(SCENES), "scenes": scene_index()}


@mcp.tool()
async def scene_open(name: Annotated[str, Field(description="A scene from scene_list, e.g. shadows")],
                     view: Annotated[str | None, Field(description="One of its views; default its first")] = None,
                     width: Annotated[int | None, Field(description="Window client width when a viewer is started (with height)")] = None,
                     height: Annotated[int | None, Field(description="Window client height when a viewer is started (with width)")] = None,
                     timeout_s: Seconds = 60) -> dict:
    """Opens a test scene at one of its views, with the view's lens and settings (held until changed). A viewer
    started in a test scene switches in place; with no viewer listening one is started in the scene (viewer_launch's
    rules: its log, closed when this server ends). A viewer at the login screen or logged in is left alone: quit it
    first. Then screenshot, settings_set and camera_set work as anywhere; scene_open again changes the view."""
    find_scene(name, view)
    pids = listening()
    if not pids:
        launch = await viewer_launch(args=["--test-scene", name, *(["--test-view", view] if view else [])], width=width, height=height,
                                     timeout_s=timeout_s)
        return {"started": launch["pid"], "log": launch["log"], "scene": name, "view": view}
    v = await viewer()
    listed = await v.call("scene.list")
    if "open" not in listed:
        raise PrismError(f"Viewer {v.pid} is not in a test scene (it is at the login screen or logged in); quit it with viewer_quit, "
                         "then scene_open starts one in the scene")
    result = await v.call("scene.open", {"name": name, **({"view": view} if view else {})}, timeout=30)
    return {"pid": v.pid, **result}


@mcp.tool()
async def replay_render(frames: Annotated[int, Field(ge=2, le=5000)] = 240,
                        camera: Annotated[list[float] | None, Field(min_length=6, max_length=6, description="[x, y, z, fx, fy, fz]: position and facing in the replay's region metres, z up")] = None,
                        width: Annotated[int, Field(ge=64, le=8192)] = 1280,
                        height: Annotated[int, Field(ge=64, le=8192)] = 720,
                        args: Annotated[list[str] | None, Field(description='Graphics flags for the run, e.g. ["--taa"], ["--resolution-scale", "0.5"], ["--time-of-day", "sunset"]')] = None,
                        scene: Annotated[str | None, Field(description="A test scene from scene_list in place of fixtures/m3.events")] = None,
                        view: Annotated[str | None, Field(description="The test scene's view to render from (with its lens and settings)")] = None,
                        settings: Annotated[dict[str, Any] | None, Field(description='Graphics settings by settings_list key, e.g. {"graphics.sun_elevation": 10, "graphics.sun_heading": 90}')] = None,
                        fov_deg: Annotated[float | None, Field(ge=1, le=140, description="Vertical field of view")] = None,
                        max_edge: Annotated[int, Field(ge=256, le=4096)] = 1568,
                        timeout_s: Annotated[float, Field(ge=10, le=600)] = 180) -> list:
    """Renders the offline replay (fixtures/m3.events: terrain and prims, no login), or a test scene, with the current
    prism.exe and returns its last frame: the same frame every time, for checking a rendering change before and after a
    rebuild. It runs as a second process beside any viewer, without taking focus. The full-size PNG is under
    build/agent/replays/."""
    if view and not scene:
        raise PrismError("view needs scene")
    if scene:
        find_scene(scene, view)
    folder = AGENT_DIR / "replays"
    folder.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
    bitmap = folder / f"{stamp}.bmp"
    world = ["--test-scene", scene, *(["--test-view", view] if view else [])] if scene else ["--world-replay", str(ROOT / "fixtures" / "m3.events")]
    command = [str(EXE), *world, "--frames", str(frames), "--capture", str(bitmap),
               "--view-size", str(width), str(height), "--background", *(["--camera-local", *map(str, camera)] if camera else []),
               *[a for key, value in (settings or {}).items() for a in ("--set", f"{key}={json.dumps(value)}")],
               *(["--fov", f"{fov_deg:g}"] if fov_deg else []), *(args or [])]
    process = await asyncio.create_subprocess_exec(*command, cwd=ROOT, stdin=asyncio.subprocess.DEVNULL, stdout=asyncio.subprocess.PIPE,
                                                   stderr=asyncio.subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        output, _ = await asyncio.wait_for(process.communicate(), timeout_s)
    except TimeoutError:
        process.kill()
        raise PrismError(f"The replay did not finish in {timeout_s:g} s")
    text = output.decode("utf-8", errors="replace").splitlines()
    if process.returncode != 0 or not bitmap.exists():
        raise PrismError(f"The replay failed (exit code {process.returncode}):\n" + "\n".join(text[-20:]))
    full = bitmap.with_suffix(".png")
    with PILImage.open(bitmap) as picture:
        picture = picture.convert("RGB")
    picture.save(full)
    bitmap.unlink(missing_ok=True)
    picture.thumbnail((max_edge, max_edge), PILImage.Resampling.LANCZOS)
    buffer = io.BytesIO()
    picture.save(buffer, "JPEG", quality=88)
    info = {"path": str(full), "size": [width, height], "frames": frames, "arguments": command[1:], "exe_built": iso(EXE.stat().st_mtime)}
    return [Image(data=buffer.getvalue(), format="jpeg"), json.dumps(info)]


def builds_running() -> list[str]:
    try:
        listing = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=20).stdout
    except (OSError, subprocess.TimeoutExpired):
        return []
    names = {"cmake.exe", "msbuild.exe", "cl.exe", "link.exe"}
    return sorted({line.split('","')[0].strip('"') for line in listing.splitlines() if line.split('","')[0].strip('"').lower() in names})


async def build(timeout_s: float) -> dict:
    """cmake --build --preset release --target prism, alone: another build in the same tree collides with it."""
    running = await asyncio.to_thread(builds_running)
    if running:
        raise PrismError(f"Another build is running ({', '.join(running)}); try again when it has finished")
    log = AGENT_DIR / f"build-{datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}.log"
    process = await asyncio.create_subprocess_exec("cmake", "--build", "--preset", "release", "--target", "prism", cwd=ROOT,
                                                   stdin=asyncio.subprocess.DEVNULL, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
    try:
        output, _ = await asyncio.wait_for(process.communicate(), timeout_s)
    except TimeoutError:
        raise PrismError(f"The build is still running after {timeout_s:g} s; it was left to finish (log: {log})")
    text = output.decode("utf-8", errors="replace")
    log.write_text(text, encoding="utf-8")
    errors = sorted({line.strip() for line in text.splitlines() if re.search(r"\berror\b|\bLNK\d+", line)})
    return {"ok": process.returncode == 0, "log": str(log), "errors": errors[:30]}


@mcp.tool()
async def viewer_restart(rebuild: Annotated[bool, Field(description="Build prism.exe between quitting and starting")] = False,
                         restore: Annotated[bool, Field(description="Log back in with the same account and return to the same place and camera")] = True,
                         timeout_s: Annotated[float, Field(ge=60, le=1800, description="For the build")] = 900) -> dict:
    """Quits the viewer, optionally rebuilds prism.exe, starts it again with the arguments this server started it with
    (none for a viewer it only attached to), and with `restore` logs back in, teleports back and puts the camera back
    if an agent was holding it. A failed build leaves the viewer closed and returns the compiler's errors. A rebuild can
    take minutes; Codex needs tool_timeout_sec above it."""
    v = await viewer()
    session = await v.call("session.status")
    session.pop("saved_accounts", None)
    camera = await v.call("camera.get")
    args = launch_args.get(v.pid, [])
    out: dict[str, Any] = {"before": {"pid": v.pid, "session": session, "camera_mode": camera.get("mode")}}
    out["quit"] = await viewer_quit(timeout_s=60)
    if rebuild:
        out["build"] = await build(timeout_s)
        if not out["build"]["ok"]:
            return out
    out["launch"] = await viewer_launch(args=args, timeout_s=90)
    if not restore or not session.get("online"):
        return out
    out["login"] = await login(account=session.get("account"), timeout_s=180)
    position, region = session.get("position"), session.get("region")
    now = out["login"]
    if region and position and (now.get("region") != region or sum((now["position"][i] - position[i]) ** 2 for i in range(2)) ** 0.5 > 8):
        out["teleport"] = await teleport(to=f"{region}/{position[0]:.0f}/{position[1]:.0f}/{position[2]:.0f}", timeout_s=120)
    if camera.get("mode") == "held":
        p, f = camera["position"], camera["forward"]
        out["camera"] = await camera_set(position=p, look_at=[p[i] + f[i] for i in range(3)])
    return out


@mcp.tool()
async def ui_windows() -> dict:
    """The interface's windows on screen (Settings, Inventory, World Map, ...; also the top bar, the dock, the location
    bar and any open top menu), by id, with their rectangles in window pixels."""
    return await (await viewer()).call("ui.windows")


@mcp.tool()
async def ui_elements(window: Annotated[str, Field(description="An id from ui_windows, or any element's id")],
                      limit: Annotated[int, Field(ge=1, le=1000)] = 200) -> dict:
    """The controls inside a window, in order: tag, id, text, value (never a password), checked, disabled,
    selected, and `refused` on the ones an agent may not use. Rectangles are window pixels, to match screenshots."""
    return await (await viewer()).call("ui.elements", {"window": window, "limit": limit})


@mcp.tool()
async def ui_click(id: Annotated[str | None, Field(description="The element's id")] = None,
                   text: Annotated[str | None, Field(description="Or the visible text of a button or field, for controls without an id")] = None,
                   window: Annotated[str | None, Field(description="With text: only look inside this window")] = None) -> dict:
    """Clicks a control, as the mouse would: opens menus and windows, switches tabs, ticks boxes. Refused for whatever
    would act on the grid as the person (pay, buy, give, delete, send, wear, edit objects or inventory, answer offers)
    and for windows made of such controls; ui_elements marks them. Take a screenshot to see the result."""
    params = {k: v for k, v in (("id", id), ("text", text), ("window", window)) if v}
    return await (await viewer()).call("ui.click", params)


@mcp.tool()
async def ui_type(id: Annotated[str, Field(description="A field's id")],
                  text: str,
                  submit: Annotated[bool, Field(description="Press Enter in the field afterwards (refused for chat and direct messages)")] = False) -> dict:
    """Sets a text field's or a list's value, as typing or choosing would. Never a password field, nor a checkbox, slider or
    button; refuses what ui_click refuses."""
    return await (await viewer()).call("ui.type", {"id": id, "text": text, "submit": submit})


@mcp.tool()
async def chat_read(since: Annotated[int, Field(ge=0, description="Only lines after this serial (last_serial from a previous call)")] = 0,
                    limit: Annotated[int, Field(ge=1, le=500)] = 50) -> dict:
    """Local chat as the viewer shows it, newest last: who, what, channel, how long ago, and system or object lines.
    Read only: an agent cannot chat."""
    return await (await viewer()).call("chat.read", {"since": since, "limit": limit})


@mcp.tool()
async def metrics(seconds: Annotated[float, Field(ge=0.5, le=30, description="Window for the frame statistics")] = 5,
                  detail: Annotated[bool | None, Field(description="true turns on the resource monitor and adds its numbers; false turns it off again")] = None) -> dict:
    """Live numbers: frame rate and frame interval median/p99/max over the last `seconds`, scene object counts,
    avatars not drawn and why (`avatars.held`, the Asset streaming window's list), streaming queues (fetch, decode, world worker, meshes, and pending/ready/failed per asset type), the scene's
    own textures (`scene_textures`: records kept, pending, and `refused_*`, objects refused a record, which draw without, and `in_view`, a capture's texture_detail read live), draws and
    triangles (when the frame rate display has them), and process memory. With the resource monitor on (detail, or
    the person's Resource Monitor window), also its last half-second: the frame split into CPU and GPU parts and
    what limits it, processor use, video memory against budget, network, disk and the busiest threads. The monitor
    costs frame time while it runs, so turn it off (detail false) before a capture."""
    params: dict[str, Any] = {"seconds": seconds}
    if detail is not None:
        params["detail"] = detail
    return await (await viewer()).call("metrics", params)


if __name__ == "__main__":
    if "--check" in sys.argv:
        print("ok")
        sys.exit(0)
    try:
        mcp.run()
    finally:
        close_launched()
