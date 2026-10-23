"""Compile production fallback, fade and fog-publication queries with scene doubles."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from test_local_light_admission import ROOT,function

def main():
 source=(ROOT/'indra/newview/pipeline.cpp').read_text(encoding='utf-8')
 setup=function(source,'void LLPipeline::setupHWLights(')
 assert 'collectHardwareLights(light_scale)' in setup and 'gFrameIntervalSeconds' not in setup
 prepare=function(source,'void LLPipeline::prepareLocalLights(')
 assert prepare.index('mLocalLightFrame == gFrameCount') < prepare.index('advanceNearbyLightFades()') < prepare.index('calcNearbyLights(camera)')
 assert 'prepareVolumeFogForView()' in function(source,'void LLPipeline::prepareReceiverLightAdmission(')
 assert 'prepareVolumeFogForView()' in function(source,'void LLPipeline::renderVolumeFog(')
 code=r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <vector>
using F32=float;using S32=int;using U32=unsigned;
constexpr float LIGHT_FADE_TIME=1;
bool llfinite(float x){return std::isfinite(x);}
template<class T>T llclamp(T x,T a,T b){return std::clamp(x,a,b);}
template<class T>T llmin(T a,T b){return std::min(a,b);}
template<class T>T llmax(T a,T b){return std::max(a,b);}
struct Interval{float seconds=.1f;float value(){return seconds;}}gFrameIntervalSeconds;
struct Settings{std::map<std::string,float>v;bool getBOOL(const char*k){return v[k]!=0;}float getF32(const char*k){return v[k];}}gSavedSettings;
template<class T>struct LLCachedControl{Settings&s;const char*k;LLCachedControl(Settings&s,const char*k,T):s(s),k(k){}operator T()const{return T(s.v[k]);}};
struct LLVector3{float mV[3]{};bool isFinite()const{return llfinite(mV[0])&&llfinite(mV[1])&&llfinite(mV[2]);}};
struct LLVector4a{float mV[4]{};const float*getF32ptr()const{return mV;}};
struct LLColor4{float mV[4]{1,1,1,1};LLColor4 operator*(float scale)const{LLColor4 c;for(int i=0;i<4;++i)c.mV[i]=mV[i]*scale;return c;}float magVecSquared()const{float x=0;for(float v:mV)x+=v*v;return x;}};
struct Avatar{bool excluded=false;bool isTooComplex(){return excluded;}bool isInMuteList(){return false;}bool isTooSlow(){return false;}};
struct Volume{bool light=true,hud=false,attached=false;float radius=2;LLColor4 color;LLVector3 position;Avatar*avatar=nullptr;
 bool getIsLight(){return light;}bool isHUDAttachment(){return hud;}bool isAttachment(){return attached;}Avatar*getAvatar(){return avatar;}
 LLColor4 getLightLinearColor(){return color;}LLVector3 getRenderPosition(){return position;}float getLightRadius(){return radius;}};
struct LLDrawable{Volume*volume;bool dead=false,enabled=true;enum{LIGHT};bool isDead(){return dead;}bool isState(int){return enabled;}Volume*getVOVolume(){return volume;}};
template<class T>struct LLPointer{T*p;LLPointer(T*p):p(p){}operator T*()const{return p;}};
namespace LLVolumeFog{struct Volume{};std::vector<Volume>scene;std::vector<Volume>collect(){return scene;}}
U32 gFrameCount=1;bool gSnapshot=false;
struct Target{int releases=0;void release(){++releases;}};
namespace FSExactOIT{bool preview=false;bool previewActive(){return preview;}}
struct LLDrawPool{enum{POOL_ALPHA_PRE_WATER,POOL_ALPHA_POST_WATER};};
struct LLEnvironment{static LLEnvironment&instance(){static LLEnvironment e;return e;}float getWaterHeight(){return 10;}};
struct LLPipeline{
 struct HardwareLight{LLPointer<LLDrawable>drawable;LLColor4 color;LLVector3 position;float radius;};
 struct Nearby{LLDrawable*drawable;mutable float fade=1;};std::vector<Nearby>mNearbyLights;
 static inline bool sRenderAttachedLights=true,sRenderDeferred=true,sUnderWaterRender=false,sRenderingHUDs=false,waterClip=false;
 bool main=true,allocation=true,lastGroundOnly=false;int allocations=0;
 U32 mVolumeFogPreparedFrame=~0U;bool mVolumeFogPrepared=false,mVolumeFogAlphaReady=true;
 Target mVolumeFog,mVolumeFogResolved,mVolumeFogComposite;std::vector<LLVolumeFog::Volume>mVolumeFogVolumes;
 bool isMainShadowView(){return main;}bool prepareVolumeFog(bool ground){++allocations;lastGroundOnly=ground;return allocation;}
 bool prepareVolumeFogForView();void advanceNearbyLightFades();std::vector<HardwareLight>collectHardwareLights(F32)const;
 static bool isWaterClip(){return waterClip;}static bool alphaGroupInWaterPass(const LLVector4a*,U32);
};
'''
 for signature in ['void LLPipeline::advanceNearbyLightFades(', 'std::vector<LLPipeline::HardwareLight> LLPipeline::collectHardwareLights(', 'bool LLPipeline::prepareVolumeFogForView(', 'bool LLPipeline::alphaGroupInWaterPass(']:code+=function(source,signature)+'\n'
 code+=r'''
int main(){
 LLPipeline p;Volume volumes[8];LLDrawable lights[8]={{&volumes[0]},{&volumes[1]},{&volumes[2]},{&volumes[3]},{&volumes[4]},{&volumes[5]},{&volumes[6]},{&volumes[7]}};
 for(auto&d:lights)p.mNearbyLights.push_back({&d,1});
 for(int cap:{-1,0,1,2,6,4096}){gSavedSettings.v["RenderLocalLightCount"]=float(cap);assert(p.collectHardwareLights(1).size()==size_t(std::clamp(cap,0,6)));}
 gSavedSettings.v["RenderLocalLightCount"]=1;lights[0].dead=true;auto a=p.collectHardwareLights(1);assert(a.size()==1&&a[0].drawable.p==&lights[1]);lights[0].dead=false;
 for(int bad=0;bad<8;++bad){Volume clean=volumes[0];Avatar avatar;bool oldEnabled=lights[0].enabled;
  switch(bad){case 0:volumes[0].light=false;break;case 1:volumes[0].hud=true;break;case 2:volumes[0].radius=0;break;case 3:volumes[0].position.mV[0]=std::numeric_limits<float>::infinity();break;case 4:volumes[0].color.mV[0]=std::numeric_limits<float>::quiet_NaN();break;case 5:avatar.excluded=true;volumes[0].avatar=&avatar;break;case 6:lights[0].enabled=false;break;case 7:volumes[0].attached=true;p.sRenderAttachedLights=false;break;}
  assert(p.collectHardwareLights(1)[0].drawable.p==&lights[1]);volumes[0]=clean;lights[0].enabled=oldEnabled;p.sRenderAttachedLights=true;
 }
 assert(p.collectHardwareLights(0).empty());p.mNearbyLights[0].fade=0;assert(p.collectHardwareLights(1)[0].drawable.p==&lights[1]);
 p.mNearbyLights[0].fade=.5f;a=p.collectHardwareLights(1);assert(a[0].color.mV[0]==.5f&&a[0].color.mV[3]==0);
 for(int i=0;i<10;++i)p.collectHardwareLights(.2f);assert(p.mNearbyLights[0].fade==.5f);
 p.mNearbyLights[0].fade=-.5f;assert(p.collectHardwareLights(1)[0].color.mV[0]==.5f);
 p.sRenderDeferred=false;assert(p.collectHardwareLights(1)[0].radius==2);p.sRenderDeferred=true;
 for(int hz:{30,60,144}){p.mNearbyLights[0].fade=0;gFrameIntervalSeconds.seconds=1.f/hz;for(int i=0;i<hz/2;++i)p.advanceNearbyLightFades();assert(std::abs(p.mNearbyLights[0].fade-.5f)<1e-5f);}
 p.mNearbyLights[0].fade=-.5f;gFrameIntervalSeconds.seconds=99;p.advanceNearbyLightFades();assert(p.mNearbyLights[0].fade==-.75f);p.advanceNearbyLightFades();assert(p.mNearbyLights[0].fade==-1);
 gFrameIntervalSeconds.seconds=std::numeric_limits<float>::quiet_NaN();p.advanceNearbyLightFades();assert(p.mNearbyLights[0].fade==-1);
 gSavedSettings.v["RenderGroundFog"]=1;assert(p.prepareVolumeFogForView()&&p.allocations==1&&p.lastGroundOnly);assert(!p.mVolumeFogAlphaReady);p.prepareVolumeFogForView();assert(p.allocations==1);
 ++gFrameCount;p.allocation=false;assert(!p.prepareVolumeFogForView());p.allocation=true;assert(!p.prepareVolumeFogForView()&&p.allocations==2); // failure stays unpublished this frame
 ++gFrameCount;assert(p.prepareVolumeFogForView());p.main=false;++gFrameCount;assert(!p.prepareVolumeFogForView()&&p.allocations==3);p.main=true;
 gSavedSettings.v["RenderGroundFog"]=0;assert(!p.prepareVolumeFogForView()&&p.mVolumeFog.releases==1);
 ++gFrameCount;gSavedSettings.v["RenderVolumeFog"]=1;gSavedSettings.v["RenderVolumeFogIntensity"]=1;LLVolumeFog::scene.resize(1);assert(p.prepareVolumeFogForView()&&!p.lastGroundOnly&&p.mVolumeFogVolumes.size()==1);
 gSnapshot=true;p.prepareVolumeFogForView();p.prepareVolumeFogForView();assert(p.allocations==6);gSnapshot=false;assert(p.prepareVolumeFogForView()&&p.allocations==7);
 LLVector4a ext[2]={{{0,0,5,0}},{{0,0,9,0}}};assert(p.alphaGroupInWaterPass(ext,LLDrawPool::POOL_ALPHA_PRE_WATER));assert(!p.alphaGroupInWaterPass(ext,LLDrawPool::POOL_ALPHA_POST_WATER));
 p.waterClip=true;assert(!p.alphaGroupInWaterPass(ext,LLDrawPool::POOL_ALPHA_PRE_WATER));p.sUnderWaterRender=true;assert(p.alphaGroupInWaterPass(ext,LLDrawPool::POOL_ALPHA_POST_WATER));
 p.waterClip=false;p.sRenderingHUDs=true;assert(p.alphaGroupInWaterPass(ext,LLDrawPool::POOL_ALPHA_PRE_WATER));
}
'''
 compiler=os.environ.get('CXX')or shutil.which('g++')or shutil.which('clang++')
 if not compiler:raise RuntimeError('C++17 compiler required')
 with tempfile.TemporaryDirectory(prefix='hardware-admission-')as tmp:
  src=Path(tmp)/'test.cpp';exe=Path(tmp)/('test.exe'if os.name=='nt'else'test');src.write_text(code,encoding='utf-8');subprocess.run([compiler,'-std=c++17',str(src),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
 print('PASS: hardware caps/backfill/source exclusions/finite inputs/fade/color/aux purity; 30/60/144 Hz fade advancement; fog success/failure/once-per-frame/snapshot isolation; water-pass gates')
if __name__=='__main__':main()
