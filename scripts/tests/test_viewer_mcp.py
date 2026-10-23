"""MCP protocol, real LEAP bridge transport, and benchmark recovery tests."""
from __future__ import annotations

import asyncio
from concurrent.futures import ThreadPoolExecutor
import io
import json
import llsd
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.request
import urllib.error
from unittest.mock import patch, PropertyMock

MCP_DIR = Path(__file__).resolve().parents[1] / "viewer_mcp"
sys.path.insert(0, str(MCP_DIR))
from leap_bridge import read_packet, write_packet
import viewer_client as vc


class FramingTests(unittest.TestCase):
    def test_binary_types_and_unicode(self):
        packet = {"pump": "reply", "data": {"text": "fog 🌫", "vector": [1.2, -2.3, 7], "flag": True}}
        stream = io.BytesIO()
        write_packet(stream, packet, binary=True)
        self.assertEqual(read_packet(io.BytesIO(stream.getvalue())), packet)

    def test_bad_lengths_and_truncation(self):
        for payload in (b"-1:x", b"9999999999:x", b"20000000:x", b"0:"):
            with self.assertRaises(ValueError):
                read_packet(io.BytesIO(payload))
        with self.assertRaises(EOFError):
            read_packet(io.BytesIO(b"12:short"))

    def test_partial_reads(self):
        class Partial(io.BytesIO):
            def read(self, n=-1):
                return super().read(min(n, 3))
        stream = io.BytesIO()
        packet = {"data": list(range(100))}
        write_packet(stream, packet)
        self.assertEqual(read_packet(Partial(stream.getvalue())), packet)


