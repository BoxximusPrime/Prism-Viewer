"""Exercise production MCP CPU accumulation/serialization with a fake clock and GPU.

Requires g++ on PATH. Does not build, launch, or change the running viewer.
"""
from pathlib import Path
import subprocess
import tempfile

from test_camera_smoothing import ROOT, function


def main():
    source_path = "indra/newview/llviewerautomation.cpp"
    source = (ROOT / source_path).read_text()
    code = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <chrono>
#include <deque>
#include <map>
#include <set>
#include <limits>
#include <string>
#include <thread>
#include <vector>
#include "llviewerautomation.h"
#include "llprojectorshadowcache.h"
#include "llprojectorshadowdiagnostics.h"
using F64 = double; using F32 = float; using S32 = int; using U64 = uint64_t; using U32 = uint32_t;
template<class T> T llclamp(T x, T lo, T hi) { return std::clamp(x, lo, hi); }
struct LLUUID : std::string { using std::string::string; static const LLUUID null; std::string asString() const { return *this; } };
const LLUUID LLUUID::null;
template<class T> T llmin(T a, T b) { return std::min(a, b); }
using GLuint = unsigned; using GLuint64 = unsigned long long; using GLint = int;
struct LLSD {
    enum Kind { Undefined, Number, Integer, String, Array, Map, Boolean } kind = Undefined;
    bool defined = false;
    double number = 0;
    std::string text;
    std::map<std::string, LLSD> values;
    std::vector<LLSD> items;
    LLSD() = default;
    LLSD(double n):kind(Number),defined(true),number(n) {}
    LLSD(int n):LLSD(double(n)) { kind = Integer; }
    LLSD(bool n):LLSD(int(n)) { kind = Boolean; }
    LLSD(const std::string& s):kind(String),defined(true),text(s) {}
    LLSD(const char* s):LLSD(std::string(s)) {}
    LLSD& operator[](const std::string& key) { kind = Map; defined = true; return values[key]; }
    const LLSD& operator[](const std::string& key) const {
        static const LLSD missing;
        auto it = values.find(key); return it == values.end() ? missing : it->second;
    }
    static LLSD emptyMap() { LLSD v; v.defined = true; v.kind = Map; return v; }
    static LLSD emptyArray() { LLSD v = emptyMap(); v.kind = Array; return v; }
    void append(const LLSD& v) { kind = Array; defined = true; items.push_back(v); }
    LLSD& operator[](int i) { return items.at(i); }
    const LLSD& operator[](int i) const { return items.at(i); }
    bool has(const std::string& key) const { return values.count(key); }
    bool isArray() const { return kind == Array; }
    bool isMap() const { return kind == Map; }
    bool isInteger() const { return kind == Integer; }
    bool isReal() const { return kind == Number; }
    LLUUID asUUID() const { return LLUUID(text.c_str()); }
    std::string asString() const { return text; }
    double asReal() const { return number; }
    int asInteger() const { return int(number); }
    bool asBoolean() const { return number != 0; }
    size_t size() const { return items.size(); }
    bool isDefined() const { return defined; }
};
struct FakeObject { LLUUID id = "projector-id"; const LLUUID& getID() const { return id; } };
struct FakeLight { FakeObject object; bool isDead() const { return false; } FakeObject* getVObj() { return &object; } };
struct FakePointer { FakeLight* value = nullptr; FakeLight* get() const { return value; } bool notNull() const { return value; } FakeLight* operator->() const { return value; } };
struct {
    int side=2048; bool automatic=true;
    int getS32(const char* key) const {
        const std::string name=key;
        if(name=="RenderProjectorShadowResolution")return side;
        if(name=="RenderProjectorShadowMemoryMB")return 64;
        if(name=="RenderProjectorCacheMode")return 0;
        return 2;
    }
    bool getBOOL(const char* key) const { return std::string(key)=="RenderProjectorShadowAutoResolution" && automatic; }
} gSavedSettings;
unsigned gFrameCount = 10;
struct FakeTarget {
    unsigned depth = 0, width = 1024, height = 1024;
    unsigned getDepth() const { return depth; }
    unsigned getWidth() const { return width; }
    unsigned getHeight() const { return height; }
};
struct LLPipeline {
    int mProjectorBenefitMode = 0;
    static inline bool sReflectionRender = false, sRenderDeferred = true;
    static inline int RenderShadowDetail = 2;
    FakeTarget mSpotShadow[2], mSpotShadowArray;
    bool mProjectorShadowArray=false;
    std::string mProjectorStorageStatus="ready";
    struct Content { FakePointer owner; unsigned frame = 0, resourceGeneration = 0; };
    struct Slot {
        FakePointer owner, pendingOwner; float fade=1; Content content;
        LLProjectorShadowCache::Record cache;
        LLProjectorShadowDiagnostics::Record cacheDiagnostics;
        bool preparationReused=false, splitActive=false;
        U64 preparationHits=0, splitCopies=0;
        U32 stableBatches=0, dynamicBatches=0;
    };
    U64 mProjectorDepthPeakBytes=0;
    U64 getProjectorDepthBytes() const { return 12; }
    static constexpr unsigned PROJECTOR_SHADOW_RENDER_CAPACITY = 2;
    unsigned getProjectorShadowCapacity() const { return PROJECTOR_SHADOW_RENDER_CAPACITY; }
    std::vector<Slot> mProjectorSlots{2};
    FakeTarget* getSpotShadowTarget(unsigned i) { return mProjectorShadowArray ? &mSpotShadowArray : &mSpotShadow[i]; }
    unsigned mProjectorShadowResourceGeneration = 0;
    unsigned mLocalLightFrame = 10;
    unsigned mReceiverAdmissionFrame = 0, mReceiverAdmissionUnknown = 0, mReceiverAdmissionMisses = 0;
    unsigned mAlphaReceiverCount = 0, mGLTFReceiverCount = 0, mFogAdmissionCount = 0, mHardwareReceiverCount = 0;
    std::set<LLUUID> mReceiverAdmission;
    std::vector<FakePointer> mDeferredLightAdmission;
    bool sampleable = false;
    int getProjectorShadowIndex(FakePointer light) const { return canRenderProjectorShadows() && sampleable && light.value ? 0 : -1; }
    bool canRenderProjectorShadows() const { return sRenderDeferred && RenderShadowDetail > 1; }
    LLSD getProjectorShadowDiagnostics() const;
} gPipeline;
bool gCubeSnapshot = false, gDisconnected = false;
struct LLVector3 {
    float mV[3] = {};
    LLVector3() = default;
    explicit LLVector3(const LLSD& a) { for (int i=0; i<3; ++i) mV[i] = float(a[i].asReal()); }
    bool isFinite() const { return std::isfinite(mV[0]) && std::isfinite(mV[1]) && std::isfinite(mV[2]); }
    float lengthSquared() const { return mV[0]*mV[0]+mV[1]*mV[1]+mV[2]*mV[2]; }
    float normalize() { float n = std::sqrt(lengthSquared()); if (n > 0) for (auto& v : mV) v /= n; return n; }
    LLVector3 operator%(const LLVector3& b) const { LLVector3 r; for (int i=0; i<3; ++i) r.mV[i] = mV[(i+1)%3]*b.mV[(i+2)%3]-mV[(i+2)%3]*b.mV[(i+1)%3]; return r; }
};
struct LLVector3d {
    double mdV[3] = {};
    LLVector3d() = default;
    explicit LLVector3d(const LLSD& a) { for (int i=0; i<3; ++i) mdV[i] = a[i].asReal(); }
    explicit LLVector3d(const LLVector3& a) { for (int i=0; i<3; ++i) mdV[i] = a.mV[i]; }
    double lengthSquared() const { return mdV[0]*mdV[0]+mdV[1]*mdV[1]+mdV[2]*mdV[2]; }
    LLVector3d operator-(const LLVector3d& b) const { LLVector3d r; for (int i=0; i<3; ++i) r.mdV[i]=mdV[i]-b.mdV[i]; return r; }
    LLVector3d operator+(const LLVector3d& b) const { LLVector3d r; for (int i=0; i<3; ++i) r.mdV[i]=mdV[i]+b.mdV[i]; return r; }
    LLVector3d operator*(double b) const { LLVector3d r; for (int i=0; i<3; ++i) r.mdV[i]=mdV[i]*b; return r; }
};
constexpr double DEG_TO_RAD = 3.14159265358979323846 / 180., RAD_TO_DEG = 1. / DEG_TO_RAD;
struct FakeRegion { LLUUID id = "region"; LLUUID getRegionID() { return id; } };
struct FakeAgent {
    FakeRegion region; bool has_region = true;
    FakeRegion* getRegion() { return has_region ? &region : nullptr; }
    LLVector3d getPositionGlobal() { return LLVector3d(); }
} gAgent;
struct { bool playing = false, override_camera = false; bool isPlaying() { return playing; } bool getOverrideCamera() { return override_camera; } } gAgentPilot;
struct LLViewerJoystick { bool override_camera = false, needs_update = true; static LLViewerJoystick* getInstance() { static LLViewerJoystick v; return &v; } bool getOverrideCamera() { return override_camera; } bool getCameraNeedsUpdate() { return needs_update; } };
struct FakeAgentCamera {
    bool mCameraSmoothingStop = false, animating = true;
    void stopCameraAnimation() { animating = false; }
    void stopCameraSmoothing() { mCameraSmoothingStop = true; }
    void changeCameraToThirdPerson(bool) {}
    void setFocusOnAvatar(bool, bool) {}
    void setCameraPosAndFocusGlobal(const LLVector3d&, const LLVector3d&, const LLUUID&) {}
} gAgentCamera;
int apply_camera_calls = 0;
void LLViewerAutomation::applyCamera() { ++apply_camera_calls; }
namespace llsd {
    const auto& inMap(const LLSD& v) { return v.values; }
    const auto& inArray(const LLSD& v) { return v.items; }
}
bool llsd_equals(const LLSD&, const LLSD&) { return true; }
LLSD metadata() { return LLSD::emptyMap(); }
struct LLTimer {
    static inline double now = 0;
    static inline int reads = 0;
    static double getTotalSeconds() { ++reads; return now; }
};
double captureClock() { return LLTimer::getTotalSeconds(); }
enum { GL_TIMESTAMP, GL_QUERY_RESULT_AVAILABLE, GL_QUERY_RESULT };
using GLsizei = int;
bool gpu_ready = false;
GLuint ready_fence = 0, last_polled = 0;
int result_reads = 0;
std::vector<GLuint> timestamp_writes;
void glDeleteQueries(GLsizei, const GLuint*) {}
void glQueryCounter(GLuint id, int) { timestamp_writes.push_back(id); }
void glGetQueryObjectiv(GLuint id, int, GLint* ready) {
    last_polled = id; *ready = gpu_ready && (!ready_fence || id == ready_fence);
}
void glGetQueryObjectui64v(GLuint id, int, GLuint64* value) {
    ++result_reads; *value = id * 1000000;
}
'''
    code += source[source.index("bool camera_locked = false;"):source.index("LLSD original_settings")]
    code += function("indra/newview/pipeline.cpp", "LLSD LLPipeline::getProjectorShadowDiagnostics() const")
    code += source[source.index("struct Query {"):source.index("F64 captureClock()")]
    code += function(source_path, "F64 captureClock()").replace("captureClock", "realCaptureClock")
    code += function(source_path, "bool active()")
    for signature in (
        "LLSD vector3(", "LLSD vector3d(", "bool finiteVector(",
        "bool parseCameraPose(", "void setCameraPose(", "bool cameraReplayControllerReady()", "bool parseCameraSteps(",
        "LLSD cameraStepsMetadata(", "void restoreCameraReplay()", "void applyCameraStep()",
        "void releaseQueries()", "void failCapture(", "void collect()",
        "LLSD statistics(", "LLSD captureResult(", "LLSD captureSamples(",
        "bool LLViewerAutomation::wantsProjectorBenefit(",
        "bool LLViewerAutomation::beginProjectorBenefit(",
        "void LLViewerAutomation::recordProjectorBenefit(",
        "void LLViewerAutomation::recordProjectorFade(",
        "void LLViewerAutomation::recordShadowEvent(", "void LLViewerAutomation::recordProjectorCandidate(",
        "void LLViewerAutomation::beginCPUFrame()",
        "void LLViewerAutomation::endCPUFrame()",
        "LLViewerAutomation::CPUScope::CPUScope(",
        "LLViewerAutomation::CPUScope::~CPUScope()",
        "LLViewerAutomation::GPUScope::GPUScope(", "LLViewerAutomation::GPUScope::~GPUScope()",
        "void LLViewerAutomation::endMainView()", "void LLViewerAutomation::endFrame()",
    ):
        code += "\n" + function(source_path, signature) + "\n"
    code += r'''
