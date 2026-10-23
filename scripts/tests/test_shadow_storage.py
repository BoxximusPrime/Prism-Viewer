"""Run production shadow allocation policy with deterministic allocation failures."""
from pathlib import Path
import subprocess, tempfile
from test_camera_smoothing import function

PREFIX = r"""
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>
template<class T> T llclamp(T x,T low,T high){return std::clamp(x,low,high);}
using U32=uint32_t;using U64=uint64_t;using S32=int;using F32=float;using F64=double;using GLint=int;
#define U32_MAX UINT32_MAX
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_DISPLAY
#define LL_WARNS(x) std::cerr
#define LL_ERRS(x) std::cerr
#define LL_ENDL std::endl
constexpr int GL_MAX_TEXTURE_SIZE=1,GL_TEXTURE_2D=2,GL_TEXTURE_COMPARE_MODE=3,GL_COMPARE_REF_TO_TEXTURE=4,GL_TEXTURE_COMPARE_FUNC=5,GL_LEQUAL=6,GL_MAX_ARRAY_TEXTURE_LAYERS=7;
int maxLayers=256;
void glGetIntegerv(int key,int* value){*value=key==GL_MAX_ARRAY_TEXTURE_LAYERS?maxLayers:4096;}
struct {int count=2,side=0,budget=64;int getS32(const char* key){return std::string(key)=="RenderProjectorShadowResolution"?side:std::string(key)=="RenderProjectorShadowMemoryMB"?budget:count;}bool requested=true,automatic=false;bool getBOOL(const char* key){return std::string(key)=="RenderProjectorShadowAutoResolution"?automatic:requested;}} gSavedSettings;
void glTexParameteri(int,int,int){}
bool gCubeSnapshot=false;
int allocations=0,failAt=0,nextDepth=1;
struct LLRenderTarget {
 static inline U32 sBytesAllocated=0;
 U32 width=0,height=0,layers=1,depth=0;bool bound=false;
 bool isBoundInStack()const{return bound;}
 ~LLRenderTarget(){release();}
 void release(){if(depth)sBytesAllocated-=width*height*layers*4;depth=width=height=0;}
 bool allocateDepthArray(U32 x,U32 y,U32 z){++allocations;if(allocations==failAt)return false;release();width=x;height=y;layers=z;depth=nextDepth++;sBytesAllocated+=x*y*z*4;return true;}
 bool swapResources(LLRenderTarget& o){std::swap(width,o.width);std::swap(height,o.height);std::swap(layers,o.layers);std::swap(depth,o.depth);return true;}
 U32 getWidth()const{return width;} U32 getHeight()const{return height;} U32 getDepthLayers()const{return layers;}
 U32 getDepth()const{return depth;}int getUsage()const{return layers>1?7:2;}
};
bool allocateShadowDepth2D(LLRenderTarget& t,U32 x,U32 y){return t.allocateDepthArray(x,y,1);}
struct LLTexUnit {enum{TFO_ANISOTROPIC,TAM_CLAMP};static int getInternalType(int x){return x;}
 void bind(LLRenderTarget*,bool){} void setTextureFilteringOption(int){}void setTextureAddressMode(int){} };
struct Render {LLTexUnit unit;LLTexUnit* getTexUnit(int){return &unit;}}gGL;
U32 BlurHappySize(U32 x,F32 scale){return U32(x*scale+16.f)&~0xF;}
struct LLPipeline {
 static constexpr U32 PROJECTOR_SHADOW_RENDER_CAPACITY=8;
 struct Slot {
  int owner=0;std::unique_ptr<LLRenderTarget> stableDepth;std::vector<int> opaqueObservations;
  struct {bool valid=false;}cache;
  Slot& operator=(int value){owner=value;return *this;}bool operator==(int value)const{return owner==value;}
 };
 std::vector<Slot> mProjectorSlots=std::vector<Slot>(2);
 struct Pack{LLRenderTarget shadow[4];} pack;Pack* mRT=&pack;
 LLRenderTarget mSpotShadow[2],mSpotShadowArray,mNeutralShadowDepth,mNeutralSpotShadowArray;
 U32 getProjectorShadowCapacity()const{return mProjectorShadowArray?PROJECTOR_SHADOW_RENDER_CAPACITY:2;}
 void configureProjectorShadowStorage();
 U64 mProjectorDepthPeakBytes=0;U64 getProjectorDepthBytes()const;
 U32 mProjectorShadowResourceGeneration=0;int invalidations=0;
 S32 RenderShadowDetail=2;F32 RenderShadowResolutionScale=1;
 bool mProjectorShadowArray=false;std::string mProjectorStorageStatus;
 void invalidateProjectorShadowContent(){++invalidations;}
 void releaseSunShadowTarget(U32 i){pack.shadow[i].release();}
 void releaseSpotShadowTargets(){mProjectorSlots.clear();for(auto& t:mSpotShadow)t.release();mSpotShadowArray.release();}
 LLRenderTarget* getSunShadowTarget(U32 i){return &pack.shadow[i];}
 LLRenderTarget* getSpotShadowTarget(U32 i){return mProjectorShadowArray?&mSpotShadowArray:&mSpotShadow[i];}
 bool allocateShadowBuffer(U32,U32);
};
"""
SUFFIX = r"""
int main(){
 LLPipeline p;
 maxLayers=1;p.configureProjectorShadowStorage();assert(!p.mProjectorShadowArray);
 maxLayers=256;failAt=allocations+2;p.configureProjectorShadowStorage();assert(!p.mProjectorShadowArray);
 failAt=0;p.configureProjectorShadowStorage();assert(p.mProjectorShadowArray&&p.mNeutralSpotShadowArray.layers==2);
 gSavedSettings.requested=false;p.configureProjectorShadowStorage();assert(!p.mProjectorShadowArray);
 assert(p.allocateShadowBuffer(128,64));
 const auto sun=p.pack.shadow[0].depth,spot=p.mSpotShadow[0].depth;
 auto count=allocations;
 p.mSpotShadow[1].bound=true;assert(!p.allocateShadowBuffer(256,128));p.mSpotShadow[1].bound=false;
 p.pack.shadow[3].bound=true;assert(!p.allocateShadowBuffer(256,128));p.pack.shadow[3].bound=false;
 assert(allocations==count&&p.mSpotShadow[0].depth==spot&&p.pack.shadow[0].depth==sun);
 for(float scale:{0.f,-1.f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}){
  p.RenderShadowResolutionScale=scale;assert(!p.allocateShadowBuffer(128,64));
 }
 p.RenderShadowResolutionScale=1;
 assert(!p.allocateShadowBuffer(0,64));assert(!p.allocateShadowBuffer(4096,64));assert(allocations==count);
 assert(p.pack.shadow[0].depth==sun&&p.mSpotShadow[0].depth==spot);
 auto bytes=LLRenderTarget::sBytesAllocated;LLRenderTarget::sBytesAllocated=UINT32_MAX-3;
 assert(!p.allocateShadowBuffer(128,64));LLRenderTarget::sBytesAllocated=bytes;
 assert(allocations==count);
 failAt=allocations+3;assert(!p.allocateShadowBuffer(256,128));
 assert(p.pack.shadow[0].depth==sun&&p.mSpotShadow[0].depth==spot&&LLRenderTarget::sBytesAllocated==bytes);
 failAt=allocations+6;assert(p.allocateShadowBuffer(256,128));
 assert(p.mSpotShadow[0].depth==spot&&p.mSpotShadow[1].width==128);
 assert(p.mProjectorStorageStatus=="legacy_allocation_failed_retained_previous");
 failAt=0;p.mProjectorShadowArray=true;assert(p.allocateShadowBuffer(128,64));
 auto array=p.mSpotShadowArray.depth;assert(p.mSpotShadowArray.layers==2);
 failAt=allocations+5;assert(p.allocateShadowBuffer(256,128));assert(p.mSpotShadowArray.depth==array);
 assert(p.mProjectorStorageStatus=="resize_failed_retained_previous");
 p.mSpotShadowArray.release();failAt=allocations+5;assert(p.allocateShadowBuffer(128,64));
 assert(p.mProjectorStorageStatus=="allocation_failed_projectors_disabled"&&p.mSpotShadowArray.depth==0);
 failAt=0;assert(p.allocateShadowBuffer(128,64));array=p.mSpotShadowArray.depth;
 auto generation=p.mProjectorShadowResourceGeneration;gCubeSnapshot=true;assert(p.allocateShadowBuffer(64,64));
 assert(p.mSpotShadowArray.depth==array&&p.mProjectorShadowResourceGeneration==generation);gCubeSnapshot=false;
 for(bool arrayMode:{true,false}){
  p.mProjectorShadowArray=arrayMode;
  for(int count:{2,1,0,3,4,5,8,99,-1,1,2}){
   gSavedSettings.count=count;assert(p.allocateShadowBuffer(128,64));
   const unsigned effective=std::clamp(count,0,arrayMode?8:2);assert(p.mProjectorSlots.size()==effective);
   if(arrayMode){assert(bool(p.mSpotShadowArray.depth)==bool(effective));if(effective)assert(p.mSpotShadowArray.layers==effective);}
   else{assert(bool(p.mSpotShadow[0].depth)==bool(effective));assert(bool(p.mSpotShadow[1].depth)==(effective==2));}
  }
  gSavedSettings.count=1;failAt=allocations+5;assert(p.allocateShadowBuffer(128,64));
  assert(p.mProjectorSlots.size()==2);failAt=0;
 }


 // Automatic bank sizing bounds texels without reallocating on occupancy/view changes.
 p.releaseSpotShadowTargets();p.mProjectorShadowArray=true;
 gSavedSettings.side=2048;gSavedSettings.budget=64;gSavedSettings.automatic=true;
 const unsigned expected[]={0,2048,2048,1664,1408,1280,1152,1088,1024};
 for(int count:{0,1,2,3,4,5,6,7,8,2,8,0}){
  gSavedSettings.count=count;assert(p.allocateShadowBuffer(128,64));
  assert(p.mProjectorSlots.size()==unsigned(count));
  assert(p.mSpotShadowArray.width==expected[count]);
  assert(p.getProjectorDepthBytes()<=64*1024*1024&&p.mProjectorDepthPeakBytes<=64*1024*1024);
  if(!count)continue;
  auto bank=p.mSpotShadowArray.depth;p.mProjectorSlots[0]=42;
  assert(p.allocateShadowBuffer(256,128));
  assert(p.mSpotShadowArray.depth==bank&&p.mProjectorSlots[0]==42);
  gCubeSnapshot=true;auto generation=p.mProjectorShadowResourceGeneration;
  assert(p.allocateShadowBuffer(64,64));
  assert(p.mSpotShadowArray.depth==bank&&p.mProjectorShadowResourceGeneration==generation);
  gCubeSnapshot=false;
 }
 // The legacy device ceiling scales for two supported maps, not eight requested maps.
 p.mProjectorShadowArray=false;gSavedSettings.count=8;
 assert(p.allocateShadowBuffer(128,64));assert(p.mProjectorSlots.size()==2&&p.mSpotShadow[0].width==2048);
 p.releaseSpotShadowTargets();p.mProjectorShadowArray=true;
 // A fixed ceiling opts out of count scaling; window matching opts out of both budgets.
 gSavedSettings.automatic=false;gSavedSettings.budget=512;
 assert(p.allocateShadowBuffer(128,64));assert(p.mSpotShadowArray.width==2048);
 gSavedSettings.automatic=true;assert(p.allocateShadowBuffer(128,64));assert(p.mSpotShadowArray.width==1024);
 gSavedSettings.side=0;gSavedSettings.budget=1;
 assert(p.allocateShadowBuffer(640,480));assert(p.mSpotShadowArray.width==640&&p.mProjectorSlots.size()==8);
 // Equal resolution must never increase as count rises, including tight memory ceilings.
 for(bool automatic:{false,true})for(unsigned budgetMB:{1u,16u,32u,64u,1024u})
 for(unsigned ceiling:{256u,512u,1024u,2048u,3440u,8192u}){
  unsigned previous=UINT32_MAX;
  for(unsigned n=1;n<=8;++n){
   auto plan=LLProjectorShadowBudget::plan(n,ceiling,4096,uint64_t(budgetMB)*1024*1024,12,automatic);
   assert(plan.side>=256&&plan.side<=std::min(ceiling,4096u)&&plan.side<=previous);
   assert(plan.bytes+12<=uint64_t(budgetMB)*1024*1024&&plan.count<=n);
   if(automatic&&plan.side>256)
    assert(uint64_t(plan.side)*plan.side*n<=uint64_t(std::min(ceiling,4096u))*std::min(ceiling,4096u)*2);
   previous=plan.side;
  }
 }
 for(unsigned count:{0u,1u,8u,UINT32_MAX})for(unsigned side:{0u,255u,8192u,UINT32_MAX}){
  auto plan=LLProjectorShadowBudget::plan(count,side,4096,1024*1024,12,true);
  assert(plan.bytes+12<=1024*1024&&plan.count<=count);
  assert(!plan.count||(plan.side>=256&&plan.side<=4096));
 }
 gSavedSettings.automatic=false;
 // Equal bank quality/count policy, neutral bytes and bounded replacement overlap.
 p.releaseSpotShadowTargets();p.mProjectorShadowArray=true;gSavedSettings.count=8;
 gSavedSettings.side=2048;gSavedSettings.budget=64;
 assert(p.allocateShadowBuffer(128,64));assert(p.mSpotShadowArray.width==1408&&p.mProjectorSlots.size()==8);
 assert(p.getProjectorDepthBytes()<=64*1024*1024&&p.mProjectorDepthPeakBytes<=64*1024*1024);
 auto fixedWidth=p.mSpotShadowArray.width;auto bank=p.mSpotShadowArray.depth;
 assert(p.allocateShadowBuffer(256,128));assert(p.mSpotShadowArray.width==fixedWidth&&p.mSpotShadowArray.depth==bank);
 // A matching bank needs no transition reserve and preserves owners during snapshots.
 gSavedSettings.side=3440;gSavedSettings.budget=512;assert(p.allocateShadowBuffer(128,64));
 bank=p.mSpotShadowArray.depth;p.mProjectorSlots[0]=42;
 assert(p.allocateShadowBuffer(128,64));assert(p.mSpotShadowArray.depth==bank&&p.mProjectorSlots[0]==42);
 assert(p.mProjectorDepthPeakBytes==p.getProjectorDepthBytes());
 gSavedSettings.budget=1;assert(p.allocateShadowBuffer(128,64));
 assert(p.mSpotShadowArray.width==256&&p.mProjectorSlots.size()==3&&p.getProjectorDepthBytes()<=1024*1024);
 assert(p.mProjectorDepthPeakBytes<=1024*1024);
 // Failure after a required release disables shadows rather than exceeding the allowance.
 gSavedSettings.budget=64;gSavedSettings.side=1024;assert(p.allocateShadowBuffer(128,64));
 gSavedSettings.budget=1;failAt=allocations+5;assert(p.allocateShadowBuffer(128,64));
 assert(!p.mSpotShadowArray.depth&&p.mProjectorSlots.empty());failAt=0;
 // Large and zero inputs are bounded without arithmetic overflow.
 for(unsigned count:{0u,1u,8u,UINT32_MAX})for(unsigned side:{0u,256u,8192u,UINT32_MAX}){
  auto plan=LLProjectorShadowBudget::plan(count,side,4096,1024*1024,12);
  assert(plan.bytes+12<=1024*1024&&plan.count<=count);
  assert(!plan.count||(plan.side>=256&&plan.side<=4096));
 }
 assert(!LLProjectorShadowBudget::plan(8,1024,128,1024*1024,12).count);
 assert(!LLProjectorShadowBudget::plan(8,1024,4096,12,12).count);
 p.releaseSpotShadowTargets();p.mProjectorShadowArray=false;gSavedSettings.side=2048;gSavedSettings.budget=16;gSavedSettings.count=8;
 assert(p.allocateShadowBuffer(128,64));assert(p.mProjectorSlots.size()==2&&p.mSpotShadow[0].width==1408);
 bank=p.mSpotShadow[0].depth;p.mProjectorSlots[0]=42;
 assert(p.allocateShadowBuffer(256,128));assert(p.mSpotShadow[0].depth==bank&&p.mProjectorSlots[0]==42);
 assert(p.getProjectorDepthBytes()<=16*1024*1024);
 p.RenderShadowDetail=0;assert(p.allocateShadowBuffer(128,64));assert(!p.mSpotShadowArray.depth&&!p.pack.shadow[0].depth);
}
"""
def main():
    camera=Path("indra/newview/llviewercamera.h").read_text()
    enum=camera[camera.index("    typedef enum"):camera.index("    static eCameraID")]
    camera_contract="struct Camera {"+enum+"};"+r"""
static_assert(Camera::CAMERA_SPOT_SHADOW_END-Camera::CAMERA_SPOT_SHADOW0 == 8);
static_assert(Camera::CAMERA_HAIR_SHADOW0 >= Camera::CAMERA_SPOT_SHADOW_END);
static_assert(Camera::CAMERA_SKIN_SHADOW0 > Camera::CAMERA_HAIR_SHADOW2);
static_assert(Camera::CAMERA_WATER0 > Camera::CAMERA_SKIN_SHADOW2);
static_assert(Camera::NUM_CAMERAS > Camera::CAMERA_WATER1);
"""
    code=PREFIX+Path("indra/newview/llprojectorshadowbudget.h").read_text()+camera_contract+function("indra/newview/pipeline.cpp","U64 LLPipeline::getProjectorDepthBytes(")+function("indra/newview/pipeline.cpp","bool LLPipeline::allocateShadowBuffer(")+function("indra/newview/pipeline.cpp","void LLPipeline::configureProjectorShadowStorage(")+SUFFIX
    with tempfile.TemporaryDirectory() as temp:
        p=Path(temp);(p/"test.cpp").write_text(code)
        subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
        subprocess.run([str(p/"test.exe")],check=True)
    print("PASS: production allocation policy: finite/bounded dimensions, peak budget, atomic sun/legacy sets, retained array/disabled fallback, probe isolation and mode zero")
if __name__=="__main__":main()