class BridgeTests(unittest.TestCase):
    def test_shader_rebuilding_mutations_share_long_timeout_and_cleanup(self):
        import queue
        from leap_bridge import LeapConnection
        for op in ("shaders_reload", "settings_set", "restore", "status"):
            source = io.BytesIO()
            write_packet(source, {"pump": "private-reply"})
            source.seek(0)
            connection = LeapConnection(source, io.BytesIO())
            with patch("leap_bridge.queue.Queue") as factory:
                factory.return_value.get.side_effect = queue.Empty
                with self.assertRaisesRegex(TimeoutError, "operation may still be running"):
                    connection.call({"op": op})
                bridge_timeout = factory.return_value.get.call_args.kwargs["timeout"]
                self.assertFalse(connection.pending)
            with patch.object(vc, "SESSION") as session, patch.object(vc.urllib.request, "build_opener") as opener:
                session.read_text.return_value = json.dumps({"port": 1234, "token": "test-only"})
                opener.return_value.open.return_value.__enter__.return_value = io.BytesIO(b'{}')
                self.assertEqual(vc.ViewerClient().call(op), {})
                client_timeout = opener.return_value.open.call_args.kwargs["timeout"]
            self.assertEqual(bridge_timeout, 45 if op == "status" else 150)
            self.assertGreater(client_timeout, bridge_timeout)

    def test_real_pipe_http_auth_roundtrip_and_eof_cleanup(self):
        with tempfile.TemporaryDirectory() as folder:
            session = Path(folder) / "connection.json"
            process = subprocess.Popen([sys.executable, str(MCP_DIR / "leap_bridge.py"), "--session-file", str(session)],
                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                write_packet(process.stdin, {"pump": "private-reply", "data": {"command": "private-command"}}, binary=True)
                deadline = time.monotonic() + 10
                while not session.exists() and time.monotonic() < deadline:
                    time.sleep(.05)
                self.assertTrue(session.exists())
                info = json.loads(session.read_text())
                url = f"http://127.0.0.1:{info['port']}/call"
                opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
                def request(token, body, origin=None):
                    headers = {"Authorization": "Bearer " + token, "Content-Type": "application/json"}
                    if origin: headers["Origin"] = origin
                    with opener.open(urllib.request.Request(url, json.dumps(body).encode(), headers), timeout=5) as result:
                        return json.load(result)
                with self.assertRaises(urllib.error.HTTPError) as error:
                    request("wrong", {"op": "status"})
                self.assertEqual(error.exception.code, 403)
                with self.assertRaises(urllib.error.HTTPError):
                    request(info["token"], {"op": "status"}, "http://evil.example")
                with self.assertRaises(urllib.error.HTTPError):
                    request(info["token"], {"op": "arbitrary_event"})
                with ThreadPoolExecutor() as executor:
                    for op, response in [("status", {"logged_in": True}), ("shaders_reload", {"reloaded": True}), ("shader_resources", {"schema_version": 1}), ("profile_samples", {"samples": [], "next_offset": 0})]:
                        result = executor.submit(request, info["token"], {"op": op})
                        # A real viewer requires notation, not binary, from child stdout.
                        packet = read_packet(process.stdout)
                        self.assertEqual(packet["pump"], "PrismAutomation")
                        self.assertEqual(packet["data"]["op"], op)
                        self.assertEqual(packet["data"]["reply"], "private-reply")
                        write_packet(process.stdin, {"pump": "private-reply", "data": {"reqid": packet["data"]["reqid"], **response}}, binary=True)
                        self.assertTrue(all(result.result(timeout=5)[key] == value for key, value in response.items()))
                process.stdin.close()
                self.assertEqual(process.wait(timeout=5), 0)
                self.assertFalse(session.exists())
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
                for stream in (process.stdout, process.stderr): stream.close()


class SamplePaginationTests(unittest.TestCase):
    def test_maximum_capture_pages_fit_bridge_and_preserve_order(self):
        from leap_bridge import MAX_PACKET
        # Worst permitted per-frame detail before the capture-wide cap, plus broad timing coverage.
        candidate = {"id": "12345678-1234-1234-1234-123456789012", "score": 12345.67,
                     "reason": "ranked_for_next_frame", "view": "auxiliary", "nominated_at_visit": False}
        event = {"event": "directional_cleared_no_receivers", "view": "auxiliary", "slot": -1,
                 "owner": candidate["id"], "fade": .75, "width": 8192, "height": 8192}
        frame = {"shadows": {"candidates": [candidate] * 256, "events": [event] * 64},
                 "cpu_ms": {f"stage.{i}": 1.25 for i in range(256)},
                 "gpu_ms": {f"stage.{i}": 1.25 for i in range(128)}}
        summary = {"state": "complete", "capture_id": "one", "completed_frames": 2000, "sample_page_limit": 64}
        calls = []
        def call(op, **params):
            calls.append(op)
            if op == "profile_status": return dict(summary)
            offset, limit = params["offset"], params["limit"]
            rows = [{**frame, "index": i} for i in range(offset, min(offset+limit, 2000))]
            page = {"capture_id": "one", "offset": offset, "next_offset": offset+len(rows),
                    "total_samples": 2000, "samples": rows}
            self.assertLess(len(llsd.format_binary({"pump": "reply", "data": page})), MAX_PACKET)
            return page
        client = vc.ViewerClient()
        with patch.object(client, "call", side_effect=call): result = client.profile_result(True)
        self.assertEqual([row["index"] for row in result["samples"]], list(range(2000)))
        self.assertEqual(calls.count("profile_samples"), 32)
        self.assertEqual(calls.count("profile_status"), 1)

    def test_replaced_capture_or_bad_page_fails_without_partial_result(self):
        client = vc.ViewerClient()
        summary = {"state": "complete", "capture_id": "one", "completed_frames": 2, "sample_page_limit": 64}
        good = {"capture_id": "one", "offset": 0, "next_offset": 1, "total_samples": 2, "samples": [{}]}
        for change in ({"capture_id": "two"}, {"offset": 1}, {"next_offset": 0}, {"total_samples": 3}, {"samples": []}):
            with patch.object(client, "call", side_effect=[dict(summary), {**good, **change}]):
                with self.assertRaisesRegex(RuntimeError, "inconsistent bounds"):
                    client.profile_result(True)
        with patch.object(client, "call", return_value={"state": "warming"}) as call:
            self.assertEqual(client.profile_result(True)["state"], "warming")
            call.assert_called_once_with("profile_status")


class FakeViewer:
    def __init__(self, fail=False):
        self.values = {"RenderPCSSEnabled": True, "RenderSSGIEnabled": True, "RenderShadowDetail": 2, "RenderFSAAType": 2,
                       "RenderVSyncEnable": True, "MaxFPS": 120, "BackgroundYieldTime": 40, "YieldTime": -1}
        self.history = []
        self.fail = fail
    def call(self, op, **params):
        if op == "camera_get": return {"position_global": [0, 0, 1], "forward": [1, 0, 0], "up": [0, 0, 1], "vertical_fov_degrees": 60}
        if op == "settings_get": return {"values": dict(self.values)}
        if op == "settings_set": self.values.update(params["values"])
        return {}
    def camera_set(self, pose): return pose
    def capture(self, frames, warmup, label, stop):
        self.history.append((label, dict(self.values)))
        if self.fail: raise RuntimeError("GPU failure")
        return {"artifact": label+'.json', "gpu_ms": {"frame": {"median": 10 if self.values["RenderPCSSEnabled"] else 8}}, "frame_interval_ms": {"median": 11}}
    def screenshot(self, label): return {"filename": label+'.png'}


class BenchmarkTests(unittest.TestCase):
    def test_balanced_order_and_restore(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(vc, "ARTIFACTS", Path(folder)):
            fake = FakeViewer()
            suite = vc.Benchmark(fake)
            suite.start(["PCSS"], frames=10, warmup_frames=1, repeats=2)
            suite.thread.join(5)
            self.assertEqual(suite.progress["state"], "complete")
            self.assertEqual([v["RenderPCSSEnabled"] for _,v in fake.history], [True,False,False,True])
            self.assertTrue(fake.values["RenderPCSSEnabled"])
            self.assertTrue(suite.progress["settings_restored"])
            self.assertTrue(fake.values["RenderVSyncEnable"])
            self.assertEqual(fake.values["BackgroundYieldTime"], 40)
            self.assertEqual(fake.values["MaxFPS"], 120)
            self.assertTrue(all(v["MaxFPS"] == 0 for _,v in fake.history))
            self.assertTrue(all(not v["RenderVSyncEnable"] and v["BackgroundYieldTime"] == 0 for _,v in fake.history))
            self.assertEqual(suite.progress["comparisons"][0]["incremental_gpu_frame_ms"], 2)

    def test_failure_restores(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(vc, "ARTIFACTS", Path(folder)):
            fake = FakeViewer(fail=True)
            suite = vc.Benchmark(fake)
            suite.start(["PCSS"], frames=10, warmup_frames=1, repeats=1)
            suite.thread.join(5)
            self.assertEqual(suite.progress["state"], "failed")
            self.assertTrue(fake.values["RenderPCSSEnabled"])
            self.assertTrue(suite.progress["settings_restored"])
            self.assertEqual(fake.values["MaxFPS"], 120)

    def test_invalid_selection(self):
        suite = vc.Benchmark(FakeViewer())
        for features in ([], ["PCSS", "PCSS"], ["unknown"]):
            with self.assertRaises(ValueError): suite.start(features)

    def test_taa_skips_smaa_instead_of_mislabeling_its_cost(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(vc, "ARTIFACTS", Path(folder)):
            fake = FakeViewer()
            suite = vc.Benchmark(fake)
            suite.start(["TAA"], frames=10, warmup_frames=1, repeats=1)
            suite.thread.join(5)
            self.assertEqual(fake.history, [])
            self.assertEqual(suite.progress["skipped_features"], ["TAA"])
            self.assertEqual(suite.progress["total_runs"], 0)


class MCPTests(unittest.TestCase):
    def test_profile_result_preserves_cpu_summary_and_raw_artifact(self):
        import server
        cpu = {"avatar.animation": {"median": 2.5, "active_frames": 1}}
        raw = [{"cpu_ms": {"avatar.animation": 5}}, {"cpu_ms": {}}]
        capture = {"state": "complete", "cpu_ms": cpu, "samples": raw,
                   "metadata": {"schema_version": 2, "settings": {"RenderVSyncEnable": True}}}
        with tempfile.TemporaryDirectory() as folder, patch.object(vc, "ARTIFACTS", Path(folder)), \
                patch.object(server.client, "call", return_value=capture), \
                patch.object(server, "build_identity", return_value={"test": True}):
            result = server.profile_result()
            self.assertEqual(result["cpu_ms"], cpu)
            self.assertNotIn("samples", result)
            saved = json.loads(Path(result["artifact"]).read_text())
            self.assertEqual(saved["samples"], raw)
            self.assertEqual(saved["cpu_ms"], cpu)
            self.assertTrue(saved["metadata"]["settings"]["RenderVSyncEnable"])

    def test_shader_resources_saves_raw_evidence_and_blocks_benchmark(self):
        import server
        from test_shader_resources import report_fixture
        report = report_fixture()
        with tempfile.TemporaryDirectory() as folder, patch.object(vc, "ARTIFACTS", Path(folder)), \
                patch.object(server.client, "call", return_value=report) as call, \
                patch.object(server, "build_identity", return_value={"test": True}):
            result = server.shader_resources()
            call.assert_called_once_with("shader_resources")
            self.assertTrue(result["passed"])
            saved = json.loads(Path(result["artifact"]).read_text())
            self.assertEqual(saved["programs"], report["programs"])
            self.assertTrue(saved["build"]["test"])
            call.reset_mock()
            with patch.object(vc.Benchmark, "running", new_callable=PropertyMock, return_value=True):
                with self.assertRaisesRegex(RuntimeError, "benchmark"):
                    server.shader_resources()
            call.assert_not_called()

    def test_shader_reload_preserves_camera_and_settings_and_blocks_benchmark(self):
        import server
        with patch.object(server.client, "call", return_value={"reloaded": True}) as call:
            self.assertEqual(server.shaders_reload(), {"reloaded": True})
            call.assert_called_once_with("shaders_reload")
            call.reset_mock()
            with patch.object(vc.Benchmark, "running", new_callable=PropertyMock, return_value=True):
                with self.assertRaisesRegex(RuntimeError, "benchmark"):
                    server.shaders_reload()
            call.assert_not_called()

    def test_debug_launch_requires_matching_fresh_session(self):
        import server
        client = vc.ViewerClient()
        with patch.object(client, "call", return_value={"gl_debug_session": False}):
            with self.assertRaisesRegex(RuntimeError, "fresh"):
                client.launch(debug_session=True)
            self.assertTrue(client.launch()["already_connected"])
        with patch.object(client, "call", return_value={"gl_debug_session": True}):
            self.assertTrue(client.launch(debug_session=True)["already_connected"])
        with patch.object(server.client, "launch", return_value={}) as launch:
            server.viewer_launch(debug_session=True)
            launch.assert_called_once_with(debug_session=True)

    def test_environment_controls_wait_and_restore_on_timeout(self):
        import server
        ready = {"pending": False, "error": "", "sky": {"name": "Deterministic Midday 2"}}
        with patch.object(server.client, "call", side_effect=[{"pending": True}, ready]) as call, patch.object(server.time, "sleep"):
            self.assertEqual(server.environment_set("midday"), ready)
            self.assertEqual(call.call_args_list[0].args, ("environment_set",))
            self.assertEqual(call.call_args_list[0].kwargs, {"preset": "midday"})
            self.assertEqual(call.call_args_list[1].args, ("environment_get",))
        with patch.object(server.client, "call", return_value=ready) as call:
            self.assertEqual(server.environment_get(), ready)
            call.assert_called_once_with("environment_get")
        with patch.object(server.client, "call", return_value={"pending": True}) as call, patch.object(server.time, "monotonic", side_effect=[0, 31]):
            with self.assertRaisesRegex(RuntimeError, "timed out"):
                server.environment_set("midday")
            call.assert_called_with("environment_set", preset="restore")
        with patch.object(server.client, "call", return_value={"pending": False, "error": "load failed"}):
            with self.assertRaisesRegex(RuntimeError, "load failed"):
                server.environment_set("sunset")
        with patch.object(vc.Benchmark, "running", new_callable=PropertyMock, return_value=True), patch.object(server.client, "call") as call:
            with self.assertRaisesRegex(RuntimeError, "benchmark"):
                server.environment_set("shared")
            call.assert_not_called()

    def test_direct_capture_does_not_touch_camera_or_settings(self):
        import server
        with patch.object(server.client, "call", return_value={"state": "warming"}) as call:
            self.assertEqual(server.profile_start(frames=600, warmup_frames=300), {"state": "warming"})
            call.assert_called_once_with("profile_start", frames=600, warmup_frames=300)

    def test_replay_and_diagnostic_options_are_explicit(self):
        import server
        steps = [{"frame": 12, "position_global": [1, 2, 3], "forward": [1, 0, 0],
                  "up": [0, 0, 1], "vertical_fov_degrees": 60}]
        with patch.object(server.client, "call", return_value={"state": "warming"}) as call:
            server.profile_start(600, 300, camera_steps=steps, shadow_diagnostics=False)
            call.assert_called_once_with("profile_start", frames=600, warmup_frames=300,
                                         camera_steps=steps, shadow_diagnostics=False)
            call.reset_mock()
            with patch.object(vc.Benchmark, "running", new_callable=PropertyMock, return_value=True):
                with self.assertRaisesRegex(RuntimeError, "benchmark"):
                    server.profile_start(camera_steps=steps)
            call.assert_not_called()

    def test_initialize_and_tool_schemas(self):
        from mcp import ClientSession, StdioServerParameters
        from mcp.client.stdio import stdio_client
        async def check():
            parameters = StdioServerParameters(command=sys.executable, args=[str(MCP_DIR / "server.py")])
            async with stdio_client(parameters) as streams:
                async with ClientSession(*streams) as session:
                    await session.initialize()
                    result = await session.list_tools()
                    names = {tool.name for tool in result.tools}
                    self.assertTrue({"viewer_launch", "viewer_login", "camera_set", "benchmark_start", "profile_result", "shaders_reload", "shader_resources", "environment_get", "environment_set"} <= names)
                    self.assertTrue(all(tool.inputSchema.get("type") == "object" for tool in result.tools))
                    result = await session.call_tool("benchmark_status", {})
                    self.assertFalse(result.isError)
        asyncio.run(check())


if __name__ == "__main__":
    unittest.main()
