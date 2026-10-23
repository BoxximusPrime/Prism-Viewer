"""Rasterize production world vertex shaders at the reported skybox camera.

Uses real D24 depth; checks the reconstructed floor, not just matrix round trips.
Run: python scripts/tests/test_world_depth_precision_gpu.py [--glsl330]
"""
import ctypes as C
import math
import itertools
from pathlib import Path
import sys
from test_exact_oit_gpu import context, U, I, F
from test_pcss_mesh_gpu import inverse

ROOT = Path(__file__).resolve().parents[2]
WIDTH, HEIGHT = 344, 137

def dot(a,b): return sum(x*y for x,y in zip(a,b))
def cross(a,b): return [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]]
def unit(a): return [x/math.sqrt(dot(a,a)) for x in a]
def f32(x): return F(x).value
def product(a,b):
    result=[]
    for row in a:
        out=[]
        for c in range(4):
            value=f32(row[0]*b[0][c])
            for k in range(1,4): value=f32(value+f32(row[k]*b[k][c]))
            out.append(value)
        result.append(out)
    return result

def run(sdl,gl):
    for name,args in {'UniformMatrix4fv':[I,I,C.c_ubyte,C.POINTER(F)],
                      'Clear':[U], 'Enable':[U], 'Disable':[U], 'DepthFunc':[U],
                      'DrawBuffer':[U], 'ReadBuffer':[U], 'DeleteProgram':[U]}.items():
        setattr(gl,name,C.WINFUNCTYPE(None,*args)(sdl.SDL_GL_GetProcAddress(('gl'+name).encode())))
    def obj(gen):
        v=U(); gen(1,C.byref(v)); return v.value
    def program(source):
        prog=gl.CreateProgram()
        for kind,body in [(0x8B31,source+'\nvec3 getHairDeformedPosition(vec3 p) { return p; }\n'),
                          (0x8B30,'out vec4 color; void main(){color=vec4(1);}')]:
            shader=gl.CreateShader(kind)
            version=330 if '--glsl330' in sys.argv else 430
            text=C.c_char_p((f'#version {version} core\n'+body).encode())
            gl.ShaderSource(shader,1,C.byref(text),None); gl.CompileShader(shader)
            ok=I(); log=C.create_string_buffer(8192)
            gl.GetShaderiv(shader,0x8B81,C.byref(ok)); gl.GetShaderInfoLog(shader,len(log),None,log)
            assert ok.value,log.value.decode()
            gl.AttachShader(prog,shader); gl.DeleteShader(shader)
        gl.BindAttribLocation(prog,0,b'position'); gl.LinkProgram(prog)
        gl.GetProgramiv(prog,0x8B82,C.byref(ok)); gl.GetProgramInfoLog(prog,len(log),None,log)
        assert ok.value,log.value.decode()
        return prog
    def matrix(prog,name,rows):
        data=(F*16)(*(rows[r][c] for c in range(4) for r in range(4)))
        gl.UniformMatrix4fv(gl.GetUniformLocation(prog,name.encode()),1,0,data)
    gl.BindVertexArray(obj(gl.GenVertexArrays)); gl.BindBuffer(0x8892,obj(gl.GenBuffers))
    gl.EnableVertexAttribArray(0); gl.VertexAttribPointer(0,3,0x1406,0,0,None)
    gl.BindFramebuffer(0x8D40,obj(gl.GenFramebuffers))
    depth=obj(gl.GenTextures); gl.BindTexture(0x0DE1,depth)
    gl.TexImage2D(0x0DE1,0,0x81A6,WIDTH,HEIGHT,0,0x1902,0x1406,None)
    gl.TexParameteri(0x0DE1,0x2801,0x2600); gl.TexParameteri(0x0DE1,0x2800,0x2600)
    gl.FramebufferTexture2D(0x8D40,0x8D00,0x0DE1,depth,0)
    gl.DrawBuffer(0); gl.ReadBuffer(0)
    assert gl.CheckFramebufferStatus(0x8D40)==0x8CD5
    gl.Enable(0x0B71); gl.DepthFunc(0x0201); gl.Disable(0x0B44)
    gl.Viewport(0,0,WIDTH,HEIGHT)
    forward=unit([.4579293132,.3591387272,-.8132158518])
    right=unit(cross(forward,[.6398962736,.5018494129,.5819621086])); up=cross(right,forward)
    focal=1/math.tan(math.pi/6); near,far=.1,256
    projection=[[f32(x) for x in row] for row in [[focal/(3440/1369),0,0,0],[0,focal,0,0],
                [0,0,-(far+near)/(far-near),-2*far*near/(far-near)],[0,0,-1,0]]]
    inv=inverse(projection)
    shader_root=ROOT/'indra/newview/app_settings/shaders/class1/deferred'
    sources={name:(shader_root/name).read_text() for name in ['diffuseNoColorV.glsl','shadowV.glsl']}
    sources['separate control']='uniform mat4 modelview_matrix, projection_matrix; in vec3 position; void main(){gl_Position=projection_matrix*(modelview_matrix*vec4(position,1));}'
    failures=[]
    for name,source in sources.items():
        prog=program(source); gl.UseProgram(prog)
        for height,shift in itertools.product((0,1500,3000,4000),(0,.02,-.02)):
            eye=[9.869455+shift,239.57338,height+5.776611]
            view=[[f32(x) for x in axis]+[f32(-dot(axis,eye))] for axis in [right,up,[-x for x in forward]]]+[[0,0,0,1]]
            for uniform,rows in [('modelview_matrix',view),('projection_matrix',projection),('modelview_projection_matrix',product(projection,view))]: matrix(prog,uniform,rows)
            corners=[(-30,210,height),(60,210,height),(60,290,height),(-30,210,height),(60,290,height),(-30,290,height)]
            vertices=(F*18)(*(x for v in corners for x in v)); gl.BufferData(0x8892,C.sizeof(vertices),vertices,0x88E4)
            gl.Clear(0x0100); gl.DrawArrays(0x0004,0,6)
            pixels=(F*(WIDTH*HEIGHT))(); gl.ReadPixels(0,0,WIDTH,HEIGHT,0x1902,0x1406,pixels)
            normal=[row[2] for row in view[:3]]
            point=[row[2]*height+row[3] for row in view[:3]]
            errors=[]
            for y in range(8,HEIGHT-8):
                for x in range(8,WIDTH-8):
                    d=pixels[y*WIDTH+x]
                    if d>=1: continue
                    ndc=[(x+.5)/WIDTH*2-1,(y+.5)/HEIGHT*2-1,d*2-1,1]
                    pos=[dot(row,ndc) for row in inv]; pos=[v/pos[3] for v in pos[:3]]
                    errors.append(abs(dot(normal,[a-b for a,b in zip(pos,point)])))
            assert len(errors)>1000
            worst=max(errors)
            print(f'{name}, {height} m, shift {shift}: max floor error {worst*1000:.4f} mm',flush=True)
            if worst>.0005: failures.append((name,height,worst))
        gl.DeleteProgram(prog)
    assert gl.GetError()==0
    assert not failures,failures
    print('PASS', 'world D24 depth precision on',gl.GetString(0x1F01).decode())

if __name__=='__main__':
    sdl,window,ctx,gl=context()
    try: run(sdl,gl)
    finally:
        sdl.SDL_GL_DestroyContext(ctx); sdl.SDL_DestroyWindow(window); sdl.SDL_Quit()
