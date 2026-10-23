"""Compile production local-light preparation/admission methods with scene doubles."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

def function(source, signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

def main():
    source = (ROOT / 'indra/newview/pipeline.cpp').read_text(encoding='utf-8')
    display = (ROOT / 'indra/newview/llviewerdisplay.cpp').read_text(encoding='utf-8')
    assert display.index('gPipeline.updateCull(') < display.index('gPipeline.prepareLocalLights(') < display.index('gPipeline.generateMainShadowMaps(')
    deferred = function(source, 'void LLPipeline::renderDeferredLighting()')
    assert 'const auto& admitted = main_admission ? mDeferredLightAdmission : auxiliary_lights;' in deferred
    assert 'for (light_set_t::iterator iter = mNearbyLights' not in deferred
    post = function(source, 'void LLPipeline::renderGeomPostDeferred(')
    assert 'prepareLocalLights(camera);' in post and 'calcNearbyLights(camera);' not in post
    unlink = function(source, 'void LLPipeline::unlinkDrawable(')
    assert 'mDeferredLightAdmission.erase(' in unlink
    harness = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <vector>
using U32 = unsigned; using S32 = int; using F32 = float;
U32 gFrameCount = 1;
bool gSnapshot = false;
#define LL_AUTOMATION_CPU_SCOPE(x)
bool llfinite(float x) { return std::isfinite(x); }
namespace LLApp { bool exiting = false; bool isExiting() { return exiting; } }
struct Settings { int count = 256; } gSavedSettings;
template<class T> struct LLCachedControl {
    Settings& s; LLCachedControl(Settings& s, const char*, T):s(s) {}
    operator T() const { return T(s.count); }
};
struct LLVector3 {
    float mV[3] = {};
    bool isFinite() const { return std::isfinite(mV[0]) && std::isfinite(mV[1]) && std::isfinite(mV[2]); }
};
struct LLVector4a { float v[3]; void load3(const float* p) { std::copy_n(p,3,v); } void splat(float x) { std::fill_n(v,3,x); } };
struct LLColor3 {
    float value = 1;
    LLColor3 operator*(float f) const { return {value*f}; }
    float magVecSquared() const { return value*value; }
};
struct Volume {
    bool light = true, hud = false, attached = false;
    float radius = 1; LLColor3 color;
    bool getIsLight() const { return light; } bool isHUDAttachment() const { return hud; }
    bool isAttachment() const { return attached; } float getLightRadius() const { return radius; }
    LLColor3 getLightLinearColor() const { return color; }
};
struct LLDrawable {
    Volume* volume; LLVector3 position;
    bool dead = false, light = true; enum { LIGHT = 1 };
    bool isDead() const { return dead; } bool isState(int) const { return light; }
    Volume* getVOVolume() const { return volume; } LLVector3 getPositionAgent() const { return position; }
};
template<class T> struct LLPointer {
    T* value; LLPointer(T* v):value(v) {} operator T*() const { return value; }
};
struct LLCamera {
    float center = 0, extent = 10;
    int AABBInFrustumNoFarClip(const LLVector4a& c,const LLVector4a& s) const {
        return std::abs(c.v[0]-center) <= extent+s.v[0];
    }
};
struct LLPipeline {
    bool main = true; static inline bool sRenderAttachedLights = true;
    U32 mLocalLightFrame = ~0U;
    struct Nearby { LLDrawable* drawable; };
    std::vector<Nearby> mNearbyLights, scene;
    std::vector<LLPointer<LLDrawable>> mDeferredLightAdmission;
    int refreshes = 0, advances = 0;
    void advanceNearbyLightFades() { ++advances; }
    bool isMainShadowView() const { return main; }
    void calcNearbyLights(LLCamera&) { ++refreshes; mNearbyLights = scene; }
    void prepareLocalLights(LLCamera&);
    std::vector<LLPointer<LLDrawable>> collectDeferredLights(LLCamera&,F32) const;
};
'''
    harness += function(source, 'void LLPipeline::prepareLocalLights(')
    harness += function(source, 'std::vector<LLPointer<LLDrawable>> LLPipeline::collectDeferredLights(')
    harness += r'''
int main() {
    Volume a,b,c; LLDrawable first{&a},second{&b},third{&c}; LLCamera camera; LLPipeline p;
    p.scene = {{&first},{&second},{&third}};
    p.prepareLocalLights(camera); assert(p.refreshes==1 && p.mDeferredLightAdmission.size()==3);
    p.scene = {{&third}}; p.prepareLocalLights(camera); assert(p.refreshes==1 && p.mDeferredLightAdmission.size()==3);
    ++gFrameCount; p.prepareLocalLights(camera); assert(p.refreshes==2 && p.mDeferredLightAdmission[0].value==&third);
    p.main=false; ++gFrameCount; p.prepareLocalLights(camera); assert(p.refreshes==2 && p.mLocalLightFrame!=gFrameCount);
    p.main=true; gSnapshot=true; p.prepareLocalLights(camera); assert(p.refreshes==2 && p.mLocalLightFrame!=gFrameCount);
    gSnapshot=false; LLApp::exiting=true; p.prepareLocalLights(camera); assert(p.refreshes==2);
    LLApp::exiting=false; p.prepareLocalLights(camera); assert(p.refreshes==3 && p.advances==3);
    p.mNearbyLights={{&first},{&second},{&third}};
    for (int cap : {-1,0,1,2,3,4096}) {
        gSavedSettings.count=cap;
        assert(p.collectDeferredLights(camera,1).size()==size_t(std::clamp(cap,0,3)));
    }
    // Cap is over source visits, not successful admissions: do not backfill a filtered slot.
    gSavedSettings.count=1; first.dead=true; assert(p.collectDeferredLights(camera,1).empty());
    gSavedSettings.count=2; assert(p.collectDeferredLights(camera,1)[0].value==&second); first.dead=false;
    gSavedSettings.count=4096; p.mNearbyLights={{&first}};
    for (int exclusion=0;exclusion<10;++exclusion) {
        a={}; first={&a}; p.sRenderAttachedLights=true;
        if(exclusion==0) first.dead=true;
        if(exclusion==1) first.light=false;
        if(exclusion==2) first.volume=nullptr;
        if(exclusion==3) a.light=false;
        if(exclusion==4) a.hud=true;
        if(exclusion==5) {a.attached=true;p.sRenderAttachedLights=false;}
        if(exclusion==6) a.radius=0;
        if(exclusion==7) a.color.value=0;
        if(exclusion==8) first.position.mV[0]=100;
        if(exclusion==9) first.position.mV[0]=std::numeric_limits<float>::quiet_NaN();
        assert(p.collectDeferredLights(camera,1).empty());
    }
    a={}; first={&a}; p.sRenderAttachedLights=true;
    assert(p.collectDeferredLights(camera,1).size()==1); // camera inside light
    first.position.mV[0]=11; assert(p.collectDeferredLights(camera,1).size()==1); // emitter outside, bounds intersect
    first.position.mV[0]=12; assert(p.collectDeferredLights(camera,1).empty());
    camera.center=12; assert(p.collectDeferredLights(camera,1).size()==1); // independent probe frustum
    assert(p.collectDeferredLights(camera,0).empty()); // probe light scale
    a.radius=std::numeric_limits<float>::infinity(); assert(p.collectDeferredLights(camera,1).empty());
    a.radius=1; a.color.value=std::numeric_limits<float>::quiet_NaN(); assert(p.collectDeferredLights(camera,1).empty());
    p.scene={{&second}}; ++gFrameCount; gSavedSettings.count=0; p.prepareLocalLights(camera);
    assert(p.mDeferredLightAdmission.empty() && p.mLocalLightFrame==gFrameCount);
    ++gFrameCount;gSavedSettings.count=1;camera.center=0;p.prepareLocalLights(camera);
    assert(p.mDeferredLightAdmission.size()==1 && p.mDeferredLightAdmission[0].value==&second);
}
'''
    compiler=os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not compiler: raise RuntimeError('C++17 compiler required')
    with tempfile.TemporaryDirectory(prefix='local-admission-') as tmp:
        src=Path(tmp)/'test.cpp'; exe=Path(tmp)/('test.exe' if os.name=='nt' else 'test')
        src.write_text(harness,encoding='utf-8')
        subprocess.run([compiler,'-std=c++17',str(src),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
    print('PASS: production current-frame preparation, once-per-frame reuse, auxiliary isolation, cap-before-filter semantics, zero/re-enable, lifetime/type/attachment exclusions, finite inputs and independent receiver frusta')

if __name__ == '__main__': main()
