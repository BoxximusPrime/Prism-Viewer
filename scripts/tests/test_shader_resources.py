"""Resource-audit policy tests; --gpu also reflects complete GLSL 330/430 programs.

The synthetic programs test audit failures; production resource counts come only
from the viewer's shader_resources MCP export, not this fixture.
"""
import copy
import ctypes as C
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "viewer_mcp"))
from shader_audit import analyze, VERTEX, FRAGMENT, COMPUTE


def report_fixture():
    return {"schema_version": 1, "stage_references_available": True,
            "limits": {"viewer_texture_units": 32, "combined_samplers": 192,
                       "fragment_samplers": 16, "vertex_samplers": 16},
            "programs": [{"name": "fixture", "linked": True, "sources": [{"stage": VERTEX}, {"stage": FRAGMENT}],
                          "samplers": [{"name": "tex0", "type": 0x8B5E, "active_size": 1,
                                        "mapping": "indexed", "mapped_unit": 0, "units": [0],
                                        "stages": {"vertex": False, "fragment": True, "compute": False}}]}]}


class AuditTests(unittest.TestCase):
    def setUp(self):
        self.report = report_fixture()
        self.program = self.report["programs"][0]
        self.sampler = self.program["samplers"][0]

    def test_positive_and_high_unit_is_not_fragment_count(self):
        self.sampler.update(units=[31], mapped_unit=31)
        self.assertTrue(analyze(self.report)["passed"])

    def test_incompatible_types_fail_but_same_type_alias_is_visible(self):
        other = copy.deepcopy(self.sampler)
        other["name"] = "cube"
        self.program["samplers"].append(other)
        self.assertTrue(analyze(self.report)["passed"])
        self.assertIn("shares unit", " ".join(analyze(self.report)["warnings"]))
        other["type"] = 0x8B60
        self.assertIn("incompatible", " ".join(analyze(self.report)["errors"]))

    def test_each_array_element_checked_after_indexed_offset(self):
        self.sampler.update(name="maps[0]", active_size=2, units=[4, 5], mapped_unit=4, mapping="reserved")
        self.assertTrue(analyze(self.report)["passed"])
        self.sampler["units"][1] = 1
        self.assertIn("mapped unit", " ".join(analyze(self.report)["errors"]))
        self.sampler["units"] = [4]
        self.assertIn("size", " ".join(analyze(self.report)["errors"]))

    def test_binding_limits_and_missing_mapping(self):
        for unit in (-1, 32, 192):
            self.sampler.update(units=[unit], mapped_unit=unit)
            self.assertFalse(analyze(self.report)["passed"])
        self.sampler.update(units=[0], mapped_unit=-1)
        self.assertIn("no reserved", " ".join(analyze(self.report)["errors"]))

    def test_per_stage_counts_include_same_unit_aliases(self):
        self.program["samplers"].append(copy.deepcopy(self.sampler))
        self.report["limits"]["fragment_samplers"] = 1
        self.assertFalse(analyze(self.report)["passed"])
        self.report["stage_references_available"] = False
        result = analyze(self.report)
        self.assertTrue(result["passed"])
        self.assertIsNone(result["programs"][0]["stage_counts"])

    def test_complete_graphics_and_compute_metadata(self):
        self.program["sources"] = [{"stage": FRAGMENT}]
        self.assertFalse(analyze(self.report)["passed"])
        self.program["sources"] = [{"stage": COMPUTE}]
        self.assertTrue(analyze(self.report)["passed"])
        self.program["linked"] = False
        self.assertFalse(analyze(self.report)["passed"])
        self.report["programs"] = []
        self.assertFalse(analyze(self.report)["passed"])

    def test_projector_storage_variant_types(self):
        self.report["global_defines"] = {"PROJECTOR_SHADOW_ARRAY": "1"}
        for name, kind in (("shadowMap4", 0x8DC4), ("pcssDepthMap4", 0x8DC1)):
            self.sampler.update(name=name, type=kind)
            self.assertTrue(analyze(self.report)["passed"])
            self.sampler["type"] = 0x8B5E
            self.assertFalse(analyze(self.report)["passed"])
        self.sampler.update(name="shadowMap5", type=0x8B62)
        self.assertFalse(analyze(self.report)["passed"])
        self.report["global_defines"] = {}
        self.sampler.update(name="shadowMap4", type=0x8B62)
        self.assertTrue(analyze(self.report)["passed"])
        self.sampler["type"] = 0x8DC4
        self.assertFalse(analyze(self.report)["passed"])

    def test_bad_report_rejected(self):
        self.report["schema_version"] = 0
        with self.assertRaises(ValueError): analyze(self.report)
        self.report = report_fixture()
        self.report["limits"]["combined_samplers"] = 0
        with self.assertRaises(ValueError): analyze(self.report)