void near(double a, double b) { assert(std::abs(a - b) < 1e-8); }
void work(const char* stage, double seconds) {
    LLViewerAutomation::CPUScope scope(stage);
    LLTimer::now += seconds;
}
void submit() {
    current_frame = Frame(); current_frame.queries.push_back({"frame", 1, 2});
    current_frame.interval = 20;
    recording_frame = true; main_view_ended = false; submission_start = LLTimer::now;
    current_frame.index = submitted_frames; current_frame.completion = 40 + submitted_frames;
    current_frame.elapsed = LLTimer::now * 1000.;
    LLViewerAutomation::recordShadowEvent("projector_rendered", 0);
    work("render.display", .004);
    LLViewerAutomation::endMainView();
}
LLSD pose(int frame, double x = 1.) {
    LLSD p; p["frame"] = frame;
    for (double v : {x, 2., 3.}) p["position_global"].append(v);
    for (double v : {2., 0., 0.}) p["forward"].append(v);
    for (double v : {0., 0., 3.}) p["up"].append(v);
    p["vertical_fov_degrees"] = 60.; p["region_id"] = "region"; return p;
}
void replayTests() {
    using namespace LLViewerAutomation;
    std::string error; CameraPose parsed;
    assert(parseCameraPose(pose(0), parsed, error));
    near(parsed.forward.mV[0], 1.); near(parsed.up.mV[2], 1.);
    setCameraPose(parsed); replay_original_pose = parsed;
    std::vector<CameraStep> steps; LLSD list; list.append(pose(0, 4.)); list.append(pose(9, 5.));
    assert(parseCameraSteps(list, 10, steps, error) && steps.size() == 2);
    auto canonical = cameraStepsMetadata(steps);
    near(canonical[0]["forward"][0].asReal(), 1.);
    auto reject = [&](const LLSD& bad) {
        assert(!parseCameraSteps(bad, 10, steps, error));
        assert(steps.size() == 2 && steps[0].pose.position.mdV[0] == 4.);
        near(camera_pose.position.mdV[0], 1.);
    };
    for (const char* field : {"forward", "up", "position_global"}) {
        auto bad = list; bad[1][field][0] = std::numeric_limits<double>::infinity(); reject(bad);
        bad = list; bad[1][field][0] = "1"; reject(bad);
    }
    for (int index : {-1, 0, 10}) { auto bad=list; bad[1]["frame"]=index; reject(bad); }
    auto bad=list; bad[1]["frame"]=1.5; reject(bad);
    bad=list; bad[1]["frame"]=true; reject(bad);
    bad=list; bad[1]["region_id"]="elsewhere"; reject(bad);
    bad=list; bad[1]["up"]=bad[1]["forward"]; reject(bad);
    bad=list; bad[1]["position_global"][0]=5000.; reject(bad);
    bad=list; bad[1]["vertical_fov_degrees"]="60"; reject(bad);
    for (double fov : {9., 121., std::numeric_limits<double>::quiet_NaN()}) {
        bad=list; bad[1]["vertical_fov_degrees"]=fov; reject(bad);
    }
    reject(LLSD::emptyArray()); reject(LLSD::emptyMap());
    bad=LLSD::emptyArray(); for(int i=0;i<65;++i) bad.append(pose(i)); reject(bad);
    camera_locked=false; reject(list); camera_locked=true;
    gAgentPilot.playing=true; gAgentPilot.override_camera=true; reject(list); gAgentPilot.playing=false;
    LLViewerJoystick::getInstance()->override_camera=true; reject(list); LLViewerJoystick::getInstance()->override_camera=false;
    LLViewerJoystick::getInstance()->needs_update=false; reject(list); LLViewerJoystick::getInstance()->needs_update=true;
    camera_steps=steps; next_camera_step=0; replay_restore_pending=true;
    submitted_frames=0; warmup_frames=1; capture_state="warming";
    beginCPUFrame(); assert(next_camera_step==0 && !recording_cpu);
    auto before_replay=apply_camera_calls;
    warmup_frames=0; beginCPUFrame(); assert(next_camera_step==1); near(camera_pose.position.mdV[0],4.);
    assert(apply_camera_calls==before_replay && !gAgentCamera.animating && gAgentCamera.mCameraSmoothingStop);
    beginCPUFrame(); assert(next_camera_step==1); // A skipped render cannot consume twice.
    submitted_frames=8; beginCPUFrame(); assert(next_camera_step==1);
    submitted_frames=9; beginCPUFrame(); assert(next_camera_step==2); near(camera_pose.position.mdV[0],5.);
    capture_state="draining"; beginCPUFrame(); assert(!recording_cpu && next_camera_step==2);
    releaseQueries(); near(camera_pose.position.mdV[0],1.);
    assert(camera_locked && replay_restoration.text=="restored_original_locked_pose");
    auto calls=apply_camera_calls; releaseQueries(); assert(apply_camera_calls==calls);
    for (int mode : {0,1,2}) {
        camera_steps=steps; replay_restore_pending=true; camera_locked=true;
        capture_state="capturing"; submitted_frames=0;
        if (mode==0) gDisconnected=true;
        if (mode==1) gAgent.has_region=false;
        if (mode==2) gAgent.region.id="other";
        beginCPUFrame(); assert(capture_state=="failed" && !camera_locked && !replay_restore_pending);
        assert(replay_restoration.text=="released_after_region_change_or_disconnect");
        gDisconnected=false; gAgent.has_region=true; gAgent.region.id="region";
    }
    capture_state="idle"; warmup_frames=0; submitted_frames=0;
}
int main() {
    using namespace LLViewerAutomation;
    auto last_tick=realCaptureClock(); assert(last_tick>=1.);
    for(int i=0;i<10000;++i) { auto tick=realCaptureClock(); assert(tick>=last_tick); last_tick=tick; }
    replayTests();
    recordShadowEvent("inactive"); recordProjectorCandidate(LLUUID("inactive"), 1.f, "ranked", false);
    assert(!current_frame.shadows.isDefined());
    FakeLight light; gPipeline.mProjectorSlots[0].owner.value = &light;
    gPipeline.mSpotShadow[0].depth = 1;
    auto slots = gPipeline.getProjectorShadowDiagnostics();
    assert(slots["resolution_policy"].asString()=="count_scaled" && slots["auto_resolution"].asBoolean());
    assert(slots["independent_resolution"].asInteger()==2048);
    assert(slots["effective_resolution"].asInteger()==1024);
    gSavedSettings.automatic=false;
    assert(gPipeline.getProjectorShadowDiagnostics()["resolution_policy"].asString()=="fixed");
    gSavedSettings.side=0;
    assert(gPipeline.getProjectorShadowDiagnostics()["resolution_policy"].asString()=="window_relative");
    gSavedSettings.side=2048;gSavedSettings.automatic=true;

    near(slots["occupied_slots"].asReal(), 1); near(slots["allocated_maps"].asReal(), 1);
    near(slots["depth_bytes_estimate"].asReal(), 1024.*1024.*4.);
    assert(slots["validity_tracking"].text == "current_frame_resource_and_exact_cache_dependencies");
    near(slots["sampleable_slots"].asReal(), 0);
    near(slots["local_light_frame"].asReal(), gFrameCount);
    assert(slots["opaque_admission_current"].asInteger());
    gPipeline.mDeferredLightAdmission.push_back({&light});
    slots = gPipeline.getProjectorShadowDiagnostics();
    assert(slots["opaque_admitted_lights"].size() == 1);
    assert(slots["opaque_admitted_lights"][0].asString() == "projector-id");
    ++gFrameCount;
    slots = gPipeline.getProjectorShadowDiagnostics();
    assert(!slots["opaque_admission_current"].asInteger());
    assert(slots["opaque_admitted_lights"].size() == 0);
    gPipeline.mLocalLightFrame = gFrameCount;
    gPipeline.mDeferredLightAdmission.resize(130, {&light});
    slots = gPipeline.getProjectorShadowDiagnostics();
    assert(slots["opaque_admitted_lights"].size() == 64);
    near(slots["opaque_admitted_count"].asReal(), 130);
    near(slots["opaque_admitted_omitted"].asReal(), 66);
    gPipeline.mDeferredLightAdmission.clear();
    gPipeline.mReceiverAdmissionFrame = gFrameCount;
    for (int i=0;i<130;++i) gPipeline.mReceiverAdmission.insert(LLUUID(std::to_string(i).c_str()));
    gPipeline.mReceiverAdmissionUnknown=2; gPipeline.mReceiverAdmissionMisses=3;
    slots=gPipeline.getProjectorShadowDiagnostics();
    assert(slots["receiver_admission_current"].asInteger());
    assert(slots["receiver_admitted_lights"].size()==64);
    near(slots["receiver_admitted_omitted"].asReal(),66);
    near(slots["receiver_admission_unknown"].asReal(),2);
    near(slots["receiver_admission_misses"].asReal(),3);
    ++gFrameCount;
    slots=gPipeline.getProjectorShadowDiagnostics();
    assert(!slots["receiver_admission_current"].asInteger());
    assert(slots["receiver_admitted_lights"].size()==0);
    near(slots["receiver_admission_misses"].asReal(),0);



    gPipeline.sampleable = true;
    gPipeline.mProjectorShadowResourceGeneration = 9;
    gPipeline.mProjectorSlots[0].content = {{&light}, 17, 9};
    slots = gPipeline.getProjectorShadowDiagnostics();
    near(slots["sampleable_slots"].asReal(), 1);
    near(slots["resource_generation"].asReal(), 9);
    near(slots["slots"][0]["rendered_frame"].asReal(), 17);
    near(slots["slots"][0]["rendered_resource_generation"].asReal(), 9);
    assert(slots["slots"][0]["content_owner"].asString() == "projector-id");
    const auto saved_slots = gPipeline.mProjectorSlots;
    for (unsigned count : {0U, 1U, 2U}) {
        gPipeline.mProjectorSlots.resize(count);
        near(gPipeline.getProjectorShadowDiagnostics()["policy_capacity"].asReal(), count);
    }
    gPipeline.mProjectorSlots = saved_slots;
    LLPipeline::RenderShadowDetail = 1;
    near(gPipeline.getProjectorShadowDiagnostics()["policy_capacity"].asReal(), 0);
    LLPipeline::RenderShadowDetail = 2;
    recording_frame = true; shadow_diagnostics = false;
    recordProjectorFade(.1f, .02f);
    assert(!current_frame.shadows.isDefined());
    recordShadowEvent("disabled"); recordProjectorCandidate(LLUUID("disabled"), 1.f, "ranked", false);
    recordProjectorBenefit(LLSD::emptyMap());
    assert(!current_frame.shadows.isDefined());
    shadow_diagnostics = true;
    for (int i = 0; i < 140; ++i) {
        LLSD evidence; evidence["id"] = std::to_string(i); evidence["valid"] = true;
        recordProjectorBenefit(evidence);
    }
    assert(current_frame.shadows["benefit_evidence"].size() == 128);
    assert(current_frame.shadows["dropped_benefit_evidence"].asInteger() == 12);
    assert(shadow_candidate_details == 0);
    main_view_ended = true; assert(!wantsProjectorBenefit()); main_view_ended = false;
    gCubeSnapshot = true; assert(!wantsProjectorBenefit()); gCubeSnapshot = false;
    shadow_benefit_details = MAX_SHADOW_DETAILS;
    current_frame.shadows = LLSD::emptyMap();
    assert(!beginProjectorBenefit());
    shadow_benefit_details = 0;
    current_frame.shadows = LLSD::emptyMap();
    for(int i=0;i<2048;++i) assert(beginProjectorBenefit());
    assert(!beginProjectorBenefit());
    current_frame.shadows = LLSD::emptyMap();
    LLSD low; low["id"]="same"; low["path"]="opaque"; low["valid"]=true; low["coverage"]=.2; low["attenuation"]=1.;
    recordProjectorBenefit(low); recordProjectorBenefit(low);
    LLSD high=low; high["coverage"]=.1; high["attenuation"]=3.; recordProjectorBenefit(high);
    assert(current_frame.shadows["benefit_evidence"].size()==1);
    near(current_frame.shadows["benefit_evidence"][0]["coverage"].asReal(),.1);
    assert(current_frame.shadows["benefit_evidence"][0]["receiver_count"].asInteger()==3);
    low["valid"]=false; recordProjectorBenefit(low);
    assert(!current_frame.shadows["benefit_evidence"][0]["valid"].asInteger());

    for (int i = 0; i < 70; ++i) recordShadowEvent("projector_rendered", 0);
    for (int i = 0; i < 300; ++i) recordProjectorCandidate(LLUUID("candidate"), 1.f, "ranked", true);
    assert(current_frame.shadows["events"].size() == 64);
    assert(current_frame.shadows["dropped_events"].asInteger() == 6);
    assert(current_frame.shadows["counts"]["main"]["projector_rendered"].asInteger() == 70);
    assert(current_frame.shadows["candidates"].size() == 256);
    assert(current_frame.shadows["dropped_candidates"].asInteger() == 44);
    assert(current_frame.shadows["candidate_counts"]["main"]["ranked"].asInteger() == 300);
    current_frame = Frame(); shadow_event_details = MAX_SHADOW_DETAILS; shadow_candidate_details = MAX_SHADOW_DETAILS;
    gCubeSnapshot = true;
    recordShadowEvent("projector_auxiliary_reuse"); recordProjectorCandidate(LLUUID("candidate"), 1.f, "auxiliary", false);
    assert(current_frame.shadows["events"].size() == 0 && current_frame.shadows["candidates"].size() == 0);
    assert(current_frame.shadows["counts"]["auxiliary"]["projector_auxiliary_reuse"].asInteger() == 1);
    assert(current_frame.shadows["dropped_events"].asInteger() == 1);
    gCubeSnapshot = false; current_frame = Frame(); shadow_event_details = shadow_candidate_details = 0;
    { GPUScope none(nullptr); } assert(!query_overflow);
    recording_frame = false;
    for (const char* state : {"idle", "cancelled", "failed", "complete", "draining", "warming"}) {
        capture_state = state; warmup_frames = state == std::string("warming") ? 1 : 0;
        int reads = LLTimer::reads;
        beginCPUFrame(); work("disabled", .001); endCPUFrame();
        assert(LLTimer::reads == reads && cpu_times.empty());
    }
    capture_state = "warming"; warmup_frames = 0; target_frames = 2;
    beginCPUFrame();
    { int reads = LLTimer::reads; CPUScope none(nullptr); assert(LLTimer::reads == reads); }
    {
        CPUScope parent("scene.idle");
        work("avatar.animation", .002);
        work("avatar.animation", .003);
        work("skinning.palette_build", .001);
    }
    int reads = LLTimer::reads;
    std::thread worker([] { LL_AUTOMATION_CPU_SCOPE("worker"); });
    worker.join();
    assert(LLTimer::reads == reads && cpu_times.count("worker") == 0);
    submit();
    assert(pending.empty() && recording_frame && main_view_ended);
    auto writes = timestamp_writes.size();
    endMainView(); // Duplicate swap/fallback closes must preserve the main metric.
    assert(timestamp_writes.size() == writes);
    work("render.present", .007);
    free_queries = {11, 10};
    {
        GPUScope probe("shadows.maps");
        gCubeSnapshot = true;
        recordShadowEvent("projector_auxiliary_reuse");
        recordProjectorCandidate(LLUUID("probe"), 3.f, "auxiliary", false);
        work("shadow.directional.auxiliary.submit", .002);
        gCubeSnapshot = false;
    }
    cpu_times["render.post_present"] = 2.;
    gPipeline.mProjectorSlots[0].fade = .25f;
    endFrame();
    assert(pending.size() == 1 && pending.back().cpu_times.empty());
    assert(timestamp_writes.back() == 40 && pending.back().queries.back().name == "post_main_view.shadows.maps");
    assert(pending.back().shadows["counts"]["auxiliary"]["projector_auxiliary_reuse"].asInteger() == 1);
    near(pending.back().shadows["end_of_render"]["slots"].items[0]["fade"].asReal(), 1.);
    near(pending.back().shadows["end_of_views"]["slots"].items[0]["fade"].asReal(), .25);
    assert(pending.back().shadows["events"].items[0]["phase"].text == "main_view");
    assert(pending.back().shadows["events"].items[1]["phase"].text == "post_main_view");
    assert(pending.back().shadows["candidates"].items[0]["phase"].text == "post_main_view");
    gpu_ready = true;
    last_polled = 0;
    collect(); // Even a completed GPU cannot publish a CPU-incomplete frame.
    assert(samples.empty() && last_polled == 0 && result_reads == 0);
    endCPUFrame();
    near(pending.back().cpu_times.at("avatar.animation"), 5);
    near(pending.back().cpu_times.at("scene.idle"), 6);
    near(pending.back().cpu_times.at("render.present"), 7);
    near(pending.back().cpu_times.at("frame"), 19);
    ready_fence = 2; // Main end is ready, but later probe timestamps are not.
    collect();
    assert(last_polled == 40 && result_reads == 0);
    assert(samples.empty() && pending.size() == 1);
    capture_state = "capturing";
    beginCPUFrame();
    work("scene.idle", .001);
    submit();
    assert(capture_state == "capturing" && recording_frame);
    work("render.present", .003);
    endFrame();
    assert(capture_state == "draining" && !recording_frame);
    writes = timestamp_writes.size();
    endFrame(); endMainView();
    assert(timestamp_writes.size() == writes && submitted_frames == 2);
    endCPUFrame();
    near(pending.back().cpu_times.at("frame"), 8);
    assert(pending.back().cpu_times.count("avatar.animation") == 0);
    near(pending.front().cpu_times.at("frame"), 19);
    gpu_ready = true; ready_fence = 0;
    collect();
    assert(samples.size() == 2 && capture_state == "complete" && !recording_cpu);
    LLSD result = captureResult(true);
    const auto& animation = result["cpu_ms"]["avatar.animation"];
    near(animation["mean"].asReal(), 2.5); // Absent frames count as zero.
    near(animation["median"].asReal(), 2.5);
    near(animation["p95"].asReal(), 5);
    near(animation["p99"].asReal(), 5);
    near(animation["min"].asReal(), 0);
    near(animation["max"].asReal(), 5);
    near(animation["active_frames"].asReal(), 1);
    near(result["cpu_ms"]["frame"]["active_frames"].asReal(), 2);
    near(result["gpu_ms"]["frame"]["median"].asReal(), 1);
    near(result["gpu_ms"]["post_main_view.shadows.maps"]["active_frames"].asReal(), 1);
    assert(!result["gpu_ms"]["shadows.maps"].isDefined());
    assert(result["samples"].items[0]["frame_index"].asInteger() == 0);
    assert(result["samples"].items[1]["frame_index"].asInteger() == 1);
    near(result["render_submit_ms"]["median"].asReal(), 4);
    near(result["frame_interval_ms"]["median"].asReal(), 20);
    near(result["samples"].items[0]["cpu_ms"]["render.post_present"].asReal(), 2);
    assert(!captureResult(false)["samples"].isDefined());
    assert(result["samples"].items[0]["shadows"]["counts"]["main"]["projector_rendered"].asInteger() == 1);
    assert(result["samples"].items[0]["shadows"]["events"].items[0]["owner"].text == "projector-id");
    assert(result["samples"].items[1]["shadows"]["end_of_render"]["occupied_slots"].asInteger() == 1);
    capture_id = "capture-one";
    assert(captureSamples(0, 64, "stale")["error"].isDefined());
    for (int offset : {-1, 3}) assert(captureSamples(offset, 64, capture_id)["error"].isDefined());
    for (int limit : {0, 65}) assert(captureSamples(0, limit, capture_id)["error"].isDefined());
    auto page = captureSamples(0, 1, capture_id);
    assert(page["samples"].size() == 1 && page["next_offset"].asInteger() == 1);
    page = captureSamples(1, 64, capture_id);
    assert(page["samples"].size() == 1 && page["next_offset"].asInteger() == 2);
    assert(captureSamples(2, 64, capture_id)["samples"].size() == 0);


    // No-swap display still closes the main view and fences the rendered frame.
    capture_state = "capturing"; target_frames = 10;
    current_frame = Frame(); current_frame.index = submitted_frames;
    current_frame.queries.push_back({"frame", 1, 2}); current_frame.completion = 60;
    recording_frame = true; main_view_ended = false; submission_start = LLTimer::now;
    beginCPUFrame(); work("no_swap", .003); endFrame(); endCPUFrame();
    assert(main_view_ended && pending.back().cpu_complete);
    near(pending.back().submit, 3.);
    assert(timestamp_writes.back() == 60);
    releaseQueries();

    // Exhaustion after main close must fail without exposing partial probe data.
    capture_state = "capturing"; beginCPUFrame(); submit(); free_queries.clear();
    { GPUScope exhausted("probe"); }
    assert(query_overflow);
    endFrame(); endCPUFrame();
    assert(capture_state == "failed" && pending.empty() && !recording_frame);
    query_overflow = false;

    // A loop without a render must not overwrite an older queued frame.
    pending.emplace_back(); pending.back().cpu_times["sentinel"] = 7;
    capture_state = "capturing";
    beginCPUFrame(); work("skipped_render", .003); endCPUFrame();
    assert(pending.back().cpu_times.size() == 1 && pending.back().cpu_times.at("sentinel") == 7);
    // Cancellation/failure can happen inside a scope; no dangling accumulator write.
    beginCPUFrame();
    { CPUScope scope("cancelled");
      current_frame = Frame(); recording_frame = true; free_queries = {81, 80};
      GPUScope gpu("cancelled"); releaseQueries();
      writes = timestamp_writes.size();
    }
    assert(timestamp_writes.size() == writes);
    endCPUFrame();
    assert(cpu_times.empty() && pending.empty());
    beginCPUFrame();
    { CPUScope scope("failed"); failCapture("test"); }
    endCPUFrame();
    assert(capture_state == "failed" && cpu_times.empty());
}
'''
    with tempfile.TemporaryDirectory() as folder:
        cpp = Path(folder) / "viewer_mcp_cpu.cpp"
        exe = Path(folder) / "viewer_mcp_cpu.exe"
        cpp.write_text(code)
        subprocess.run(["g++", "-std=c++17", "-pthread", "-I", str(ROOT / "indra/newview"), "-I", str(ROOT / "indra/llrender"),
                        str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    # Exercise the production duration arithmetic under optimization with the real clock.
    clock_code = r'''
