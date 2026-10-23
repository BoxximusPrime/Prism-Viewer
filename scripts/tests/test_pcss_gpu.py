"""Run production PCSS shaders against synthetic blockers on a hidden GL context.

Run: .venv/Scripts/python.exe scripts/tests/test_pcss_gpu.py
Checks contact hardening, controls, warped cascades, receiver slope/edges, fallback,
and simultaneous raw/comparison sampling of one depth texture. No login needed.
"""
import ctypes as C
import math
from pathlib import Path
import xml.etree.ElementTree as ET

from test_exact_oit_gpu import context, U, I, F, TEXTURE, FRAMEBUFFER, COLOR_ATTACHMENT, RGBA, FLOAT

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "indra/newview/app_settings/shaders/class1/deferred"
WIDTH, SIZE = 256, 256


def multiply(a, b):
    return [[sum(a[r][k]*b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def run(sdl, gl):
    for name, args in {
        "TexImage3D": [U, I, I, I, I, I, I, U, U, C.c_void_p],
        "ActiveTexture": [U], "GenSamplers": [I, C.POINTER(U)],
        "BindSampler": [U, U], "SamplerParameteri": [U, U, I],
        "Uniform2f": [I, F, F], "Uniform3f": [I, F, F, F], "Uniform4f": [I, F, F, F, F],
        "UniformMatrix4fv": [I, I, C.c_ubyte, C.POINTER(F)],
    }.items():
        setattr(gl, name, C.WINFUNCTYPE(None, *args)(sdl.SDL_GL_GetProcAddress(("gl" + name).encode())))

    def obj(gen):
        value = U()
        gen(1, C.byref(value))
        return value.value

    def uniform(prog, name, *values, integer=False):
        loc = gl.GetUniformLocation(prog, name.encode())
        getattr(gl, "Uniform1i" if integer else f"Uniform{len(values)}f")(loc, *values)

    def matrix(prog, name, rows):
        values = (F * 16)(*(rows[r][c] for c in range(4) for r in range(4)))
        gl.UniformMatrix4fv(gl.GetUniformLocation(prog, name.encode()), 1, 0, values)

    vertex = """out vec2 vary_fragcoord; void main() {
        vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));
        gl_Position=vec4(p[gl_VertexID],0,1);
        vary_fragcoord = p[gl_VertexID] * 0.5 + 0.5;
    }"""
    fragment = """
        uniform float test_z, test_x, test_y, test_slope, test_view_scale;
        uniform int test_quantized;
        uniform int test_spot;
        uniform int test_discontinuity, test_prepared;
        uniform float test_depth_step, test_strip_width, test_screen_phase;
        uniform mat4 shadow_matrix[4 + PROJECTOR_SHADOW_CAPACITY];
        uniform mat4 test_camera;
        uniform mat4 test_camera_inverse;
        uniform int test_perspective;
        uniform sampler2DShadow shadowMap0;
        float sampleDirectionalShadow(vec3 pos, vec3 norm, vec2 screen);
        float sampleSpotShadow(vec3 pos, vec3 norm, int index, vec2 screen);
        float pcfSpotShadow(int map, vec4 tc, float bias, vec2 screen);
        float pcfShadow(sampler2DShadow map, vec3 norm, vec4 tc, float bias, vec2 screen, vec3 light);
        void preparePCSSDepth(vec3 pos, vec3 norm, vec2 screen);
        vec4 getPosition(vec2 uv) {
            float x = test_x + (uv.x - 0.5) * 2.0 * test_view_scale;
            float z = test_z + test_slope * (x - test_x);
            if (test_discontinuity == 1 && uv.x * 256.0 < 129.0) z += test_depth_step;
            if (test_discontinuity == 2 && abs(uv.x * 256.0 - 128.5) > test_strip_width * .5) z += test_depth_step;
            float dy = test_quantized != 0 ? 2.0 / 256.0 : 0.001;
            vec3 p = vec3(x, test_y + (uv.y * 256.0 - 1.5) * dy * test_view_scale, z);
            if (test_perspective != 0) {
                vec3 origin = test_camera_inverse[3].xyz;
                vec3 ray = mat3(test_camera_inverse) * vec3((uv*2.0-1.0)*0.26794919, -1.0);
                float t = (test_z + test_slope*(origin.x-test_x) - origin.z) / (ray.z-test_slope*ray.x);
                p = (test_camera * vec4(origin+t*ray,1.0)).xyz;
                z = p.z;
            }
            if (test_quantized != 0) {
                float d = (1.0 + 0.25 / z) * (1024.0 / 1023.75);
                d = floor(d * 16777215.0 + 0.5) / 16777215.0;
                float reconstructed = -256.0 / (1024.0 - d * 1023.75);
                p *= reconstructed / z;
            }
            return test_perspective != 0 ? vec4(p,1) : test_camera * vec4(p, 1);
        }
        out vec4 frag_color;
        void main() {
            vec3 pos = getPosition(gl_FragCoord.xy / 256.0).xyz;
            vec3 normal = mat3(test_camera) * normalize(vec3(-test_slope, 0, 1));
            if (test_prepared != 0) preparePCSSDepth(pos, normal, gl_FragCoord.xy / 256.0);
            vec2 screen = gl_FragCoord.xy / 256.0 + vec2(0, test_screen_phase);
            float shadow = sampleDirectionalShadow(pos, normal, screen);
            float old = pcfShadow(shadowMap0, normal, shadow_matrix[0]*vec4(pos,1), 1.0, screen, vec3(0,0,1));
            if (test_spot != 0) {
                shadow = sampleSpotShadow(pos, normal, test_spot - 1, gl_FragCoord.xy);
                old = pcfSpotShadow(0, shadow_matrix[4]*vec4(pos,1), 0.8, pos.xy + vec2(0, test_screen_phase));
            }
            frag_color = vec4(shadow, old, 0, 1);
        }
    """

    def program(flags, fragment_source=fragment, helpers=("shadowTextureUtil", "sssDepthUtil", "shadowUtil", "pcssUtil"), version=430, reference_lod=False):
        capacity = 8 if "PROJECTOR_SHADOW_ARRAY" in flags else 2
        prog = gl.CreateProgram()
        stages = [(0x8B31, vertex), (0x8B30, fragment_source)] + [
            (0x8B30, (SHADERS / (name + ".glsl")).read_text())
            for name in helpers]
        for kind, source in stages:
            if reference_lod and "float shadowCompareLevel0(" in source:
                a, b = source.index("float shadowCompareLevel0("), source.index("ivec2 shadowCompareSize(")
                old = source[a:b].replace("textureGrad(", "textureLod(").replace("vec2(0), vec2(0)", "0.0")
                source = source[:a] + old + source[b:]
            shader = gl.CreateShader(kind)
            src = C.c_char_p((f"#version {version} core\n#define PROJECTOR_SHADOW_CAPACITY {capacity}\n" + flags + source).encode())
            gl.ShaderSource(shader, 1, C.byref(src), None)
            gl.CompileShader(shader)
            ok, log = I(), C.create_string_buffer(16384)
            gl.GetShaderiv(shader, 0x8B81, C.byref(ok))
            gl.GetShaderInfoLog(shader, len(log), None, log)
            assert ok.value, log.value.decode()
            gl.AttachShader(prog, shader)
            gl.DeleteShader(shader)
        gl.LinkProgram(prog)
        gl.GetProgramiv(prog, 0x8B82, C.byref(ok))
        gl.GetProgramInfoLog(prog, len(log), None, log)
        assert ok.value, log.value.decode()
        gl.UseProgram(prog)
        for i in range(6):
            uniform(prog, f"shadowMap{i}", i, integer=True)
            uniform(prog, f"pcssDepthMap{i}", i + 6, integer=True)
        uniform(prog, "sun_up_factor", 1, integer=True)
        uniform(prog, "sun_dir", 0, 0, 1)
        uniform(prog, "moon_dir", 0, 0, 1)
        uniform(prog, "shadow_clip", 8, 16, 32, 64)
        uniform(prog, "shadow_res", SIZE, SIZE)
        uniform(prog, "proj_shadow_res", SIZE, SIZE)
        uniform(prog, "screen_res", 256, 256)
        uniform(prog, "pcss_raster_error", 1/256)
        uniform(prog, "shadow_bias", -0.002)
        uniform(prog, "spot_shadow_bias", -0.002)
        return prog

    programs = [program(flags) for flags in (
        "#define SUN_SHADOW\n#define PCSS_SHADOW\n",
        "#define SUN_SHADOW\n", "",
        "#define SUN_SHADOW\n#define SPOT_SHADOW\n#define PCSS_SHADOW\n",
        "#define SUN_SHADOW\n#define SPOT_SHADOW\n")]
    programs.append(program("#define SUN_SHADOW\n#define SPOT_SHADOW\n#define PCSS_SHADOW\n", version=330))
    array_programs = [program("#define SUN_SHADOW\n#define SPOT_SHADOW\n#define PROJECTOR_SHADOW_ARRAY\n" + pcss, version=version)
                      for version in (330, 430) for pcss in ("", "#define PCSS_SHADOW\n")]
    gl.BindVertexArray(obj(gl.GenVertexArrays))
    gl.ActiveTexture(0x84C0 + 12)
    target = obj(gl.GenTextures)
    gl.BindTexture(TEXTURE, target)
    gl.TexImage2D(TEXTURE, 0, 0x8814, WIDTH, WIDTH, 0, RGBA, FLOAT, None)
    gl.BindFramebuffer(FRAMEBUFFER, obj(gl.GenFramebuffers))
    gl.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT, TEXTURE, target, 0)
    assert gl.CheckFramebufferStatus(FRAMEBUFFER) == 0x8CD5
    gl.Viewport(0, 0, WIDTH, 3)

    raw_sampler = obj(gl.GenSamplers)
    for param, value in ((0x884C, 0), (0x2801, 0x2600), (0x2800, 0x2600), (0x2802, 0x812F), (0x2803, 0x812F)):
        gl.SamplerParameteri(raw_sampler, param, value)
    depths = [obj(gl.GenTextures) for _ in range(6)]
    array_depth = obj(gl.GenTextures)
    cases = 0

    def render(gap=1.0, angle=5.0, radius=1.0, quality=1, warp=0.0,
               extent=4.0, z=-4.0, slope=0.0, fill="edge", prog=None, bias=.005,
               minimum=0.0, spot=0, emitter=.1, discontinuity=False, prepared=False,
               quantized=False, view_scale=1.0, depth_step=2.0, x_offset=0.0, caster_slope=None, camera_angle=0,
               camera_pitch=False, strip_half_width=.015625, receiver_floor=False, perspective=False,
               strip_width=3, screen_phase=0, shadow_angle=0, depth_range=None, map_size=SIZE, projector_mask=3, opposite_layer=False, anisotropy=1, layer_base=0):
        nonlocal cases
        prog = programs[3 if spot else 0] if prog is None else prog
        gl.UseProgram(prog)
        uniform(prog, "projector_shadow_layer_base", layer_base, integer=True)
        c, s = math.cos(camera_angle), math.sin(camera_angle)
        camera = [[c,-s,0,0],[s,c,0,0],[0,0,1,0],[0,0,0,1]]
        if camera_pitch:
            camera = [[c,0,s,0],[0,1,0,0],[-s,0,c,0],[0,0,0,1]]
        camera_inverse = [list(row) for row in zip(*camera)]
        if perspective:
            target = [x_offset, .3, z]
            for r in range(3):
                camera[r][3] = (-4 if r == 2 else 0) - sum(camera[r][k]*target[k] for k in range(3))
            for r in range(3):
                camera_inverse[r][3] = -sum(camera_inverse[r][k]*camera[k][3] for k in range(3))
        matrix(prog, 'test_camera', camera)
        matrix(prog, 'test_camera_inverse', camera_inverse)
        uniform(prog, 'test_perspective', int(perspective), integer=True)
        gl.Viewport(0, 0, WIDTH, WIDTH if perspective else 3)
        uniform(prog,'sun_dir',*(camera[r][2] for r in range(3)))
        uniform(prog,'moon_dir',*(camera[r][2] for r in range(3)))
        uniform(prog, "test_z", z)
        uniform(prog, "test_x", x_offset)
        uniform(prog, "test_y", 0.3)
        uniform(prog, "test_slope", slope)
        uniform(prog, "test_view_scale", view_scale)
        uniform(prog, "test_quantized", int(quantized), integer=True)
        matrix(prog, "inv_proj", [[1,0,0,0], [0,1,0,0], [0,0,0,-1],
                                  [0,0,-1023.75/512,1024.25/512]] if quantized else [[0]*4 for _ in range(4)])
        uniform(prog, "shadow_clip", *( (256, 512, 768, 1024) if quantized else (8, 16, 32, 64) ))
        uniform(prog, "test_spot", spot, integer=True)
        uniform(prog, "projector_shadow_mask", projector_mask, integer=True)
        uniform(prog, "test_discontinuity", int(discontinuity), integer=True)
        uniform(prog, "test_depth_step", depth_step)
        uniform(prog, "test_strip_width", strip_width)
        uniform(prog, "test_screen_phase", screen_phase)
        uniform(prog, "test_prepared", int(prepared), integer=True)
        uniform(prog, "pcss_params", math.tan(math.radians(angle) * 0.5), radius, bias, min(minimum, radius))
        uniform(prog, "pcss_projector_radius", emitter * .5)
        uniform(prog, "pcss_quality", quality, integer=True)
        uniform(prog, "shadow_res", map_size, map_size)
        uniform(prog, "proj_shadow_res", map_size, map_size)
        # This projection warps along Y, as the viewer's sun cascades do.
        depth_range = (1024.0 if quantized else 128.0) if depth_range is None else depth_range
        rows = [[1/extent, .5*warp, 0, .5], [0, 1/extent+.5*warp, 0, .5],
                [0, .5*warp, -1/depth_range, .5], [0, warp, 0, 1]]
        inverse = [[extent, 0, 0, -.5*extent], [0, extent, 0, -.5*extent],
                   [0, 0, -depth_range, .5*depth_range],
                   [0, -warp*extent, 0, 1+.5*warp*extent]]
        lc, ls = math.cos(shadow_angle), math.sin(shadow_angle)
        rotation = [[lc,-ls,0,0],[ls,lc,0,0],[0,0,1,0],[0,0,0,1]]
        rows = multiply(rows, rotation)
        inverse = multiply([list(row) for row in zip(*rotation)], inverse)
        if spot:
            rows = [[.5, 0, -.5, 0], [0, .5, -.5, 0], [0, 0, -64/63, -64/63], [0, 0, -1, 0]]
            inverse = [[2, 0, 0, -1], [0, 2, 0, -1], [0, 0, 0, -1], [0, 0, -63/64, 1]]
        data = []
        caster_slope = slope if caster_slope is None else caster_slope
        for iy in range(map_size):
            v = (iy + .5) / map_size
            w_inv = 1 - warp * extent * (v - .5)
            y = extent * (v - .5) / w_inv
            w = 1 + warp * y
            for ix in range(map_size):
                x = lc * extent * ((ix + .5) / map_size - .5) * w + ls * y
                blocked = fill == "all" or fill == "self" or (fill == "edge" and x < x_offset) or (fill == "strip" and abs(x-x_offset) < strip_half_width)
                caster_z = z + (0 if fill == "self" else gap) + caster_slope * (x - x_offset)
                if spot:
                    caster_z = (z - caster_slope * x_offset + (0 if fill == "self" else gap)) / (1 + caster_slope * 2 * ((ix+.5)/map_size-.5))
                    if fill == "edge":
                        blocked = -caster_z * 2 * ((ix+.5)/map_size-.5) < x_offset * (z + gap) / z
                    receiver_z = (z-slope*x_offset) / (1+slope*2*((ix+.5)/map_size-.5))
                    floor_depth = 64/63*(1+1/receiver_z) if receiver_floor and receiver_z < -1 else 1.0
                    data.append(min(64/63 * (1 + 1/caster_z), floor_depth) if blocked and caster_z < -1 else floor_depth)
                else:
                    floor_depth = .5 - (z + slope * (x-x_offset))/(depth_range*w) if receiver_floor else 1.0
                    data.append(min(.5 - caster_z/(depth_range*w), floor_depth) if blocked else floor_depth)
        pixels = (F * len(data))(*data)
        for i in range(4 + (8 if prog in array_programs else 2)):
            matrix(prog, f"shadow_matrix[{i}]", multiply(rows,camera_inverse))
            matrix(prog, f"pcss_inverse_matrix[{i}]", multiply(camera,inverse))
        for i, texture in enumerate(depths):
            matrix(prog, f"shadow_matrix[{i}]", multiply(rows,camera_inverse))
            matrix(prog, f"pcss_inverse_matrix[{i}]", multiply(camera,inverse))
            gl.ActiveTexture(0x84C0 + i)
            gl.BindTexture(TEXTURE, texture)
            # Match the viewer's DEPTH_COMPONENT24 sun and projector maps.
            gl.TexImage2D(TEXTURE, 0, 0x81A6, map_size, map_size, 0, 0x1902, FLOAT, pixels)
            for param, value in ((0x884C, 0x884E), (0x884D, 0x0203), (0x2801, 0x2601),
                                 (0x2800, 0x2601), (0x2802, 0x812F), (0x2803, 0x812F)):
                gl.TexParameteri(TEXTURE, param, value)
            gl.TexParameteri(TEXTURE, 0x84FE, anisotropy)
            gl.ActiveTexture(0x84C0 + i + 6)
            gl.BindTexture(TEXTURE, texture)
            gl.BindSampler(i + 6, raw_sampler)
        if prog in array_programs:
            # Give the unselected layer the opposite depth to detect layer bleed.
            other = [1.0 if fill == "all" else 0.0] * len(data) if opposite_layer else data
            layers = [data if i == spot - 1 else other for i in range(max(2, spot))]
            layers = [other] * layer_base + layers
            array_pixels = (F * (len(layers)*len(data)))(*(value for layer in layers for value in layer))
            gl.ActiveTexture(0x84C0 + 4)
            gl.BindTexture(0x8C1A, array_depth)
            gl.TexImage3D(0x8C1A, 0, 0x81A6, map_size, map_size, len(layers), 0, 0x1902, FLOAT, array_pixels)
            for param, value in ((0x884C, 0x884E), (0x884D, 0x0203), (0x2801, 0x2601),
                                 (0x2800, 0x2601), (0x2802, 0x812F), (0x2803, 0x812F)):
                gl.TexParameteri(0x8C1A, param, value)
            gl.TexParameteri(0x8C1A, 0x84FE, anisotropy)
            gl.ActiveTexture(0x84C0 + 10)
            gl.BindTexture(0x8C1A, array_depth)
            gl.BindSampler(10, raw_sampler)
        gl.DrawArrays(4, 0, 3)
        output = (F * (WIDTH * 4))()
        gl.ReadPixels(0, WIDTH//2 if perspective else 1, WIDTH, 1, RGBA, FLOAT, output)
        assert gl.GetError() == 0
        result = list(output)[::4]
        assert all(math.isfinite(v) and -.001 <= v <= 1.001 for v in result), result
        cases += 1
        return result, list(output)[1::4]

    for array_index, array_program in enumerate(array_programs):
        legacy_program = programs[3 if array_index % 2 else 4]
        for spot in (1, 2):
            for fill in ("none", "all", "edge", "strip", "self"):
                for x_offset in (0, .007, 3.9):
                    args = dict(spot=spot, fill=fill, x_offset=x_offset, opposite_layer=True)
                    expected, _ = render(prog=legacy_program, **args)
                    actual, _ = render(prog=array_program, **args)
                    assert max(abs(a-b) for a,b in zip(actual,expected)) < 1e-6, (array_index, args)
        for mask in (0, 1, 2):
            for spot in (1, 2):
                args = dict(spot=spot, fill="all", projector_mask=mask, opposite_layer=True)
                expected, _ = render(prog=legacy_program, **args)
                actual, _ = render(prog=array_program, **args)
                assert actual == expected, (array_index, args)
    for array_index, array_program in enumerate(array_programs):
        for base in (2, 4, 6):
            for spot in (1, 2):
                args = dict(spot=spot, fill="edge", opposite_layer=True)
                expected, _ = render(prog=array_program, **args)
                actual, _ = render(prog=array_program, layer_base=base, **args)
                assert actual == expected, ("pair layer routing", array_index, base, spot)
    for array_program in array_programs:
        for spot in range(1, 9):
            for fill in ("all", "none"):
                for valid in (False, True):
                    args = dict(gap=0.5, fill=fill, opposite_layer=True, projector_mask=(1 << (spot-1)) if valid else 0)
                    expected, _ = render(prog=array_program, spot=1, **dict(args, projector_mask=1 if valid else 0))
                    actual, _ = render(prog=array_program, spot=spot, **args)
                    assert actual == expected, ("global layer routing", spot, fill, valid)
    print("PASS: array/2D PCF and PCSS parity, GLSL 330/430, both isolated layers and validity masks")

    # Ordinary SSS reconstructs entry distance through comparison sampling too.
    sss_fragment = fragment[:fragment.index("        void main() {")] + """
        float sampleSSSTexelPath(int map, vec2 uv, vec4 start, vec4 step);
        void main() {
            vec2 uv = vec2(gl_FragCoord.x / 256.0, .5);
            float path = sampleSSSTexelPath(test_spot + 3, uv, vec4(uv,.8,1), vec4(0,0,-1,0));
            frag_color = vec4(path,path,0,1);
        }
    """
    for version in (330, 430):
        legacy = program("#define SPOT_SHADOW\n", sss_fragment, ("shadowTextureUtil", "sssDepthUtil"), version, reference_lod=True)
        layered = program("#define SPOT_SHADOW\n#define PROJECTOR_SHADOW_ARRAY\n", sss_fragment,
                          ("shadowTextureUtil", "sssDepthUtil"), version)
        array_programs.append(layered)
        for spot in (1,2):
            for fill in ("all", "none", "edge", "strip"):
                args = dict(spot=spot, fill=fill, z=-5., gap=1., opposite_layer=True, anisotropy=16)
                expected,_ = render(prog=legacy, **args)
                actual,_ = render(prog=layered, **args)
                assert actual == expected, ("SSS array parity", version, spot, fill)
    print("PASS: ordinary SSS depth reconstruction array/2D parity, both isolated layers, GLSL 330/430")

    def width(row):
        return sum(.08 < value < .92 for value in row)

    # Invalid content must be fully lit in both slots, independent of PCF/PCSS/GLSL version.
    for prog in programs[3:]:
        for spot in (1, 2):
            for mask in (0, 1, 2, 3):
                row = render(fill="all", spot=spot, prog=prog, projector_mask=mask)[0]
                if mask & (1 << (spot - 1)):
                    assert max(row) < .01, ("valid projector lost blocker", spot, mask, max(row))
                else:
                    assert min(row) > .999, ("invalid projector sampled old depth", spot, mask, min(row))

    # An almost edge-on receiver made the rasterization slope bias unbounded,
    # bypassing the wall guard and revealing light through a solid blocker.
    # Both signs must stay shadowed as the sun crosses the receiver horizon.
    for slope in (1000, 10000, 100000, -1000, -10000, -100000):
        row = render(fill="all", slope=slope, caster_slope=0, view_scale=.1/abs(slope),
                     z=-16, angle=1.45, minimum=.01, gap=1, extent=4)[0]
        assert max(row) < .001, ("sunset horizon erased blocker", slope, max(row))

    # Projectors do not have cascades: the old one-cascade weighting divided
    # by zero at -0.75 * shadow_clip.z. All shared receivers must also clamp
    # their far fade, including forward alpha that skips the light-buffer clamp.
    for spot in (0, 1, 2):
        for angle in (0, 1.45):
            for z in (-23.999, -24, -24.001, -48, -56, -63.99, -64):
                for fill in ('empty', 'all'):
                    row = render(spot=spot, angle=angle, z=z, gap=16, fill=fill)[0]
                    expected = 1 if fill == 'empty' else min(1, max((z+32)/-32*2-1, 0))
                    assert max(abs(v-expected) for v in row) < .002, ('shadow distance fade',spot,angle,z,fill)

    # Camera-space/screen-space coordinates must not move the ordinary PCF
    # kernel over a fixed shadow receiver. Legacy X snapping jumped up to a
    # whole shadow texel when only the unrelated screen Y phase changed.
    for spot in (0, 1, 2):
        reference = render(spot=spot, angle=0)[1]
        for phase in (.001, .003, .5, 1):
            row = render(spot=spot, angle=0, screen_phase=phase)[1]
            assert max(abs(a-b) for a,b in zip(reference,row)) < .001, ('PCF screen-phase shimmer',spot,phase)

    # A narrow surface can be surrounded by unrelated camera depth on both
    # sides of the reconstruction baseline. Do not invent a grazing receiver
    # plane from those neighbours (dark patches or light through blockers).
    edge_error = 0.0
    for z in (-4, -40, -160):
        for slope in (-.4, 0, .4, 4):
            for step in (-2, 2):
                for fill in ('self', 'all'):
                    for strip_width in (1, 3, 7):
                        row = render(z=z, slope=slope, fill=fill, gap=.03 if z == -4 else 1,
                                     extent=4 if z == -4 else 128, discontinuity=2,
                                     depth_step=step, strip_width=strip_width, prepared=True, quantized=True,
                                     minimum=.01, angle=1.45, bias=.0035)[0]
                        edge = (strip_width-1)//2
                        error = max(abs(v-(1 if fill == 'self' else 0)) for v in row[128-edge:129+edge])
                        edge_error = max(edge_error, error)
                        assert error < .01, ('thin receiver depth discontinuity',z,slope,step,fill,strip_width,error)
    print(f'Thin receiver visibility error: {edge_error:.6f}')

    # Adding the receiving plane to an otherwise identical shadow map must
    # not darken its penumbra. The centre occluder guard previously changed
    # slope correction for floor taps, adding up to 50% false visibility loss.
    floor_error = 0.0
    def check_floor(args, label):
        nonlocal floor_error
        empty = render(**args)[0]
        floor = render(**args, receiver_floor=True)[0]
        error = max(abs(a-b) for a,b in zip(empty,floor))
        floor_error = max(floor_error, error)
        assert error < .001, (label, args, 'receiver added false shadow', error)

    for tilt in (-.4, .4, 2, 8):
        for warp in (0, .7):
            args = dict(gap=1, slope=tilt, caster_slope=0, z=-16, quality=2,
                        minimum=.14, angle=1.45, warp=warp)
            check_floor(args, 'sloping floor')
    for spot in (0, 1, 2):
        for minimum in (.01, .03, .14):
            for quality in range(3):
                args = dict(gap=1, slope=.4, caster_slope=0, z=-4, quality=quality,
                            minimum=minimum, angle=1.45, spot=spot, emitter=.5)
                check_floor(args, 'contact floor')
    # Perspective rays actually change the sampled part of the plane and
    # its screen-space derivative lengths. D24 rounding happens in camera
    # depth before production normal reconstruction, unlike coordinate-only
    # rotations. The light and shadow map remain fixed in world space.
    for pitch in (0, -.7, -1.0):
        for quality in range(3):
            args = dict(gap=1, slope=.4, caster_slope=0, z=-16, quality=quality,
                        minimum=.14, angle=1.45, perspective=True, camera_angle=pitch,
                        camera_pitch=True, quantized=True, prepared=True)
            check_floor(args, 'perspective floor')
    print(f'Receiver-floor visibility difference: {floor_error:.6f}')

    for quality in range(3):
        assert min(render(fill="empty", quality=quality)[0]) == 1.0
        assert max(render(fill="all", quality=quality)[0]) == 0.0
        near = render(gap=.03, quality=quality)[0]
        assert min(near) == 0.0, "close contacts must survive the legacy normalized-depth bias"
        far = render(gap=3, quality=quality)[0]
        assert width(far) > width(near) + 10, (quality, width(near), width(far))
        small = render(gap=3, angle=1, quality=quality)[0]
        assert width(far) > width(small) + 8
        capped = render(gap=3, radius=.05, quality=quality)[0]
        assert width(capped) < width(far)

    reference = render(gap=3, quality=2)[0]
    for extent in (3.0, 6.0, 9.0):
        for warp in (0.0, .07, -.09):
            warped = render(gap=3, quality=2, extent=extent, warp=warp)[0]
            assert abs(width(reference) - width(warped)) <= 5, (extent, warp, width(reference), width(warped))
            assert max(abs(a-b) for a, b in zip(reference, warped)) < .22
            assert min(render(fill="self", slope=.4, extent=extent, warp=warp)[0]) > .999
    for z in (-5.9, -6.1, -9.9, -10.1, -14, -20.1, -28):
        row = render(gap=3, quality=2, z=z)[0]
        assert max(abs(a-b) for a, b in zip(reference, row)) < .01, z

    assert max(render(gap=.02, bias=.03, fill="all")[0]) == 1.0
    assert max(render(gap=.02, bias=.005, fill="all")[0]) == 0.0
    # A close occluder over sloping faces must not disappear when the hardware
    # bilinear footprint spans more depth than the gap (the polygon light leaks).
    for slope in (.4, 2.0, 8.0):
        row = render(gap=.03, slope=slope, fill="all", z=-16)[0]
        assert max(row) < .001, ("grazing contact leak", slope, max(row))
    disabled, old = render(angle=0)
    assert disabled == old, "off must preserve existing PCF exactly"
    legacy, old = render(prog=programs[1])
    assert legacy == old, "hardware fallback must preserve PCF"
    assert min(render(prog=programs[2])[0]) == 1.0, "shadows-off variant"
    assert min(render(z=-80)[0]) == 1.0, "beyond final cascade"
    # Minimum softness widens contacts, including pixels where the sparse
    # blocker search misses the caster, without exceeding the maximum.
    for quality in range(3):
        hard = render(gap=.03, quality=quality)[0]
        soft = render(gap=.03, minimum=.12, quality=quality)[0]
        assert width(soft) > width(hard) + 10
        capped = render(gap=.03, minimum=.5, radius=.05, quality=quality)[0]
        assert width(capped) < width(soft)
        flat = render(fill="self", minimum=.12, slope=2, z=-16)[0]
        assert min(flat) > .999, ("minimum self shadow", min(flat), flat[120:130])

    for spot in (1, 2):
        for quality in range(3):
            assert min(render(spot=spot, fill="empty", quality=quality)[0]) == 1.0
            assert max(render(spot=spot, fill="all", quality=quality)[0]) == 0.0
            near = render(spot=spot, gap=.03, emitter=.5, quality=quality)[0]
            far = render(spot=spot, gap=2, emitter=.5, quality=quality)[0]
            assert width(far) > width(near) + 12, (spot, quality, width(near), width(far))
            small = render(spot=spot, gap=2, emitter=.05, quality=quality)[0]
            assert width(far) > width(small) + 10
            soft = render(spot=spot, gap=.03, minimum=.12, quality=quality)[0]
            assert width(soft) > width(near) + 10
            assert min(render(spot=spot, fill="self", slope=.4, quality=quality, minimum=.12)[0]) > .999
        disabled, old = render(spot=spot, angle=0)
        assert disabled == old, "projector off preserves PCF"
        fallback, old = render(spot=spot, prog=programs[4])
        assert fallback == old, "projector hardware fallback preserves PCF"
        assert min(render(spot=spot, z=-80)[0]) == 1.0
        gather = render(spot=spot, gap=2, emitter=.5)[0]
        fetch = render(spot=spot, gap=2, emitter=.5, prog=programs[5])[0]
        assert max(abs(a-b) for a,b in zip(gather, fetch)) < .001, "GLSL 330 filtering agrees with gather"

    for spot in (0, 1, 2):
        for slope in (0.0, .4):
            row = render(spot=spot, fill="all", gap=.03, minimum=.02, slope=slope,
                         discontinuity=True, prepared=True)[0]
            assert max(row[129:]) < .001, ("silhouette quad leak", spot, slope, max(row[129:]))

    # A nearby overlapping surface can be closer in depth than the next
    # sample on a sloping face. Nearest-depth normal selection picks it and
    # tilts the shadow filter, leaking light through an actual close blocker.
    for spot in (0, 1, 2):
        for quality in range(3):
            for slope in (-.4, .4):
                row = render(spot=spot, fill="all", gap=.03, minimum=.12, slope=slope,
                             discontinuity=True, depth_step=.01*slope, prepared=True,
                             quality=quality)[0]
                assert max(row[129:]) < .001, ("nearby surface contact leak", spot, quality, slope, max(row[129:]))

    # A disk emitter is fixed in the projector's plane. At the same axial
    # depth its world-space softness must not stretch toward the cone edge.
    for spot in (1, 2):
        center = render(spot=spot, gap=2, emitter=.5, quality=2)[0]
        off_axis = render(spot=spot, gap=2, emitter=.5, quality=2, x_offset=2.0)[0]
        assert abs(width(center) - width(off_axis)) <= 2, ("projector off-axis stretch", spot, width(center), width(off_axis))

    # A grazing receiver plane can extrapolate beyond the projector far
    # plane. Clear depth is still empty space, never an occluder.
    for spot in (1, 2):
        row = render(spot=spot, fill="empty", slope=20, z=-40, minimum=.5)[0]
        assert min(row) > .999, ("projector clear-depth shadow", spot, min(row))

    # A steep receiver behind an unrelated wall must stay shadowed. The
    # receiver's infinite plane used to extrapolate in front of the wall;
    # changing the sun angle then changed which faces leaked light. Cover
    # both forward/deferred precision and both supported sampling variants.
    for spot in (0, 1, 2):
        for slope in (-200, -20, 20, 200):
            for prepared in (False, True):
                for prog in (programs[3], programs[5]):
                    row = render(spot=spot, fill="all", gap=1, minimum=.02,
                                 slope=slope, caster_slope=0, view_scale=.001,
                                 prepared=prepared, quantized=prepared, prog=prog)[0]
                    assert max(row) < .001, ("wall behind grazing receiver", spot, slope, prepared, max(row))

    # Analytic visibility of a circular emitter behind a straight blocker
    # edge (the area of a circular segment). The blocker is at z=-2 while
    # the receiver tilts through z=-4. This independently checks perspective
    # softness; averaging extrapolated receiver gaps produced up to 39% error.
    for spot in (0, 1, 2):
        for slope in (0, .4, 2, 4):
            expected = []
            for i in range(WIDTH):
                x = ((i + .5) / WIDTH - .5) * 2
                radius = max(2 - slope * x, 0) * (.25 / 2 if spot else math.tan(math.radians(2.5)))
                q = max(-1, min(1, x / max(radius, .000001)))
                expected.append(.5 + (math.asin(q) + q * math.sqrt(max(1-q*q, 0))) / math.pi)
            for prog in (programs[3], programs[5]):
                row = render(spot=spot, gap=2, emitter=.5, quality=2, slope=slope,
                             caster_slope=0, prog=prog)[0]
                error = max(abs(a-b) for a,b in zip(row, expected))
                assert error < .04, ("tilted shadow receiver", spot, slope, error)

    # Camera D24 quantization is separate from shadow-map precision. Small
    # camera moves used to make fully lit far terrain flip to full shadow.
    for distance in (40, 80, 160):
        for phase in (-.005, 0, .005):
            for slope in (.1, .4, 2.0):
                z = -distance + phase
                row = render(fill="self", z=z, slope=slope, extent=128, minimum=.14,
                             bias=.004, quantized=True, view_scale=16, prepared=True)[0]
                assert min(row) > .999, ("distant terrain acne", z, slope, min(row))
                row = render(fill="all", gap=.5, z=z, slope=slope, extent=128, minimum=.14,
                             bias=.004, quantized=True, view_scale=16, prepared=True)[0]
                assert max(row) < .001, ("distant cast shadow lost", z, slope, max(row))

    for z in (-4, -12, -24):
        row = render(fill="all", gap=.03, z=z, slope=.4, extent=8, minimum=.02,
                     bias=.004, quantized=True, prepared=True)[0]
        assert max(row) < .001, ("near contact lost to precision correction", z, max(row))

    # Off-axis distant receivers: camera depth error also moves shadow UV.
    # Sweep camera phase and coarse cascade texels on an unobstructed plane.
    for distance in (40, 80, 160):
        for phase in (-.005, 0, .005):
            for slope in (-20, -2, 2, 20):
                row = render(fill="self", z=-distance+phase, slope=slope,
                             extent=128, minimum=.01, bias=.0035, angle=1.45, quantized=True,
                             view_scale=.1, x_offset=math.copysign(40, slope), prepared=True)[0]
                assert min(row) > .999, ("off-axis plane acne", distance, phase, slope, min(row))

    # A narrow blocker should still cast a broad penumbra outside its hard
    # silhouette. Compare against disk-emitter integration, not PCSS itself.
    def disk_cdf(x):
        q = max(-1, min(1, x))
        return .5 + (math.asin(q) + q*math.sqrt(max(0,1-q*q))) / math.pi
    row = render(fill="strip", gap=3, extent=1, view_scale=.125,
                 angle=1.45, minimum=.01, quality=1)[0]
    radius = 3*math.tan(math.radians(1.45)*.5)
    expected = [1-(disk_cdf((.015625-x)/radius)-disk_cdf((-.015625-x)/radius))
                for x in (((i+.5)/WIDTH-.5)*.25 for i in range(WIDTH))]
    error = max(abs(a-b) for a,b in zip(row,expected))
    assert error < .08, ('narrow blocker penumbra collapse',error)
    print(f'Narrow blocker visibility error: {error:.4f}')
    worst_penumbra_error = 0.0
    for gap in (.5,1,3):
        for angular_size in (.53,1.45,5):
            for warp in (-.07,0,.07):
                row = render(fill="strip",gap=gap,extent=1,view_scale=.25,angle=angular_size,
                             minimum=.01,quality=1,warp=warp,strip_half_width=.03125)[0]
                radius = max(.01,gap*math.tan(math.radians(angular_size)*.5))
                expected = [1-(disk_cdf((.03125-x)/radius)-disk_cdf((-.03125-x)/radius))
                            for x in (((i+.5)/WIDTH-.5)*.5 for i in range(WIDTH))]
                error = max(abs(a-b) for a,b in zip(row,expected))
                worst_penumbra_error = max(worst_penumbra_error,error)
                assert error < .1, ('strip penumbra',gap,angular_size,warp,error)
    print(f'Worst strip penumbra visibility error: {worst_penumbra_error:.4f}')

    # Refitting a sun cascade must not change the physical search/filter disk.
    # Keep the caster, receiver, light and texel density fixed while changing
    # the depth range, then rotate/warp the map like generateSunShadow does.
    # This grazing wall makes a displaced search strongly bias blocker depth.
    depth_refit_error = 0.0
    warp_refit_error = 0.0
    warp_width_ratio = 1.0
    for quality in (0, 1, 2):
        args = dict(fill='edge', gap=.1, extent=4, view_scale=.15, angle=1.71,
                    minimum=.01, quality=quality, slope=-20, receiver_floor=True, map_size=512)
        reference = render(**args, depth_range=512)[0]
        for depth_range in (64, 128):
            row = render(**args, depth_range=depth_range)[0]
            error = max(abs(a-b) for a,b in zip(reference, row))
            depth_refit_error = max(depth_refit_error, error)
            assert error < .002, ('sun cascade depth changed softness', quality, depth_range, error)
        widths = []
        for warp in (-.3, 0, .3):
            for rotation in (0, .7, 1.4):
                row = render(**args, depth_range=512, warp=warp, shadow_angle=rotation)[0]
                error = sum(abs(a-b) for a,b in zip(reference, row)) / WIDTH
                warp_refit_error = max(warp_refit_error, error)
                widths.append(width(row))
                assert error < .035, ('sun cascade warp changed softness', quality, warp, rotation, error)
        ratio = max(widths) / min(widths)
        warp_width_ratio = max(warp_width_ratio, ratio)
        assert ratio < 1.15, ('sun cascade warp changed edge width', quality, widths)
    print(f'Cascade depth-refit visibility difference: {depth_refit_error:.6f}')
    print(f'Cascade warp-refit mean visibility difference: {warp_refit_error:.6f}; edge width ratio: {warp_width_ratio:.4f}')

    # Combine real perspective camera rays, D24 reconstruction and cascade
    # refits. Measure the 10-90% edge width on the wall, not in screen pixels.
    wall_widths = []
    for orbit, warp, rotation, depth_range in ((-.6,-.3,0,64), (0,0,.7,128), (.6,.3,1.4,512)):
        slope = -4
        camera_angle = math.atan(slope) + orbit
        row = render(fill='edge', gap=.5, extent=4, angle=1.71, minimum=.01, quality=1, slope=slope,
                     receiver_floor=True, map_size=512, warp=warp, shadow_angle=rotation, depth_range=depth_range,
                     perspective=True, camera_pitch=True, camera_angle=camera_angle, prepared=True, quantized=True)[0]
        c, s = math.cos(camera_angle), math.sin(camera_angle)
        wall_x = []
        for i in range(WIDTH):
            ray = ((i+.5)/WIDTH*2-1) * .26794919
            dx, dz = c*ray+s, s*ray-c
            distance = (-4*slope*s-4*c) / (dz-slope*dx)
            wall_x.append(-4*s+distance*dx)
        def crossing(level):
            for i in range(1, WIDTH):
                if row[i-1] < level <= row[i]:
                    return wall_x[i-1] + (wall_x[i]-wall_x[i-1]) * (level-row[i-1]) / (row[i]-row[i-1])
            raise AssertionError(('wall edge outside camera', orbit, level))
        wall_widths.append((crossing(.9)-crossing(.1)) * math.sqrt(1+slope*slope))
    assert max(wall_widths)/min(wall_widths) < 1.08, ('orbit changed wall softness', wall_widths)
    print('Wall penumbra width over left/front/right orbits (mm):', [round(v*1000,3) for v in wall_widths])

    for i in range(6, 12):
        gl.BindSampler(i, 0)

    # Preserve PCSS contacts in RBA while continuing to blur AO in G.
    blur = program("", (SHADERS / "blurLightF.glsl").read_text() + """
        uniform int test_surface;
        uniform float test_scale, test_tilt;
        vec4 getPosition(vec2 tc) {
            return vec4(tc*test_scale, -4.0 + (test_surface == 1 && tc.x >= 0.5 ? 2.0 : 0.0)
                + (test_surface == 3 ? test_tilt*tc.x*test_scale : 0.0), 1);
        }
        vec4 getNorm(vec2 tc) {
            if (test_surface == 2 && tc.x >= 0.5) return vec4(0,1,0,0);
            return vec4(normalize(vec3(test_surface == 3 ? -test_tilt : 0.0,0,1)),0);
        }
    """, helpers=())
    gl.ActiveTexture(0x84C0 + 13)
    gl.BindTexture(TEXTURE, obj(gl.GenTextures))
    input_values = [float(x % 2) for y in range(3) for x in range(WIDTH) for channel in range(4)]
    gl.TexImage2D(TEXTURE, 0, 0x8814, WIDTH, 3, 0, RGBA, FLOAT, (F * len(input_values))(*input_values))
    for param, value in ((0x2801, 0x2600), (0x2800, 0x2600), (0x2802, 0x812F), (0x2803, 0x812F)):
        gl.TexParameteri(TEXTURE, param, value)
    uniform(blur, "lightMap", 13, integer=True)
    uniform(blur, 'test_scale', 1.024)
    uniform(blur, "screen_res", WIDTH, 3)
    uniform(blur, "delta", 1, 0)
    uniform(blur, "kern_scale", 1)
    for i in range(4):
        uniform(blur, f"kern[{i}]", 1/(i+1), 1/(i+1), i*.5)
    outputs = []
    for enabled in (0, 1):
        uniform(blur, "pcss_enabled", enabled, integer=True)
        gl.DrawArrays(4, 0, 3)
        output = (F * (WIDTH * 4))()
        gl.ReadPixels(0, 1, WIDTH, 1, RGBA, FLOAT, output)
        outputs.append(list(output))
        assert gl.GetError() == 0
        cases += 1
    assert outputs[1][::4] == [float(x % 2) for x in range(WIDTH)]
    assert any(.1 < value < .9 for value in outputs[0][::4])
    for channel in (2, 3):
        assert outputs[1][channel::4] == outputs[1][::4]
    assert outputs[0][1::4] == outputs[1][1::4]
    # With GTAO enabled its separately denoised green channel must survive
    # either shadow mode, while the other channels behave exactly as before.
    uniform(blur, "gtao_enabled", 1, integer=True)
    for enabled in (0, 1):
        uniform(blur, "pcss_enabled", enabled, integer=True)
        gl.DrawArrays(4, 0, 3)
        output = (F * (WIDTH * 4))()
        gl.ReadPixels(0, 1, WIDTH, 1, RGBA, FLOAT, output)
        assert list(output)[1::4] == [float(x % 2) for x in range(WIDTH)]
        for channel in (0, 2, 3):
            assert list(output)[channel::4] == outputs[enabled][channel::4]
        assert gl.GetError() == 0
        cases += 1
    # Cleanup filters shadow visibility only. A/B off, normalization, rough
    # sampling, sloping planes, depth silhouettes and sharp normal boundaries.
    uniform(blur, 'pcss_enabled', 1, integer=True)
    uniform(blur, 'pcss_cleanup_only', 1, integer=True)
    def cleanup(pattern, sigma=1.5, surface=0, vertical=False, ao=False, scale=1.024, tilt=.4):
        nonlocal cases
        pixels = [v for y in range(3) for x in range(WIDTH) for v in pattern(x,y)]
        gl.TexImage2D(TEXTURE, 0, 0x8814, WIDTH, 3, 0, RGBA, FLOAT, (F*len(pixels))(*pixels))
        uniform(blur, 'pcss_cleanup', sigma)
        uniform(blur, 'test_surface', surface, integer=True)
        uniform(blur, 'test_scale', scale)
        uniform(blur, 'test_tilt', tilt)
        uniform(blur, 'pcss_cleanup_only', int(not ao), integer=True)
        uniform(blur, 'gtao_enabled', int(not ao), integer=True)
        uniform(blur, 'delta', 0 if vertical else 1, 1 if vertical else 0)
        gl.DrawArrays(4,0,3)
        output = (F*(WIDTH*4))()
        gl.ReadPixels(0,1,WIDTH,1,RGBA,FLOAT,output)
        assert gl.GetError() == 0
        assert all(math.isfinite(v) and -1e-6 <= v <= 1+1e-6 for v in output), (min(output),max(output))
        cases += 1
        return [list(output)[i::4] for i in range(4)]

    stripes = lambda x,y: (float(x%2), .37, float(x%2), float(x%2))
    off = cleanup(stripes, 0)
    assert off[0] == [float(x%2) for x in range(WIDTH)]
    smooth = cleanup(stripes)
    assert max(smooth[0][8:-8])-min(smooth[0][8:-8]) < .02
    for channel in (0,2,3):
        assert smooth[channel] == smooth[0]
    assert max(abs(v-.37) for v in smooth[1]) < 1e-6
    for sigma in (.25,1.5,3):
        for vertical in (False,True):
            constant = cleanup(lambda x,y: (.2,.37,.7,.4),sigma,vertical=vertical)
            for channel, expected in enumerate((.2,.37,.7,.4)):
                assert max(abs(v-expected) for v in constant[channel]) < 1e-6
    step = lambda x,y: (float(x>=WIDTH//2), .37, float(x>=WIDTH//2), float(x>=WIDTH//2))
    flat = cleanup(step)
    assert 0 < flat[0][127] < flat[0][128] < 1
    assert abs(sum(flat[0])-WIDTH/2) < .001
    tilted = cleanup(step,surface=3)
    assert max(abs(a-b) for a,b in zip(flat[0],tilted[0])) < 1e-5
    for surface in (1,2):
        for sigma in (1.5,3):
            edge = cleanup(step,sigma,surface)
            assert max(abs(v-float(x>=WIDTH//2)) for x,v in enumerate(edge[0])) < 1e-6, ('cleanup crossed surface',surface,sigma)
    vertical = cleanup(lambda x,y: (float(y==1),.37,float(y==1),float(y==1)),vertical=True)
    assert .3 < vertical[0][128] < .5
    old_ao = cleanup(lambda x,y: (float(x%2),float(x%2),0,1),0,ao=True)
    new_ao = cleanup(lambda x,y: (float(x%2),float(x%2),0,1),1.5,ao=True)
    assert old_ao[1] == new_ao[1], 'cleanup must not change legacy AO filtering'
    # At 2x/4x/8x magnification the cleanup must retain its physical spread,
    # until the bounded screen-space kernel is reached. Measure an impulse's
    # second moment in metres, independently of how the shader picks taps.
    spreads = []
    for scale in (1.024,.512,.256,.128):
        impulse = cleanup(lambda x,y: (float(x==128),.37,0,1),scale=scale)[0]
        spread = math.sqrt(sum((x-128)**2*v for x,v in enumerate(impulse))/sum(impulse))*scale/WIDTH
        spreads.append(spread)
        for surface in (1,2):
            edge = cleanup(step,3,surface,scale=scale)[0]
            assert max(abs(v-float(x>=128)) for x,v in enumerate(edge)) < 1e-6, ('zoomed cleanup crossed surface',scale,surface)
    assert max(spreads)/min(spreads) < 1.08, ('cleanup vanished with magnification',spreads)
    print('Cleanup world spread over 1x/2x/4x/8x zoom (mm):', [round(v*1000,3) for v in spreads])
    spreads = []
    for tilt in (0, 1, 2):
        impulse = cleanup(lambda x,y: (float(x==128),.37,0,1), surface=3, scale=.256, tilt=tilt)[0]
        spread = math.sqrt(sum((x-128)**2*v for x,v in enumerate(impulse))/sum(impulse)) * .256/WIDTH * math.sqrt(1+tilt*tilt)
        spreads.append(spread)
    assert max(spreads)/min(spreads) < 1.08, ('cleanup changes world spread with wall angle', spreads)
    print('Cleanup world spread over wall angles 0/45/63 degrees (mm):', [round(v*1000,3) for v in spreads])
    print('Cleanup: sampling steps smoothed; constants, depth/normal edges and AO preserved')
    print(f"PASS: {cases} PCSS GPU cases on {gl.GetString(0x1F01).decode()}")


if __name__ == "__main__":
    # The preferences are ordinary saved controls, so Apply/Cancel and graphics
    # preset capture follow the existing panel's recursive control collection.
    settings = ET.parse(ROOT / "indra/newview/app_settings/settings.xml").getroot().find("map")
    keys = [element.text for element in settings if element.tag == "key"]
    assert len(keys) == len(set(keys)), "duplicate saved setting"
    panel = ET.parse(ROOT / "indra/newview/skins/default/xui/en/panel_preferences_graphics1.xml")
    for name in ("RenderPCSSEnabled", "RenderPCSSLightSize", "RenderPCSSMaxSoftness", "RenderPCSSMinSoftness", "RenderPCSSProjectorSize", "RenderPCSSBias", "RenderPCSSQuality", "RenderPCSSCleanup"):
        assert name in keys and panel.find(f".//*[@control_name='{name}']") is not None
    sdl, window, ctx, gl = context()
    try:
        run(sdl, gl)
    finally:
        sdl.SDL_GL_DestroyContext(ctx)
        sdl.SDL_DestroyWindow(window)
        sdl.SDL_Quit()
