"""Run production extra-pair scheduling with deterministic target failure and view isolation."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
PREFIX=r"""
#include <algorithm>
#include <cstdint>
#define U32_MAX UINT32_MAX
#include <cassert>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
using U64=uint64_t;using U32=unsigned;using S32=int;using F32=float;
namespace glm {
struct mat4 {float v=1;mat4()=default;template<class T> mat4(const T&):v(1){};};
struct dmat4 {dmat4()=default;template<class... T> dmat4(T...){};};
dmat4 operator*(dmat4,dmat4){return {};}
template<class T>T inverse(T a){return a;}
float* value_ptr(mat4& m){return &m.v;}
}
namespace LLProjectorResolve {
struct Rect {int left=0,bottom=0,right=0,top=0;void include(Rect){}bool full(U32,U32){return true;}};
Rect project(glm::dmat4,U32,U32){return {};}
}
struct ProjectorScissor{ProjectorScissor(const LLProjectorResolve::Rect*){}};
struct Settings{bool getBOOL(const char*){return true;}}gSavedSettings;
int RenderShadowDetail=2;struct {int mNumTextureImageUnits=32;}gGLManager;
template<class T>struct LLCachedControl{LLCachedControl(Settings&,const char*,bool){} operator bool(){return true;}};
bool sImpostorRender=false;
void glClearColor(int,int,int,int){}
using LLStaticHashedString=std::string;
#define LL_AUTOMATION_GPU_SCOPE(x)
#define LL_WARNS_ONCE(x) std::cerr
#define LL_ENDL std::endl
constexpr int GL_RGBA16F=1,GL_BLEND=2,GL_TRUE=1,GL_FALSE=0,GL_ALWAYS=3,GL_SCISSOR_TEST=4,GL_COLOR_BUFFER_BIT=8;
struct LLGLDisable{LLGLDisable(int){}};
struct LLGLDepthTest{LLGLDepthTest(int,int,int){}};
struct LLRender{enum {TRIANGLES};};
struct LLShaderMgr{enum {DEFERRED_SHADOW_MATRIX,DEFERRED_SCREEN_RES};};
bool gCubeSnapshot=false,fail=false;
struct LLRenderTarget {
 static inline U32 sBytesAllocated=0;
 U32 w=0,h=0;bool complete=false;
 static inline LLRenderTarget* bound=nullptr;
 bool allocate(U32 x,U32 y,int){if(fail)return false;w=x;h=y;complete=true;return true;}
 bool swapResources(LLRenderTarget& b){std::swap(w,b.w);std::swap(h,b.h);std::swap(complete,b.complete);return true;}
 bool isComplete(){return complete;} U32 getWidth(){return w;}U32 getHeight(){return h;}
 void clear(int){}
 void bindTarget(){assert(!bound);bound=this;}void flush(){assert(bound==this);bound=nullptr;}
};
struct LLGLSLShader {
 int base=0,mask=0,only=0;
 void uniform1i(std::string name,int n){if(name=="projector_shadow_layer_base")base=n;if(name=="projector_shadow_mask")mask=n;if(name=="projector_pair_only")only=n;}
 template<class T>void uniformMatrix4fv(T,int,bool,float*){}
 void uniform2f(int,float,float){}
}gDeferredSunProgram,gDeferredSunProbeProgram;
struct VB {int draws=0;void setBuffer(){};void drawArrays(int,int,int){assert(LLRenderTarget::bound);++draws;}};
struct LLPipeline {
 struct Slot{int owner;struct {glm::mat4 projection,view;}content;};
 struct RenderTargetPack {struct ProjectorVisibility{LLRenderTarget target;bool ready=false;};
 LLRenderTarget deferredLight;std::vector<std::unique_ptr<ProjectorVisibility>> projectorVisibility;};
 RenderTargetPack main,aux;RenderTargetPack* mRT=&main;
 bool mProjectorShadowArray=true;std::vector<Slot> mProjectorSlots;
 glm::mat4 mSunShadowMatrix[6],mPCSSInverseMatrix[6];
 VB vb;VB* mScreenTriangleVB=&vb;int filters=0;
 int getProjectorShadowIndex(int owner){return owner;}
 glm::mat4 get_current_modelview(){return {};}
 glm::mat4 get_current_projection(){return {};}
 void bindDeferredShader(LLGLSLShader&){}void unbindDeferredShader(LLGLSLShader&){}
 void filterShadowVisibility(LLRenderTarget& t,LLRenderTarget& scratch,bool,bool only,const LLProjectorResolve::Rect*){assert(&t!=&scratch&&only&&!LLRenderTarget::bound);++filters;}
 void renderOpaqueProjectorPairs(LLRenderTarget&,bool,bool);
};
"""
SUFFIX=r"""
int main(){
 LLPipeline p;LLRenderTarget scratch;
 p.main.deferredLight.allocate(64,32,1);p.aux.deferredLight.allocate(16,16,1);
 for(unsigned count=0;count<=8;++count){
  p.mProjectorSlots.resize(count);for(unsigned i=0;i<count;++i)p.mProjectorSlots[i].owner=i;
  p.vb.draws=p.filters=0;p.renderOpaqueProjectorPairs(scratch,true,false);
  const unsigned pairs=count>2?(count-1)/2:0;
  assert(p.main.projectorVisibility.size()==pairs&&p.vb.draws==int(pairs)&&p.filters==int(pairs));
  for(auto& pair:p.main.projectorVisibility)assert(pair->ready&&pair->target.w==64);
  if(pairs){assert(gDeferredSunProgram.base==int(pairs*2)&&gDeferredSunProgram.only==1);assert(gDeferredSunProgram.mask==(count%2?1:3));}
 }
 // Inactive pairs cannot expose an old image.
 for(auto& slot:p.mProjectorSlots)slot.owner=-1;
 p.vb.draws=0;p.renderOpaqueProjectorPairs(scratch,false,false);assert(p.vb.draws==0);
 for(auto& pair:p.main.projectorVisibility)assert(!pair->ready);
 for(unsigned i=0;i<8;++i)p.mProjectorSlots[i].owner=i;
 // Failed resize retains storage but never marks it ready; retry recovers.
 p.main.deferredLight.w=128;fail=true;p.renderOpaqueProjectorPairs(scratch,true,false);
 for(auto& pair:p.main.projectorVisibility)assert(!pair->ready&&pair->target.w==64);
 fail=false;LLRenderTarget::sBytesAllocated=U32_MAX-1;p.renderOpaqueProjectorPairs(scratch,true,false);
 for(auto& pair:p.main.projectorVisibility)assert(!pair->ready&&pair->target.w==64);
 LLRenderTarget::sBytesAllocated=0;p.renderOpaqueProjectorPairs(scratch,true,false);
 for(auto& pair:p.main.projectorVisibility)assert(pair->ready&&pair->target.w==128);
 const int filtered=p.filters;
 p.mRT=&p.aux;gCubeSnapshot=true;p.renderOpaqueProjectorPairs(scratch,true,true);
 assert(p.filters==filtered&&gDeferredSunProbeProgram.base==6);
 for(auto& pair:p.aux.projectorVisibility)assert(pair->ready&&pair->target.w==16);
 for(auto& pair:p.main.projectorVisibility)assert(pair->ready&&pair->target.w==128);
 gCubeSnapshot=false;p.mProjectorShadowArray=false;p.renderOpaqueProjectorPairs(scratch,true,true);
 assert(p.aux.projectorVisibility.empty());
}
"""
code=PREFIX+function("indra/newview/pipeline.cpp","void LLPipeline::renderOpaqueProjectorPairs(")+SUFFIX
with tempfile.TemporaryDirectory() as temp:
 p=Path(temp);(p/"test.cpp").write_text(code)
 subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
 subprocess.run([str(p/"test.exe")],check=True)
print("PASS: production extra-pair scheduling 0-8, odd masks, inactive invalidation, resize failure/retry, cleanup and auxiliary isolation")