#include <cassert>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include "llviewerautomation.h"
#include "llprojectorshadowcache.h"
#include "llprojectorshadowdiagnostics.h"
using F64 = double;
thread_local bool recording_cpu = true;
std::map<std::string, double> cpu_times;
'''
    for signature in ("F64 captureClock()", "LLViewerAutomation::CPUScope::CPUScope(", "LLViewerAutomation::CPUScope::~CPUScope()"):
        clock_code += function(source_path, signature) + "\n"
    clock_code += r'''
int main() {
    for (int i=0; i<100000; ++i) {
        cpu_times.clear();
        { LLViewerAutomation::CPUScope outer("outer");
          { LLViewerAutomation::CPUScope inner("inner"); }
        }
        assert(cpu_times.at("inner") >= 0. && cpu_times.at("outer") >= cpu_times.at("inner"));
    }
}
'''
    with tempfile.TemporaryDirectory() as folder:
        cpp = Path(folder) / "viewer_mcp_clock.cpp"
        exe = Path(folder) / "viewer_mcp_clock.exe"
        cpp.write_text(clock_code)
        subprocess.run(["g++", "-std=c++17", "-O2", "-ffast-math", "-I", str(ROOT / "indra/newview"), "-I", str(ROOT / "indra/llrender"),
                        str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: CPU scope accumulation, nesting, warmup, worker exclusion, frame pairing, "
          "final GPU fence, post-main scopes, cancellation/failure, bounded shadow diagnostics, slot snapshots, pagination, raw samples, percentiles, atomic replay validation/restoration and 100000 optimized real-clock nested scopes")


if __name__ == "__main__":
    main()
