"""GPU regression for production legacy/PBR cutout and blended shadow inputs."""
import ctypes as C
from test_exact_oit_gpu import context,U,I,P,F,ROOT

def main():
 sdl,window,ctx,gl=context()
 try:
  for name,ret,args in [('DrawBuffer',None,[U]),('ReadBuffer',None,[U]),('Clear',None,[U]),('ClearDepth',None,[C.c_double]),('Enable',None,[U]),('UniformMatrix4fv',None,[I,I,C.c_ubyte,P]),('Uniform4fv',None,[I,I,P]),('VertexAttrib4f',None,[U,F,F,F,F]),('VertexAttrib2f',None,[U,F,F])]:
   setattr(gl,name,C.WINFUNCTYPE(ret,*args)(sdl.SDL_GL_GetProcAddress(('gl'+name).encode())))
  def obj(fn):
   n=U();fn(1,C.byref(n));return n.value
  gl.BindVertexArray(obj(gl.GenVertexArrays));gl.BindBuffer(0x8892,obj(gl.GenBuffers))
  v=(F*9)(-1,-1,0,3,-1,0,-1,3,0);gl.BufferData(0x8892,C.sizeof(v),v,0x88E4)
  gl.EnableVertexAttribArray(0);gl.VertexAttribPointer(0,3,0x1406,0,0,None)
  gl.BindFramebuffer(0x8D40,obj(gl.GenFramebuffers));gl.DrawBuffer(0);gl.ReadBuffer(0)
  depth=obj(gl.GenTextures);gl.BindTexture(0x0DE1,depth);gl.TexImage2D(0x0DE1,0,0x8CAC,16,16,0,0x1902,0x1406,None)
  gl.FramebufferTexture2D(0x8D40,0x8D00,0x0DE1,depth,0);assert gl.CheckFramebufferStatus(0x8D40)==0x8CD5
  gl.Viewport(0,0,16,16);gl.Enable(0x0B71);gl.ClearDepth(1)
  alpha=obj(gl.GenTextures);gl.BindTexture(0x0DE1,alpha)
  pixels=(F*8)(1,1,1,.25,1,1,1,1)
  def upload():gl.TexImage2D(0x0DE1,0,0x8814,2,1,0,0x1908,0x1406,pixels)
  upload();gl.TexParameteri(0x0DE1,0x2801,0x2600);gl.TexParameteri(0x0DE1,0x2800,0x2600)
  shaders=ROOT/'indra/newview/app_settings/shaders/class1/deferred'
  util=(shaders/'textureUtilV.glsl').read_text();util=util[util.index('vec2 khr_texture_transform'):util.index('vec2 terrain_texture_transform')]
  for vertex,fragment in [('shadowAlphaMaskV.glsl','shadowAlphaMaskF.glsl'),('pbrShadowAlphaMaskV.glsl','pbrShadowAlphaMaskF.glsl'),('pbrShadowAlphaMaskV.glsl','pbrShadowAlphaBlendF.glsl')]:
   program=gl.CreateProgram()
   for stage,file,extra in [(0x8B31,vertex,'vec3 getHairDeformedPosition(vec3 p){return p;}void passTextureIndex(){}'+util),(0x8B30,fragment,'bool hairDepthCapture(float a,out vec4 r){return false;}')]:
    prefix='uniform sampler2D diffuseMap;vec4 diffuseLookup(vec2 uv){return texture(diffuseMap,uv);}' if file=='shadowAlphaMaskF.glsl' else ''
    src=C.c_char_p(('#version 430 core\n'+prefix+(shaders/file).read_text()+extra).encode());shader=gl.CreateShader(stage)
    gl.ShaderSource(shader,1,C.byref(src),None);gl.CompileShader(shader)
    ok=I();log=C.create_string_buffer(8192);gl.GetShaderiv(shader,0x8B81,C.byref(ok));gl.GetShaderInfoLog(shader,len(log),None,log);assert ok.value,log.value
    gl.AttachShader(program,shader)
   for loc,name in enumerate([b'position',b'diffuse_color',b'texcoord0']):gl.BindAttribLocation(program,loc,name)
   gl.LinkProgram(program);ok=I();gl.GetProgramiv(program,0x8B82,C.byref(ok));assert ok.value
   gl.UseProgram(program);gl.VertexAttrib4f(1,1,1,1,1);gl.VertexAttrib2f(2,.75,.5)
   identity=(F*16)(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)
   for name in [b'modelview_matrix',b'projection_matrix',b'texture_matrix0']:gl.UniformMatrix4fv(gl.GetUniformLocation(program,name),1,0,identity)
   packed=(F*8)(1,1,0,0,0,0,0,0);gl.Uniform4fv(gl.GetUniformLocation(program,b'texture_base_color_transform'),2,packed)
   cutoff=gl.GetUniformLocation(program,b'minimum_alpha');gl.Uniform1f(cutoff,.5)
   gl.Uniform1f(gl.GetUniformLocation(program,b'shadow_target_width'),16)
   def render():
    gl.Clear(0x100);gl.DrawArrays(4,0,3);out=(F*256)();gl.ReadPixels(0,0,16,16,0x1902,0x1406,out);return list(out)
   gl.TexParameteri(0x0DE1,0x2802,0x2901);pixels[3]=.25;upload()
   full=render();assert all(x<1 for x in full)
   gl.VertexAttrib2f(2,.25,.5);cut=render();assert cut!=full
   if fragment!='pbrShadowAlphaBlendF.glsl':
    gl.Uniform1f(cutoff,.1);assert render()!=cut;gl.Uniform1f(cutoff,.5)
   identity[12]=.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'texture_matrix0'),1,0,identity);assert render()==full
   identity[12]=0;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'texture_matrix0'),1,0,identity)
   gl.VertexAttrib2f(2,1.25,.5);repeat=render();gl.TexParameteri(0x0DE1,0x2802,0x812F);assert render()!=repeat
   gl.VertexAttrib2f(2,.25,.5);pixels[3]=1;upload();assert render()==full
   assert gl.GetError()==0
  print('PASS: production legacy/PBR mask and blend depth responds to alpha uploads, cutoffs, UV transforms and sampler addressing')
 finally:
  sdl.SDL_GL_DestroyContext(ctx);sdl.SDL_DestroyWindow(window);sdl.SDL_Quit()
if __name__=='__main__':main()