def gpu_checks():
    from test_exact_oit_gpu import context, U, I
    sdl, window, ctx, gl = context()
    try:
        for name, ret, args in [
            ("GetIntegerv", None, [U, C.POINTER(I)]),
            ("GetActiveUniform", None, [U, U, I, C.POINTER(I), C.POINTER(I), C.POINTER(U), C.c_void_p]),
            ("GetUniformiv", None, [U, I, C.POINTER(I)]),
            ("Uniform1iv", None, [I, I, C.POINTER(I)]), ("DeleteProgram", None, [U]),
        ]:
            setattr(gl, name, C.WINFUNCTYPE(ret, *args)(sdl.SDL_GL_GetProcAddress(("gl"+name).encode())))
        for version in (330, 430):
            program = gl.CreateProgram()
            for kind, text in [
                (VERTEX, "void main(){gl_Position=vec4(0,0,0,1);}"),
                (FRAGMENT, "uniform sampler2D maps[2]; uniform samplerCube cubeMap; uniform sampler2D optimizedOut; out vec4 color; void main(){color=texture(maps[0],vec2(.5))+texture(maps[1],vec2(.25))+texture(cubeMap,vec3(0,0,1));}"),
            ]:
                shader = gl.CreateShader(kind)
                source = C.c_char_p((f"#version {version} core\n"+text).encode())
                gl.ShaderSource(shader, 1, C.byref(source), None)
                gl.CompileShader(shader)
                ok, log = I(), C.create_string_buffer(8192)
                gl.GetShaderiv(shader, 0x8B81, C.byref(ok))
                gl.GetShaderInfoLog(shader, len(log), None, log)
                assert ok.value, log.value.decode()
                gl.AttachShader(program, shader)
                gl.DeleteShader(shader)
            gl.LinkProgram(program)
            gl.GetProgramiv(program, 0x8B82, C.byref(ok))
            gl.GetProgramInfoLog(program, len(log), None, log)
            assert ok.value, log.value.decode()
            gl.UseProgram(program)
            gl.Uniform1iv(gl.GetUniformLocation(program, b"maps"), 2, (I*2)(4,5))
            gl.Uniform1i(gl.GetUniformLocation(program, b"cubeMap"), 6)
            report = report_fixture()
            for key, enum in (("combined_samplers", 0x8B4D), ("fragment_samplers", 0x8872), ("vertex_samplers", 0x8B4C)):
                value = I(); gl.GetIntegerv(enum, C.byref(value)); report["limits"][key] = value.value
            samplers = report["programs"][0]["samplers"] = []
            count = I(); gl.GetProgramiv(program, 0x8B86, C.byref(count))
            for i in range(count.value):
                name, size, kind = C.create_string_buffer(256), I(), U()
                gl.GetActiveUniform(program, i, len(name), None, C.byref(size), C.byref(kind), name)
                uniform = name.value.decode()
                units = []
                for element in range(size.value):
                    element_name = uniform.replace("[0]", f"[{element}]")
                    value = I(); gl.GetUniformiv(program, gl.GetUniformLocation(program, element_name.encode()), C.byref(value)); units.append(value.value)
                samplers.append({"name": uniform, "type": kind.value, "active_size": size.value, "units": units,
                                 "mapping": "reserved", "mapped_unit": 4 if uniform.startswith("maps") else 6,
                                 "stages": {"fragment": True}})
            assert gl.GetUniformLocation(program, b"optimizedOut") == -1
            assert len(samplers) == 2 and sum(s["active_size"] for s in samplers) == 3
            assert analyze(report)["passed"], analyze(report)
            cube = next(s for s in samplers if s["name"] == "cubeMap")
            gl.Uniform1i(gl.GetUniformLocation(program, b"cubeMap"), 4)
            value=I(); gl.GetUniformiv(program, gl.GetUniformLocation(program, b"cubeMap"), C.byref(value)); cube["units"]=[value.value]
            assert any("incompatible" in error for error in analyze(report)["errors"])
            assert gl.GetError() == 0
            gl.UseProgram(0); gl.DeleteProgram(program)
            print(f"PASS GLSL {version}: complete link, sampler-array elements, optimized-out sampler, indexed offset and incompatible alias detection")
        print("GPU:", gl.GetString(0x1F01).decode(), gl.GetString(0x1F02).decode())
    finally:
        sdl.SDL_GL_DestroyContext(ctx); sdl.SDL_DestroyWindow(window); sdl.SDL_Quit()


if __name__ == "__main__":
    gpu = "--gpu" in sys.argv
    if gpu: sys.argv.remove("--gpu")
    result = unittest.main(exit=False).result
    if not result.wasSuccessful(): raise SystemExit(1)
    if gpu: gpu_checks()
