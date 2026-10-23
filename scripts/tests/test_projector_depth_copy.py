"""Run production render-target depth-copy guards and GL state restoration."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r'''
#include <cassert>
#define LL_DARWIN 0
using U32=unsigned;using GLint=int;
enum{GL_READ_FRAMEBUFFER_BINDING,GL_SCISSOR_TEST,GL_READ_FRAMEBUFFER,GL_DEPTH_BUFFER_BIT,GL_NEAREST,GL_NO_ERROR,GL_DRAW_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER,GL_TEXTURE_2D,GL_TEXTURE_2D_ARRAY};
int read_fbo=88,error=GL_NO_ERROR,copies=0;bool scissor=true;
void glGetIntegerv(int,int* out){*out=read_fbo;}
void glBindFramebuffer(int target,int fbo){assert(target==GL_READ_FRAMEBUFFER);read_fbo=fbo;}
void glBlitFramebuffer(int,int,int w,int h,int,int,int dw,int dh,int mask,int filter){assert(w==dw&&h==dh&&mask==GL_DEPTH_BUFFER_BIT&&filter==GL_NEAREST&&!scissor);++copies;}
int glGetError(){return error;}
struct LLGLDisable{bool old=scissor;LLGLDisable(int){scissor=false;}~LLGLDisable(){scissor=old;}};
struct {float mGLVersion=4.1f;}gGLManager;
struct LLTexUnit{enum{TT_TEXTURE,TT_TEXTURE_ARRAY};};
int image_copies=0,attached_layer=3;
void glGetFramebufferAttachmentParameteriv(int,int,int,int* layer){*layer=attached_layer;}
void imageCopy(unsigned,int,int,int,int,int,unsigned,int target,int,int,int,int layer,int w,int h,int depth){
assert(w==16&&h==16&&depth==1);assert(layer==(target==GL_TEXTURE_2D_ARRAY?attached_layer:0));++image_copies;}
auto glCopyImageSubData=&imageCopy;
struct Render{void flush(){}}gGL;
struct LLRenderTarget{unsigned mDepth=1,mFBO=2,mResX=16,mResY=16,mDepthLayers=1;int mUsage=LLTexUnit::TT_TEXTURE;static LLRenderTarget* sBoundTarget;bool copyDepthTo(LLRenderTarget&);};
LLRenderTarget* LLRenderTarget::sBoundTarget=nullptr;
'''
MAIN=r'''
int main(){LLRenderTarget source,dest;dest.mFBO=3;LLRenderTarget::sBoundTarget=&dest;
assert(source.copyDepthTo(dest));assert(copies==1&&read_fbo==88&&scissor);
error=999;assert(!source.copyDepthTo(dest));assert(read_fbo==88&&scissor);error=GL_NO_ERROR;
assert(!dest.copyDepthTo(dest));dest.mResX=32;assert(!source.copyDepthTo(dest));dest.mResX=16;
source.mDepth=0;assert(!source.copyDepthTo(dest));source.mDepth=1;
LLRenderTarget::sBoundTarget=&source;assert(!source.copyDepthTo(dest));assert(copies==2);
LLRenderTarget::sBoundTarget=&dest;gGLManager.mGLVersion=4.6f;
assert(source.copyDepthTo(dest));dest.mUsage=LLTexUnit::TT_TEXTURE_ARRAY;
assert(source.copyDepthTo(dest));assert(image_copies==2&&copies==2&&read_fbo==88&&scissor);
error=999;assert(!source.copyDepthTo(dest));assert(image_copies==3);
error=GL_NO_ERROR;source.mUsage=LLTexUnit::TT_TEXTURE_ARRAY;assert(source.copyDepthTo(dest));assert(image_copies==4);
source.mDepthLayers=2;assert(source.copyDepthTo(dest));assert(image_copies==4&&copies==3);

}
'''
def main():
 source=PREFIX+function(ROOT/'indra/llrender/llrendertarget.cpp','bool LLRenderTarget::copyDepthTo(')+MAIN
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(source)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 print('PASS: production depth-copy guards, exact nearest blit, scissor/read-FBO restoration, GL-error fallback')
if __name__=='__main__':main()
