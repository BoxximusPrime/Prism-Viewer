"""Hidden-context depth retention/layer isolation using the production opaque shadow shaders."""
import ctypes as C
from test_exact_oit_gpu import context, U, I, P, F, ROOT

def main():
 sdl,window,ctx,gl=context()
 try:
  for name,ret,args in [('DepthFunc',None,[U]),('CopyImageSubData',None,[U,U,I,I,I,I,U,U,I,I,I,I,I,I,I]),('BlitFramebuffer',None,[I,I,I,I,I,I,I,I,U,U]),('Scissor',None,[I,I,I,I]),('Disable',None,[U]),('GetIntegerv',None,[U,P]),('PolygonMode',None,[U,U]),('TexImage3D',None,[U,I,I,I,I,I,I,U,U,P]),('FramebufferTextureLayer',None,[U,U,U,I,I]),('DrawBuffer',None,[U]),('ReadBuffer',None,[U]),('Clear',None,[U]),('ClearDepth',None,[C.c_double]),('Enable',None,[U]),('UniformMatrix4fv',None,[I,I,C.c_ubyte,P])]:
   setattr(gl,name,C.WINFUNCTYPE(ret,*args)(sdl.SDL_GL_GetProcAddress(('gl'+name).encode())))
  mode=(I*2)();gl.GetIntegerv(0x0B40,mode)
  assert mode[0]==0x1B02 and mode[1] in [0,0x1B02], list(mode)
  gl.PolygonMode(0x0408,0x1B01);mode=(I*2)();gl.GetIntegerv(0x0B40,mode)
  assert mode[0]!=0x1B02
  gl.PolygonMode(0x0408,0x1B02)
  def obj(fn):
   v=U();fn(1,C.byref(v));return v.value
  program=gl.CreateProgram()
  shaders=ROOT/'indra/newview/app_settings/shaders/class1/deferred'
  for stage,file,stub in [(0x8B31,'shadowV.glsl','vec3 getHairDeformedPosition(vec3 p){return p;}'),(0x8B30,'shadowF.glsl','bool hairDepthCapture(float a,out vec4 r){return false;}')]:
   shader=gl.CreateShader(stage);src=C.c_char_p(('#version 430 core\n'+(shaders/file).read_text()+stub).encode())
   gl.ShaderSource(shader,1,C.byref(src),None);gl.CompileShader(shader)
   ok=I();gl.GetShaderiv(shader,0x8B81,C.byref(ok));assert ok.value,file
   gl.AttachShader(program,shader)
  gl.BindAttribLocation(program,0,b'position');gl.LinkProgram(program)
  ok=I();gl.GetProgramiv(program,0x8B82,C.byref(ok));assert ok.value
  gl.UseProgram(program)
  identity=(F*16)(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)
  for name in [b'modelview_matrix',b'projection_matrix']:gl.UniformMatrix4fv(gl.GetUniformLocation(program,name),1,0,identity)
  gl.BindVertexArray(obj(gl.GenVertexArrays));gl.BindBuffer(0x8892,obj(gl.GenBuffers))
  vertices=(F*9)(-1,-1,0,3,-1,0,-1,3,0);gl.BufferData(0x8892,C.sizeof(vertices),vertices,0x88E4)
  gl.EnableVertexAttribArray(0);gl.VertexAttribPointer(0,3,0x1406,0,0,None)
  gl.BindFramebuffer(0x8D40,obj(gl.GenFramebuffers));gl.DrawBuffer(0);gl.ReadBuffer(0)
  gl.Viewport(0,0,16,16);gl.Enable(0x0B71);gl.ClearDepth(1)
  tex=obj(gl.GenTextures);gl.BindTexture(0x8C1A,tex);gl.TexImage3D(0x8C1A,0,0x8CAC,16,16,2,0,0x1902,0x1406,None)
  def layer(n):
   gl.FramebufferTextureLayer(0x8D40,0x8D00,tex,0,n);assert gl.CheckFramebufferStatus(0x8D40)==0x8CD5
  def read():
   data=(U*256)();gl.ReadPixels(0,0,16,16,0x1902,0x1406,data);return list(data)
  def fresh():gl.Clear(0x100);gl.DrawArrays(4,0,3);return read()
  layer(0);a=fresh();assert len(set(a))==1 and a[0]<0x3f800000
  assert read()==a and fresh()==a
  layer(1);gl.Clear(0x100);empty=read();assert all(x==0x3f800000 for x in empty)
  layer(0);assert read()==a
  identity[14]=0.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'modelview_matrix'),1,0,identity)
  moved=fresh();assert moved!=a
  gl.Clear(0x100);assert read()==empty
  layer(1);assert read()==empty
  legacy=obj(gl.GenTextures);gl.BindTexture(0x0DE1,legacy);gl.TexImage2D(0x0DE1,0,0x8CAC,16,16,0,0x1902,0x1406,None)
  gl.FramebufferTexture2D(0x8D40,0x8D00,0x0DE1,legacy,0)
  assert fresh()==moved and gl.GetError()==0
  # D24 static depth composes exactly with fresh dynamic depth in a layered target.
  source_fbo=obj(gl.GenFramebuffers);gl.BindFramebuffer(0x8D40,source_fbo);gl.DrawBuffer(0);gl.ReadBuffer(0)
  source_tex=obj(gl.GenTextures);gl.BindTexture(0x0DE1,source_tex)
  gl.TexImage2D(0x0DE1,0,0x81A6,16,16,0,0x1902,0x1405,None)
  gl.TexParameteri(0x0DE1,0x2801,0x2600)
  gl.FramebufferTexture2D(0x8D40,0x8D00,0x0DE1,source_tex,0)
  assert gl.CheckFramebufferStatus(0x8D40)==0x8CD5
  identity[14]=.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'modelview_matrix'),1,0,identity)
  static_depth=fresh()
  combined_fbo=obj(gl.GenFramebuffers);gl.BindFramebuffer(0x8D40,combined_fbo);gl.DrawBuffer(0);gl.ReadBuffer(0)
  combined_tex=obj(gl.GenTextures);gl.BindTexture(0x8C1A,combined_tex)
  gl.TexImage3D(0x8C1A,0,0x81A6,16,16,2,0,0x1902,0x1405,None)
  gl.TexParameteri(0x8C1A,0x2801,0x2600)
  gl.FramebufferTextureLayer(0x8D40,0x8D00,combined_tex,0,1);gl.Clear(0x100)
  gl.FramebufferTextureLayer(0x8D40,0x8D00,combined_tex,0,0)
  assert gl.CheckFramebufferStatus(0x8D40)==0x8CD5
  def copy_static():
   gl.BindFramebuffer(0x8CA8,source_fbo)
   gl.BlitFramebuffer(0,0,16,16,0,0,16,16,0x100,0x2600)
   gl.BindFramebuffer(0x8CA8,combined_fbo)
  def dynamic(x):
   identity[14]=-.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'modelview_matrix'),1,0,identity)
   gl.Enable(0x0C11);gl.Scissor(x,0,8,16);gl.DrawArrays(4,0,3);gl.Disable(0x0C11)
  for x in [0,8]:
   copy_static();dynamic(x);split_depth=read()
   identity[14]=.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'modelview_matrix'),1,0,identity)
   fresh();dynamic(x);assert read()==split_depth
  copy_static();assert read()==static_depth # removed dynamic silhouette is gone
  gl.CopyImageSubData(source_tex,0x0DE1,0,0,0,0,combined_tex,0x8C1A,0,0,0,0,16,16,1)
  assert read()==static_depth and gl.GetError()==0
  dynamic(8)
  gl.CopyImageSubData(source_tex,0x0DE1,0,0,0,0,combined_tex,0x8C1A,0,0,0,0,16,16,1)
  assert read()==static_depth and gl.GetError()==0
  # Existing fullscreen copy shader must preserve a nonuniform D24 field exactly.
  copy_program=gl.CreateProgram()
  for stage,file in [(0x8B31,'copyV.glsl'),(0x8B30,'copyF.glsl')]:
   shader=gl.CreateShader(stage)
   src=C.c_char_p(('#version 430 core\n#define COPY_DEPTH 1\n'+(ROOT/'indra/newview/app_settings/shaders/class1/interface'/file).read_text()).encode())
   gl.ShaderSource(shader,1,C.byref(src),None);gl.CompileShader(shader)
   ok=I();gl.GetShaderiv(shader,0x8B81,C.byref(ok));assert ok.value,file
   gl.AttachShader(copy_program,shader)
  gl.BindAttribLocation(copy_program,0,b'position');gl.LinkProgram(copy_program)
  ok=I();gl.GetProgramiv(copy_program,0x8B82,C.byref(ok));assert ok.value
  gl.BindFramebuffer(0x8D40,source_fbo);dynamic(0);source_pattern=read()
  gl.BindFramebuffer(0x8D40,combined_fbo)
  gl.UseProgram(copy_program);gl.BindTexture(0x0DE1,source_tex)
  gl.DepthFunc(0x0207);gl.DrawArrays(4,0,3);gl.DepthFunc(0x0201)
  assert read()==source_pattern and gl.GetError()==0
  gl.UseProgram(program)
  gl.BindFramebuffer(0x8D40,source_fbo)
  identity[14]=.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'modelview_matrix'),1,0,identity);fresh()
  gl.BindFramebuffer(0x8D40,combined_fbo)
  gl.FramebufferTextureLayer(0x8D40,0x8D00,combined_tex,0,1);assert read()==empty
  gl.BindFramebuffer(0x8D40,source_fbo);assert read()==static_depth and gl.GetError()==0
  # Same-format one-layer array source copies into only the selected destination layer.
  source_array=obj(gl.GenTextures);gl.BindTexture(0x8C1A,source_array);gl.TexParameteri(0x8C1A,0x2801,0x2600)
  gl.TexImage3D(0x8C1A,0,0x81A6,16,16,1,0,0x1902,0x1405,None)
  gl.BindFramebuffer(0x8D40,source_fbo)
  gl.FramebufferTextureLayer(0x8D40,0x8D00,source_array,0,0)
  assert gl.CheckFramebufferStatus(0x8D40)==0x8CD5
  identity[14]=.5;gl.UniformMatrix4fv(gl.GetUniformLocation(program,b'modelview_matrix'),1,0,identity);fresh();dynamic(0);pattern=read()
  gl.BindFramebuffer(0x8D40,combined_fbo);gl.BindTexture(0x8C1A,combined_tex)
  gl.TexImage3D(0x8C1A,0,0x81A6,16,16,2,0,0x1902,0x1405,None)
  gl.FramebufferTextureLayer(0x8D40,0x8D00,combined_tex,0,0);gl.Clear(0x100)
  gl.FramebufferTextureLayer(0x8D40,0x8D00,combined_tex,0,1);gl.Clear(0x100)
  gl.CopyImageSubData(source_array,0x8C1A,0,0,0,0,combined_tex,0x8C1A,0,0,0,1,16,16,1)
  assert read()==pattern and gl.GetError()==0
  gl.FramebufferTextureLayer(0x8D40,0x8D00,combined_tex,0,0);assert read()==empty
  print('PASS: production rigid shadow shaders, exact forced refresh, retained depth, independent array layers, moved/removed caster and legacy parity, D24 static/dynamic composition, moved/removed dynamic silhouettes and copy layer isolation on',gl.GetString(0x1F01).decode())
 finally:
  sdl.SDL_GL_DestroyContext(ctx);sdl.SDL_DestroyWindow(window);sdl.SDL_Quit()
if __name__=='__main__':main()
