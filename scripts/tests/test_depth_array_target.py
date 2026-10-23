"""Exercise production atomic depth-array allocation and layer binding with injected GL failures."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function

PREFIX=r'''#include <cassert>
#include <cstdint>
#include <climits>
#include <vector>
using U32=uint32_t;using U64=uint64_t;using GLint=int;using GLuint=unsigned;using GLboolean=bool;using GLdouble=double;
#define U32_MAX UINT_MAX
enum {GL_MAX_TEXTURE_SIZE=1,GL_MAX_ARRAY_TEXTURE_LAYERS,GL_DRAW_FRAMEBUFFER_BINDING,GL_READ_FRAMEBUFFER_BINDING,GL_TEXTURE_BINDING_2D_ARRAY,GL_DEPTH_WRITEMASK,GL_DEPTH_CLEAR_VALUE,GL_TEXTURE_2D_ARRAY,GL_DEPTH_COMPONENT24,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,GL_TEXTURE_MIN_FILTER,GL_LINEAR,GL_TEXTURE_MAG_FILTER,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE,GL_TEXTURE_WRAP_T,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE,GL_TEXTURE_COMPARE_FUNC,GL_LEQUAL,GL_FRAMEBUFFER,GL_NONE,GL_SCISSOR_TEST,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_COMPLETE,GL_DEPTH_BUFFER_BIT,GL_DRAW_FRAMEBUFFER,GL_READ_FRAMEBUFFER,GL_DEPTH24_STENCIL8,GL_DEPTH_STENCIL,GL_UNSIGNED_INT_24_8,GL_DEPTH_STENCIL_ATTACHMENT};
constexpr int GL_NO_ERROR=0;constexpr bool GL_FALSE=false,GL_TRUE=true;
int draw=11,read=12,textureBinding=13,error=0,layer=-1,failLayer=-1,checks=0,clears=0,deletes=0;
bool depthMask=false,scissor=true,failImage=false;double clearDepth=.25;
unsigned nextName=100;int attachment=0,format=0;
void glGetIntegerv(int key,int* value){switch(key){case GL_MAX_TEXTURE_SIZE:*value=4096;break;case GL_MAX_ARRAY_TEXTURE_LAYERS:*value=256;break;case GL_DRAW_FRAMEBUFFER_BINDING:*value=draw;break;case GL_READ_FRAMEBUFFER_BINDING:*value=read;break;case GL_TEXTURE_BINDING_2D_ARRAY:*value=textureBinding;break;default:assert(false);}}
void glGetBooleanv(int,bool* value){*value=depthMask;}
void glGetDoublev(int,double* value){*value=clearDepth;}
void glGenFramebuffers(int,unsigned* name){*name=nextName++;}
void clear_glerror(){error=0;}
int glGetError(){int result=error;error=0;return result;}
void glBindTexture(int,unsigned name){textureBinding=name;}
void glTexImage3D(int,int,int fmt,unsigned,unsigned,unsigned,int,int,int,const void*){format=fmt;if(failImage)error=1;}
void glTexParameteri(int,int,int){}
void glBindFramebuffer(int target,unsigned name){if(target!=GL_READ_FRAMEBUFFER)draw=name;if(target!=GL_DRAW_FRAMEBUFFER)read=name;}
void glDrawBuffer(int){}void glReadBuffer(int){}
void glDepthMask(bool value){depthMask=value;}void glClearDepth(double value){clearDepth=value;}
void glFramebufferTextureLayer(int,int attach,unsigned,int,unsigned value){attachment=attach;layer=value;}
int glCheckFramebufferStatus(int){++checks;return layer==failLayer?0:GL_FRAMEBUFFER_COMPLETE;}
void glClear(int){assert(!scissor&&depthMask&&clearDepth==1.);++clears;}
void glDeleteFramebuffers(int,const unsigned*){++deletes;}
struct LLGLDisable{bool saved;LLGLDisable(int):saved(scissor){scissor=false;}~LLGLDisable(){scissor=saved;}};
struct LLImageGL{static void generateTextures(int,unsigned* name){*name=nextName++;}static void deleteTextures(int,const unsigned*){++deletes;}};
struct Render{void flush(){}}gGL;
struct LLTexUnit{enum{TT_TEXTURE=0,TT_TEXTURE_ARRAY=1,TMG_NONE=0};};
struct LLRenderTarget{
 static inline U32 sBytesAllocated=0;
 U32 mResX=0,mResY=0,mDepthLayers=1,mDepth=0,mFBO=0,mMipLevels=1;
 std::vector<U32> mTex,mInternalFormat;
 bool swapResources(LLRenderTarget&);
 bool mUseDepth=false,bound=false;int mUsage=0,mGenerateMipMaps=0;
 int savedDraw=0,savedRead=0;
 bool isBoundInStack()const{return bound;}
 void release(){if(mDepth)sBytesAllocated-=mResX*mResY*4*mDepthLayers;mDepth=mFBO=mResX=mResY=0;mDepthLayers=1;}
 void bindTarget(){assert(!bound);savedDraw=draw;savedRead=read;draw=read=mFBO;bound=true;}
 void flush(){assert(bound);draw=savedDraw;read=savedRead;bound=false;}
 bool allocateDepthArray(U32,U32,U32);bool bindDepthLayer(U32);
};
void restored(){assert(draw==11&&read==12&&textureBinding==13&&!depthMask&&scissor&&clearDepth==.25);}
'''
SUFFIX=r'''
int main(){
 LLRenderTarget target;
 assert(!target.allocateDepthArray(0,16,2));assert(!target.allocateDepthArray(16,16,0));
 assert(!target.allocateDepthArray(4097,16,2));assert(!target.allocateDepthArray(16,16,257));
 assert(!target.allocateDepthArray(4096,4096,256));assert(checks==0);restored();
 assert(target.allocateDepthArray(16,32,2));assert(checks==2&&clears==2);
 assert(target.mDepthLayers==2&&target.sBytesAllocated==16*32*2*4);restored();
 const auto old=target.mDepth;
 failImage=true;assert(!target.allocateDepthArray(32,32,2));failImage=false;
 assert(target.mDepth==old&&target.mResX==16&&target.sBytesAllocated==4096);restored();
 failLayer=1;assert(!target.allocateDepthArray(32,32,2));failLayer=-1;
 assert(target.mDepth==old&&target.sBytesAllocated==4096);restored();
 auto before=target.sBytesAllocated;target.sBytesAllocated=UINT_MAX-3;
 assert(!target.allocateDepthArray(1,1,1));target.sBytesAllocated=before;
 assert(!target.bindDepthLayer(2));restored();
 assert(target.bindDepthLayer(1));assert(layer==1&&target.bound);
 assert(!target.bindDepthLayer(0)&&!target.allocateDepthArray(4,4,2));target.flush();restored();
 failLayer=0;assert(!target.bindDepthLayer(0));assert(!target.bound);failLayer=-1;restored();
 assert(target.allocateDepthArray(8,8,2));assert(target.mDepth!=old&&target.sBytesAllocated==512);restored();
 LLRenderTarget other;
 assert(other.allocateDepthArray(4,4,2));assert(format==GL_DEPTH_COMPONENT24&&attachment==GL_DEPTH_ATTACHMENT);
 assert(other.bindDepthLayer(1));assert(attachment==GL_DEPTH_ATTACHMENT);other.flush();
 const auto name=target.mDepth, otherName=other.mDepth, total=target.sBytesAllocated;
 assert(target.swapResources(other));
 assert(target.mDepth==otherName&&other.mDepth==name&&target.mResX==4&&other.mResX==8);
 assert(target.sBytesAllocated==total);
 target.bound=true;assert(!target.swapResources(other));target.bound=false;
 target.release();other.release();assert(target.sBytesAllocated==0);
}
'''
def main():
 code=PREFIX+function("indra/llrender/llrendertarget.cpp","bool LLRenderTarget::allocateDepthArray(")+function("indra/llrender/llrendertarget.cpp","bool LLRenderTarget::bindDepthLayer(")+function("indra/llrender/llrendertarget.cpp","bool LLRenderTarget::swapResources(")+SUFFIX
 with tempfile.TemporaryDirectory() as temp:
  p=Path(temp);(p/"test.cpp").write_text(code)
  subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
  subprocess.run([str(p/"test.exe")],check=True)
 print("PASS: atomic array allocation, dimensions/layers/overflow/peak budget, OOM/FBO failure, layer initialization/isolation, state restoration and bound-target protection")
if __name__=="__main__":main()
