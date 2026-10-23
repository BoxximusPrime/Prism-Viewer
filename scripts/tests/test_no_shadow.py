"""Compile production projector eligibility, ownership and description-tag methods.
Run with Python and a C++17 compiler on PATH (or CXX).
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / "indra/newview"


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    obj = (VIEWER / "llviewerobject.cpp").read_text(encoding="utf-8")
    vol = (VIEWER / "llvovolume.cpp").read_text(encoding="utf-8")
    setter = function(obj, "void LLViewerObject::setCachedObjectDescription(")
    refresh = function(vol, "bool LLVOVolume::projectorShadowsDisabled() const")
    harness = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <deque>
#include <set>
#include <cmath>
#include <limits>
#include <string>
#include <unordered_set>
#include <map>
#include <vector>
#include "llprojectorshadowselection.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
using F64 = double;
struct LLStringUtil {
    static void toLower(std::string& s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    }
};
struct LLFrameTimer {
    inline static double now = 1.0;
    static double getElapsedSeconds() { return now; }
};
bool gCubeSnapshot = false, gSnapshot = false;
bool llfinite(float value) { return std::isfinite(value); }
struct Request { int id, relevance; double not_before; int attempts; bool projector; };
std::deque<Request> sRenderPropertyRequests;
std::unordered_set<int> sRenderQueuedObjectIDs;
struct LLViewerObject {
    std::string mObjectDescription;
    bool mObjectDescriptionValid = false;
    bool mNoShadowDescriptionTag = false;
    int dirty = 0;
    void markDescriptionRenderStateChanged() { ++dirty; }
    void setCachedObjectDescription(const std::string&);
    bool hasNoShadowDescriptionTag() const { return mNoShadowDescriptionTag; }
};
// Fog description handling is independent of the shadow-tag behavior under test.
namespace LLVolumeFog { void descriptionChanged(LLViewerObject&, const std::string&) {} }
struct LLVOAvatar {
    bool complex = false, muted = false, slow = false;
    bool isTooComplex() const { return complex; }
    bool isInMuteList() const { return muted; }
    bool isTooSlow() const { return slow; }
};
struct LLVOVolume : LLViewerObject {
    int id;
    bool light = true, spot = true, hud = false, attached = false;
    LLVOAvatar* avatar = nullptr;
    bool getIsLight() const { return light; }
    bool isLightSpotlight() const { return spot; }
    bool isHUDAttachment() const { return hud; }
    bool isAttachment() const { return attached; }
    LLVOAvatar* getAvatar() const { return avatar; }
    mutable double mNextProjectorDescriptionRequest = 0;
    explicit LLVOVolume(int value) : id(value) {}
    float priority = 1.f;
    float getSpotLightPriority() const { return priority; }
    void updateSpotLightPriority() {}
    int getID() const { return id; }
    bool projectorShadowsDisabled() const;
};
'''
    harness += setter + "\n" + refresh
    pipeline = (VIEWER / "pipeline.cpp").read_text(encoding="utf-8")
    setup = function(pipeline, "void LLPipeline::setupSpotLight(")
    selection = function(pipeline, "void LLPipeline::nominateProjectorShadow(")
    assert "pendingOwner" not in setup
    generate = function(pipeline, "void LLPipeline::generateSunShadow(")
    assert generate.index("updateProjectorShadowEligibility();") < generate.index("if (!sRenderDeferred") < generate.index("getVisiblePointCloud(")
    assert generate.index("if (isMainShadowView()) invalidateProjectorShadowContent();") < generate.index("if (!sRenderDeferred")
    assert generate.index("target->flush();") < generate.index("publishProjectorShadow(i,")
    assert generate.index("else updateProjectorShadowMatrices(get_current_modelview());") < generate.index("getVisiblePointCloud(")
    assert generate.index("publishProjectorShadow(i,") < generate.index("updateProjectorShadowMatrices(saved_view);")
    receiver_transform = function(pipeline, "void LLPipeline::updateProjectorShadowMatrices(")
    assert "glm::dmat4(content.projection)" in receiver_transform and "glm::dmat4(content.view)" in receiver_transform
    assert "getVOVolume" not in receiver_transform
    allocation = function(pipeline, "bool LLPipeline::allocateShadowBuffer(")
    assert allocation.index("invalidateProjectorShadowContent();") < allocation.index("allocateShadowDepth2D(")
    lighting = function(pipeline, "void LLPipeline::renderDeferredLighting(")
    prepare = function(pipeline, "void LLPipeline::prepareReceiverLightAdmission(")
    reset = 'if (gSnapshot || !isMainShadowView()) return;\n' + 'for (auto& slot : mProjectorSlots) slot.pendingOwner = nullptr;'
    assert 'for (auto& slot : mProjectorSlots) slot.pendingOwner = nullptr;' in prepare
    assert 'pendingOwner' not in lighting
    assert 'mReceiverAdmission.insert(drawable->getVObj()->getID()).second' in prepare
    assert 'nominateProjectorShadow(drawable);' in prepare
    unlink = function(pipeline, "void LLPipeline::unlinkDrawable(")
    removal = function(unlink, "    for (U32 i = 0; i < std::size(mProjectorSlots); ++i)")
    advance = function(generate[generate.index("const bool gen_shadow"):], "        if (isMainShadowView() && !gSnapshot")
    assert "getVelocityStat" not in advance and "gSnapshot" in advance
    projection = function(generate[generate.index("const bool gen_shadow"):], "        for (U32 i = 0; i < mProjectorSlots.size(); ++i)")
    owner_check = projection[projection.index("            set_current_projection(saved_proj);") + len("            set_current_projection(saved_proj);"):projection.index("            LLVector3 params")]
    for signature in ["void LLPipeline::setupSpotLight(", "void LLPipeline::bindAlphaProjectors(", "void LLPipeline::bindVolumeFogLighting("]:
        assert "getProjectorShadowIndex(" in function(pipeline, signature)
    harness += r'''
using U32 = unsigned;
using S32 = int;
using F32 = float;
U32 gFrameCount = 10;

namespace LLViewerAutomation {
    int retired = 0;
    void recordProjectorCandidate(int, float, const char*, bool) {}
    void recordShadowEvent(const char*, int) { ++retired; }
    void recordProjectorFade(float, float) {}
}
struct Settings { int local_count = 4096; } gSavedSettings;
template<class T> struct LLCachedControl {
    Settings& settings;
    LLCachedControl(Settings& value, const char*, T) : settings(value) {}
    operator T() const { return T(settings.local_count); }
};
template<class T> T llclamp(T x,T a,T b) { return std::clamp(x,a,b); }
template<class T> T llmin(T a,T b) { return std::min(a,b); }
template<class T> T llmax(T a,T b) { return std::max(a,b); }
struct FrameInterval { float seconds=.1f; float value() const { return seconds; } } gFrameIntervalSeconds;
struct LLViewerCamera {
    enum eCameraID { CAMERA_SPOT_SHADOW0 = 4 };
    static inline eCameraID sCurCameraID;
};
#define llassert assert
struct LLDrawable {
    LLVOVolume* volume;
    bool dead = false, light_state = true;
    enum { LIGHT = 1 };
    bool isDead() const { return dead; }
    bool isState(int) const { return light_state; }
    LLVOVolume* getVOVolume() { return volume; }
    LLVOVolume* getVObj() { return volume; }
};
struct DrawablePtr {
    LLDrawable* p = nullptr;
    operator LLDrawable*() const { return p; }
    LLDrawable* operator->() const { return p; }
    bool notNull() const { return p != nullptr; }
    bool isNull() const { return p == nullptr; }
    DrawablePtr& operator=(LLDrawable* value) { p = value; return *this; }
};
struct FakeTarget {
    U32 depth = 1, width = 1024, height = 1024;
    U32 getDepth() const { return depth; }
    U32 getWidth() const { return width; }
    U32 getHeight() const { return height; }
    void release() { depth = 0; }
};
template<class T> using LLPointer = DrawablePtr;
struct LLPipeline {
    int mProjectorBenefitMode=0;
    static inline bool sReflectionRender = false, sImpostorRender = false, sRenderingHUDs = false;
    static inline bool sRenderDeferred = true, sRenderAttachedLights = true;
    static inline int RenderShadowDetail = 2;
    int mMainRT = 0, mAuxiliaryRT = 1;
    int* mRT = &mMainRT;
    U32 mProjectorSelectionFrame = ~0U;
    FakeTarget mSpotShadow[2], mSpotShadowArray;
    bool mProjectorShadowArray = false;
    FakeTarget* getSpotShadowTarget(U32 i) { return mProjectorShadowArray ? &mSpotShadowArray : &mSpotShadow[i]; }
    struct ProjectorShadowContent {
        DrawablePtr owner;
        U32 frame = 0, resourceGeneration = 0, layer = 0, resolution = 0;
        glm::mat4 view, projection;
    };
    struct Cache { U32 reusedFrame=~0U; bool unchanged=true, valid=false; bool unchangedSinceValidation() const { return unchanged; } };
    struct Depth {void reset(){}};
    struct Slot { Depth stableDepth; std::vector<int> opaqueObservations; DrawablePtr owner, pendingOwner; float fade=1; ProjectorShadowContent content; Cache cache; std::vector<int> preparedGroups, preparedDraws; };
    static constexpr U32 PROJECTOR_SHADOW_RENDER_CAPACITY = 2;
    U32 getProjectorShadowCapacity() const { return PROJECTOR_SHADOW_RENDER_CAPACITY; }
    std::vector<Slot> mProjectorSlots{2};
    U32 mProjectorShadowResourceGeneration = 0;
    bool isProjectorShadowValid(U32) const;
    void invalidateProjectorShadowContent();
    void updateProjectorShadowMatrices(const glm::mat4&);
    glm::mat4 mSunShadowMatrix[6], mPCSSInverseMatrix[6];
    void publishProjectorShadow(U32, const glm::mat4&, const glm::mat4&);
    void releaseSpotShadowTargets();
    bool isMainShadowView() const;
    bool canRenderProjectorShadows() const;
    bool isProjectorShadowEligible(LLDrawable*) const;
    int getProjectorShadowIndex(LLDrawable*) const;
    void updateProjectorShadowEligibility();
    U32 mReceiverAdmissionFrame = ~0U;
    std::set<int> mReceiverAdmission;
    void nominate(LLDrawable*, const std::map<LLDrawable*, F32>* scores = nullptr);
    void resetNominations();
    void unlink(LLDrawable*);
    void advanceSelection();
    int prepareOwners();
} gPipeline;
auto& mProjectorSlots = gPipeline.mProjectorSlots;
'''
    for signature in ["bool LLPipeline::isMainShadowView() const", "bool LLPipeline::canRenderProjectorShadows() const", "bool LLPipeline::isProjectorShadowEligible(", "S32 LLPipeline::getProjectorShadowIndex(", "void LLPipeline::updateProjectorShadowEligibility()", "bool LLPipeline::isProjectorShadowValid(", "void LLPipeline::invalidateProjectorShadowContent()", "void LLPipeline::publishProjectorShadow(", "void LLPipeline::releaseSpotShadowTargets()", "void LLPipeline::updateProjectorShadowMatrices("]:
        harness += function(pipeline, signature) + "\n"
    harness += function(pipeline, "F64 projectorSelectionPriority(") + function(pipeline, "F32 projectorFadeStep(")
    harness += selection.replace("LLPipeline::nominateProjectorShadow", "LLPipeline::nominate") + "\n"
    harness += "void LLPipeline::resetNominations() {\n" + reset + "}\n"
    harness += "void LLPipeline::unlink(LLDrawable* drawablep) {\n" + removal + "}\n"
    harness += "void LLPipeline::advanceSelection() {\n" + advance + "}\n"
    harness += "int LLPipeline::prepareOwners() { int prepared = 0; for (S32 i = 0; i < 2; ++i) {\n" + owner_check + "++prepared; } return prepared; }\n"
    harness += r'''
int main() {
    LLVOVolume light(1);
    for (const auto& description : {"[no-shadow]", "Lamp [NO-SHADOW] warm", "[sss][No-Shadow]"}) {
        light.setCachedObjectDescription(description);
        assert(light.projectorShadowsDisabled());
        assert(light.mObjectDescription == description);
    }
    for (const auto& description : {"", "(no description)", "no-shadow", "[no-shadows]", "[no shadow]", "[sss]"}) {
        light.setCachedObjectDescription(description);
        assert(!light.projectorShadowsDisabled());
    }
    light.setCachedObjectDescription("[no-shadow]");
    int dirtied = light.dirty;
    light.setCachedObjectDescription("[no-shadow]");
    assert(light.dirty == dirtied);
    light.setCachedObjectDescription("ordinary lamp");
    assert(light.dirty == dirtied + 1 && !light.projectorShadowsDisabled());
    // Repeated renderer calls cannot flood the metadata queue.
    assert(sRenderPropertyRequests.size() == 1);
    assert(sRenderPropertyRequests.front().projector);
    sRenderPropertyRequests.clear(); sRenderQueuedObjectIDs.clear();
    LLFrameTimer::now = 60;
    light.projectorShadowsDisabled();
    assert(sRenderPropertyRequests.empty());
    LLFrameTimer::now = 61;
    light.projectorShadowsDisabled();
    assert(sRenderPropertyRequests.size() == 1);
    LLFrameTimer::now = 122;
    light.projectorShadowsDisabled();
    assert(sRenderPropertyRequests.size() == 1); // still queued: deduplicate
    // A child uses its own description; an unrelated tagged root cannot affect it.
    LLVOVolume root(2), child(3);
    root.setCachedObjectDescription("[no-shadow]");
    child.setCachedObjectDescription("child light");
    assert(root.projectorShadowsDisabled() && !child.projectorShadowsDisabled());
    // Cubemap rendering consumes cached flags without creating network work.
    auto size = sRenderPropertyRequests.size();
    gCubeSnapshot = true;
    LLVOVolume probe_view_light(4);
    probe_view_light.setCachedObjectDescription("[no-shadow]");
    assert(probe_view_light.projectorShadowsDisabled());
    assert(sRenderPropertyRequests.size() == size);
    // Run the actual opaque shadow binding, nomination, and slot-release code.
    gCubeSnapshot = false;
    LLDrawable first{&root}, second{&child};
    mProjectorSlots[0].owner = &first;
    mProjectorSlots[0].pendingOwner = &first;
    assert(gPipeline.getProjectorShadowIndex(&first) == -1);
    gPipeline.updateProjectorShadowEligibility();
    assert(!mProjectorSlots[0].owner.notNull() && !mProjectorSlots[0].pendingOwner.notNull());
    assert(mProjectorSlots[0].fade == 0.f);
    gPipeline.nominate(&first);
    assert(!mProjectorSlots[0].pendingOwner.notNull());
    gPipeline.nominate(&second);
    assert(mProjectorSlots[0].pendingOwner == &second);
    mProjectorSlots[0].owner = &second;
    assert(gPipeline.getProjectorShadowIndex(&second) == -1); // ownership is not rendered content
    gPipeline.publishProjectorShadow(0, glm::mat4(2), glm::mat4(3));
    assert(gPipeline.getProjectorShadowIndex(&second) == 0);
    root.setCachedObjectDescription("ordinary lamp");
    root.priority = 2.f;
    gPipeline.nominate(&first);
    assert(mProjectorSlots[0].pendingOwner == &first);
    assert(mProjectorSlots[1].pendingOwner == &second);

    // Equal scores use persistent identity regardless of visitation order; repeated receivers deduplicate.
    mProjectorSlots[0].owner = mProjectorSlots[1].owner = nullptr;
    root.priority = child.priority = 1.f;
    gPipeline.resetNominations(); gPipeline.nominate(&second); gPipeline.nominate(&first); gPipeline.nominate(&first);
    assert(mProjectorSlots[0].pendingOwner == &first && mProjectorSlots[1].pendingOwner == &second);
    gPipeline.resetNominations(); gPipeline.nominate(&first); gPipeline.nominate(&second);
    assert(mProjectorSlots[0].pendingOwner == &first && mProjectorSlots[1].pendingOwner == &second);
    for (float score : {0.f, -1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        gPipeline.resetNominations(); root.priority = score; gPipeline.nominate(&first);
        assert(mProjectorSlots[0].pendingOwner.isNull());
    }
    root.priority = 2.f;
    // Demand loss retires immediately; stale or screenshot demand cannot retire main owners.
    gPipeline.mReceiverAdmissionFrame = gFrameCount;
    gPipeline.mReceiverAdmission = {root.id};
    mProjectorSlots[0].owner = &first; mProjectorSlots[1].owner = &second;
    mProjectorSlots[0].fade = mProjectorSlots[1].fade = 1.f;
    gPipeline.updateProjectorShadowEligibility();
    assert(mProjectorSlots[0].owner == &first && mProjectorSlots[1].owner.isNull() && mProjectorSlots[1].fade == 0.f);
    gPipeline.mReceiverAdmission.clear(); gSnapshot = true;
    gPipeline.updateProjectorShadowEligibility();
    assert(mProjectorSlots[0].owner == &first);
    gPipeline.nominate(&second); assert(mProjectorSlots[0].pendingOwner.isNull());
    gSnapshot = false; --gPipeline.mReceiverAdmissionFrame;
    gPipeline.updateProjectorShadowEligibility(); assert(mProjectorSlots[0].owner == &first);
    gPipeline.mReceiverAdmissionFrame = gFrameCount;
    gPipeline.updateProjectorShadowEligibility(); assert(mProjectorSlots[0].owner.isNull());
    gPipeline.mReceiverAdmissionFrame = ~0U;

    // Every hard policy exclusion revokes both current and pending ownership immediately.
    for (int reason = 0; reason < 15; ++reason) {
        LLVOVolume a(10), b(11); LLDrawable da{&a}, db{&b}; LLVOAvatar avatar;
        gSavedSettings.local_count = 4096; LLPipeline::RenderShadowDetail = 2;
        LLPipeline::sRenderDeferred = LLPipeline::sRenderAttachedLights = true;
        mProjectorSlots[0].owner = mProjectorSlots[0].pendingOwner = &da;
        mProjectorSlots[1].owner = mProjectorSlots[1].pendingOwner = &db;
        mProjectorSlots[0].fade = mProjectorSlots[1].fade = 1.f;
        gPipeline.publishProjectorShadow(0, glm::mat4(1), glm::mat4(1));
        gPipeline.publishProjectorShadow(1, glm::mat4(1), glm::mat4(1));
        switch (reason) {
        case 0: gSavedSettings.local_count = 0; break;
        case 1: gSavedSettings.local_count = -1; break;
        case 2: LLPipeline::RenderShadowDetail = 0; break;
        case 3: LLPipeline::RenderShadowDetail = 1; break;
        case 4: LLPipeline::sRenderDeferred = false; break;
        case 5: da.dead = true; break;
        case 6: da.light_state = false; break;
        case 7: a.light = false; break;
        case 8: a.spot = false; break;
        case 9: a.hud = true; break;
        case 10: a.attached = true; LLPipeline::sRenderAttachedLights = false; break;
        case 11: a.avatar = &avatar; avatar.complex = true; break;
        case 12: a.avatar = &avatar; avatar.muted = true; break;
        case 13: a.avatar = &avatar; avatar.slow = true; break;
        case 14: a.setCachedObjectDescription("[no-shadow]"); break;
        }
        assert(gPipeline.getProjectorShadowIndex(&da) == -1); // refusal before cleanup
        gPipeline.updateProjectorShadowEligibility();
        assert(mProjectorSlots[0].owner.isNull() && mProjectorSlots[0].pendingOwner.isNull() && mProjectorSlots[0].fade == 0.f);
        assert((reason < 5) == mProjectorSlots[1].owner.isNull());
        gSavedSettings.local_count = 4096; LLPipeline::RenderShadowDetail = 2;
        LLPipeline::sRenderDeferred = LLPipeline::sRenderAttachedLights = true;
        gPipeline.resetNominations();
        assert(mProjectorSlots[0].pendingOwner.isNull() && mProjectorSlots[1].pendingOwner.isNull());
        mProjectorSlots[1].owner = nullptr;
    }
    // Disable/re-enable cannot resurrect an old target; the replacement starts at zero fade.
    root.setCachedObjectDescription("ordinary lamp");
    mProjectorSlots[0].owner = mProjectorSlots[0].pendingOwner = &first;
    mProjectorSlots[1].owner = mProjectorSlots[1].pendingOwner = &second;
    mProjectorSlots[0].fade = mProjectorSlots[1].fade = 1.f;
    gSavedSettings.local_count = 0;
    gPipeline.updateProjectorShadowEligibility();
    gSavedSettings.local_count = 4096;
    gPipeline.updateProjectorShadowEligibility(); gPipeline.advanceSelection();
    assert(mProjectorSlots[0].owner.isNull() && mProjectorSlots[1].owner.isNull());
    ++gFrameCount; gPipeline.nominate(&first); gPipeline.advanceSelection();
    assert(mProjectorSlots[0].owner == &first && mProjectorSlots[0].fade == 0.f);
    gPipeline.advanceSelection(); assert(mProjectorSlots[0].fade == 0.f); // repeated main submission is read-only
    ++gFrameCount; gPipeline.advanceSelection(); assert(mProjectorSlots[0].fade == .1f);
    gPipeline.unlink(&first);
    assert(mProjectorSlots[0].owner.isNull() && mProjectorSlots[0].pendingOwner.isNull() && mProjectorSlots[0].fade == 0.f);
    // Empty slots also normalize old fade; missing volumes retire rather than dereference.
    mProjectorSlots[1].fade = 1.f; first.volume = nullptr;
    mProjectorSlots[0].owner = mProjectorSlots[0].pendingOwner = &first;
    gPipeline.updateProjectorShadowEligibility();
    assert(mProjectorSlots[0].owner.isNull() && mProjectorSlots[0].pendingOwner.isNull());
    assert(mProjectorSlots[0].fade == 0.f && mProjectorSlots[1].fade == 0.f); first.volume = &root;
    // Read-only preview/probe policy cannot clear, nominate, or advance main ownership.
    for (int view = 0; view < 5; ++view) {
        mProjectorSlots[0].owner = mProjectorSlots[0].pendingOwner = &first; mProjectorSlots[0].fade = .75f;
        mProjectorSlots[1].owner = mProjectorSlots[1].pendingOwner = nullptr;
        if (view == 0) gPipeline.mRT = &gPipeline.mAuxiliaryRT;
        if (view == 1) gCubeSnapshot = true;
        if (view == 2) LLPipeline::sReflectionRender = true;
        if (view == 3) LLPipeline::sImpostorRender = true;
        if (view == 4) LLPipeline::sRenderingHUDs = true;
        gPipeline.publishProjectorShadow(0, glm::mat4(2), glm::mat4(3));
        assert(!gPipeline.isMainShadowView());
        gSavedSettings.local_count = 0;
        assert(gPipeline.getProjectorShadowIndex(&first) == -1);
        gPipeline.updateProjectorShadowEligibility(); gPipeline.resetNominations(); gPipeline.advanceSelection();
        assert(mProjectorSlots[0].owner == &first && mProjectorSlots[0].pendingOwner == &first && mProjectorSlots[0].fade == .75f);
        gSavedSettings.local_count = 4096;
        assert(gPipeline.getProjectorShadowIndex(&first) == 0); // opaque probe reuse still allowed
        gPipeline.nominate(&second); assert(mProjectorSlots[1].pendingOwner.isNull());
        gPipeline.advanceSelection();
        assert(mProjectorSlots[0].owner == &first && mProjectorSlots[0].fade == .75f);
        assert(gPipeline.prepareOwners() == 0); // auxiliary views only reproject captured content
        // The projection loop must reject invalid owners without retiring main-view state.
        for (int invalid = 0; invalid < 3; ++invalid) {
            if (invalid == 0) first.volume = nullptr;
            if (invalid == 1) root.light = false;
            if (invalid == 2) root.setCachedObjectDescription("[no-shadow]");
            gPipeline.updateProjectorShadowEligibility(); gPipeline.advanceSelection();
            assert(gPipeline.prepareOwners() == 0);
            assert(mProjectorSlots[0].owner == &first && mProjectorSlots[0].pendingOwner == &first && mProjectorSlots[0].fade == .75f);
            first.volume = &root; root.light = true; root.setCachedObjectDescription("ordinary lamp");
        }
        gPipeline.mRT = &gPipeline.mMainRT; gCubeSnapshot = false;
        LLPipeline::sReflectionRender = LLPipeline::sImpostorRender = LLPipeline::sRenderingHUDs = false;
    }
    gPipeline.resetNominations();
    assert(mProjectorSlots[0].pendingOwner.isNull() && mProjectorSlots[1].pendingOwner.isNull());

    // A marginal challenger cannot evict an incumbent; a >25% improvement can.
    LLVOVolume challenger(4); LLDrawable third{&challenger};
    root.priority=100.f; child.priority=200.f; challenger.priority=124.f;
    mProjectorSlots[0].owner=&first; mProjectorSlots[1].owner=&second;
    gPipeline.resetNominations();gPipeline.nominate(&third);gPipeline.nominate(&first);gPipeline.nominate(&second);
    assert(mProjectorSlots[0].pendingOwner==&second && mProjectorSlots[1].pendingOwner==&first);
    challenger.priority=126.f;
    gPipeline.resetNominations();gPipeline.nominate(&first);gPipeline.nominate(&third);gPipeline.nominate(&second);
    assert(mProjectorSlots[0].pendingOwner==&second && mProjectorSlots[1].pendingOwner==&third);
    std::map<LLDrawable*, float> benefitScores{{&first,300.f},{&second,10.f},{&third,20.f}};
    gPipeline.mProjectorBenefitMode=1;
    gPipeline.resetNominations();
    gPipeline.nominate(&second,&benefitScores);
    gPipeline.nominate(&third,&benefitScores);
    gPipeline.nominate(&first,&benefitScores);
    assert(mProjectorSlots[0].pendingOwner==&first && mProjectorSlots[1].pendingOwner==&third);
    gPipeline.mProjectorBenefitMode=0;
    assert(projectorSelectionPriority(.99f,true)==0.);
    assert(projectorSelectionPriority(1.f,true)==1.25);
    assert(std::isfinite(projectorSelectionPriority(std::numeric_limits<float>::max(),true)));
    assert(projectorFadeStep(-1.f)==0.f && projectorFadeStep(2.f)==.1f);
    assert(projectorFadeStep(std::numeric_limits<float>::quiet_NaN())==0.f);
    assert(projectorFadeStep(std::numeric_limits<float>::infinity())==0.f);
    mProjectorSlots[0].owner=mProjectorSlots[1].owner=nullptr;
    mProjectorSlots[0].pendingOwner=&first;mProjectorSlots[1].pendingOwner=&second;
    mProjectorSlots[0].fade=mProjectorSlots[1].fade=1.f;
    ++gFrameCount;gPipeline.advanceSelection();
    assert(mProjectorSlots[0].fade==0.f && mProjectorSlots[1].fade==0.f);
    for(int hz : {30,60,144}) {
        gFrameIntervalSeconds.seconds=1.f/hz;
        mProjectorSlots[0].owner=&first;mProjectorSlots[1].owner=&second;
        // Reversed ranking must not move retained owners between physical slots.
        mProjectorSlots[0].pendingOwner=&second;mProjectorSlots[1].pendingOwner=&first;
        mProjectorSlots[0].fade=mProjectorSlots[1].fade=0.f;
        for(int frame=0;frame<hz;++frame) {
            ++gFrameCount;gPipeline.advanceSelection();
            float before=mProjectorSlots[0].fade;gPipeline.advanceSelection();assert(mProjectorSlots[0].fade==before);
            assert(mProjectorSlots[0].owner==&first && mProjectorSlots[1].owner==&second);
        }
        assert(std::abs(mProjectorSlots[0].fade-1.f)<1.e-5f);
        mProjectorSlots[0].pendingOwner=&second;mProjectorSlots[1].pendingOwner=&third;
        for(int frame=0;frame<hz+1;++frame){++gFrameCount;gPipeline.advanceSelection();}
        assert(mProjectorSlots[0].owner==&third && mProjectorSlots[1].owner==&second);
        assert(mProjectorSlots[0].fade<=2.f/hz); // replacement starts nearly invisible, with no inherited fade
        for(int frame=0;frame<hz;++frame){++gFrameCount;gPipeline.advanceSelection();}
        assert(std::abs(mProjectorSlots[0].fade-1.f)<1.e-5f);
    }
    gFrameIntervalSeconds.seconds=.1f;
    gSnapshot=true;float before=mProjectorSlots[0].fade;++gFrameCount;gPipeline.advanceSelection();
    assert(mProjectorSlots[0].fade==before);gSnapshot=false;
    mProjectorSlots[0].owner=&first;mProjectorSlots[1].owner=nullptr;

    // Current owner, current frame and current allocation must all match the captured depth.
    mProjectorSlots[0].owner = &first;
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    assert(gPipeline.getProjectorShadowIndex(&first) == 0);
    assert(gPipeline.mProjectorSlots[0].content.view[0][0] == 7);
    assert(gPipeline.mProjectorSlots[0].content.projection[0][0] == 9);
    ++gFrameCount;
    assert(gPipeline.getProjectorShadowIndex(&first) == -1); // generation skipped this frame
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    gPipeline.invalidateProjectorShadowContent(); // repeated main generation can return early in the same frame
    assert(gPipeline.getProjectorShadowIndex(&first) == -1);
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    mProjectorSlots[0].owner = &second;
    assert(gPipeline.getProjectorShadowIndex(&second) == -1); // old owner's map
    mProjectorSlots[0].owner = &first;
    ++gPipeline.mProjectorShadowResourceGeneration;
    assert(gPipeline.getProjectorShadowIndex(&first) == -1); // same owner after resource replacement
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    for (int missing = 0; missing < 3; ++missing) {
        auto& target = gPipeline.mSpotShadow[0];
        if (missing == 0) target.depth = 0;
        if (missing == 1) target.width = 0;
        if (missing == 2) target.height = 0;
        assert(gPipeline.getProjectorShadowIndex(&first) == -1);
        target = {};
    }
    gCubeSnapshot = true;
    gPipeline.releaseSpotShadowTargets();
    assert(gPipeline.getProjectorShadowIndex(&first) == 0); // probe allocation lifecycle preserves shared maps
    gCubeSnapshot = false;
    gPipeline.releaseSpotShadowTargets();
    assert(gPipeline.getProjectorShadowIndex(&first) == -1);
    assert(gPipeline.mProjectorSlots.empty());
    gPipeline.mProjectorSlots.resize(2);
    gPipeline.mProjectorSlots[0].owner = &first;
    gPipeline.mSpotShadow[0] = {};
    assert(gPipeline.getProjectorShadowIndex(&first) == -1); // allocated is not rendered
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    assert(gPipeline.getProjectorShadowIndex(&first) == 0);
    gPipeline.mProjectorShadowArray = true;
    gPipeline.mSpotShadowArray = {};
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    assert(gPipeline.isProjectorShadowValid(0));
    mProjectorSlots[0].cache.reusedFrame = gFrameCount;
    mProjectorSlots[0].cache.unchanged = false;
    assert(!gPipeline.isProjectorShadowValid(0)); // late mutation suppresses every shared receiver
    mProjectorSlots[0].cache.unchanged = true;
    assert(gPipeline.isProjectorShadowValid(0));
    mProjectorSlots[0].cache.reusedFrame = ~0U;
    gPipeline.mProjectorSlots[0].content.layer = 1;
    assert(!gPipeline.isProjectorShadowValid(0));
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    ++gPipeline.mSpotShadowArray.width;
    assert(!gPipeline.isProjectorShadowValid(0));
    gPipeline.mProjectorShadowArray = false;
    gPipeline.publishProjectorShadow(0, glm::mat4(7), glm::mat4(9));
    // Reproject one captured depth map for different receivers at skybox altitude.
    const glm::mat4 light_view = glm::lookAt(glm::vec3(4,5,3008), glm::vec3(4,5,3000), glm::vec3(0,1,0));
    const glm::mat4 projection = glm::perspective(1.f, 1.2f, .1f, 20.f);
    const glm::dvec4 world(4.25,5.25,3004,1);
    const glm::dmat4 to_texture(.5,0,0,0, 0,.5,0,0, 0,0,.5,0, .5,.5,.5,1);
    auto expected = to_texture * glm::dmat4(projection) * glm::dmat4(light_view) * world;
    expected /= expected.w;
    gPipeline.publishProjectorShadow(0, light_view, projection);
    for (const auto& eye : {glm::vec3(4,5,3005), glm::vec3(8,7,3006), glm::vec3(3,9,3007)}) {
        const auto receiver_view = glm::lookAt(eye, glm::vec3(world), glm::vec3(0,1,0));
        gPipeline.updateProjectorShadowMatrices(receiver_view);
        const auto receiver_point = glm::dmat4(receiver_view) * world;
        auto actual = glm::dmat4(gPipeline.mSunShadowMatrix[4]) * receiver_point;
        actual /= actual.w;
        assert(glm::length(glm::dvec3(actual - expected)) < 1e-5);
        auto restored = glm::dmat4(gPipeline.mPCSSInverseMatrix[4]) * actual;
        restored /= restored.w;
        assert(glm::length(glm::dvec3(restored - receiver_point)) < 1e-4);
        assert(gPipeline.mProjectorSlots[0].content.view == light_view);
    }
    gPipeline.unlink(&first);
    assert(gPipeline.mProjectorSlots[0].content.owner.isNull());
    assert(!gPipeline.isProjectorShadowValid(999));
    gPipeline.publishProjectorShadow(999,glm::mat4(1),glm::mat4(1));
    // The production policy supports zero through eight slots without changing receiver routing.
    std::vector<LLVOVolume> volumes;
    std::vector<LLDrawable> lights;
    volumes.reserve(10); lights.reserve(10);
    for(int i=0;i<10;++i) volumes.emplace_back(100+i);
    for(int i=0;i<10;++i) { lights.push_back({&volumes[i]}); volumes[i].priority=100.f+i; }
    for(int count=0;count<=8;++count) {
        mProjectorSlots.clear(); mProjectorSlots.resize(count);
        for(auto& light:lights) gPipeline.nominate(&light);
        for(int i=0;i<count;++i) assert(mProjectorSlots[i].pendingOwner==&lights[9-i]);
        ++gFrameCount; gPipeline.advanceSelection();
        assert(LLProjectorShadowSelection::uniqueOwners(mProjectorSlots));
        for(int i=0;i<count;++i) {
            assert(mProjectorSlots[i].owner==&lights[9-i]);
            assert(mProjectorSlots[i].fade==0.f && mProjectorSlots[i].content.owner.isNull());
        }
        for(int frame=0;frame<12;++frame) { ++gFrameCount; gPipeline.advanceSelection(); }
        for(auto& slot:mProjectorSlots) assert(slot.fade>0.f);
        std::vector<LLDrawable*> owners;
        for(auto& slot:mProjectorSlots) owners.push_back(slot.owner);
        std::reverse(mProjectorSlots.begin(),mProjectorSlots.end());
        for(int i=0;i<count;++i) mProjectorSlots[i].pendingOwner=owners[i];
        ++gFrameCount; gPipeline.advanceSelection();
        for(int i=0;i<count;++i) assert(mProjectorSlots[i].owner==owners[count-1-i]);
        mProjectorSlots.resize(count/2);
        mProjectorSlots.resize(count);
        gPipeline.resetNominations();
        for(auto& light:lights) { gPipeline.nominate(&light); gPipeline.nominate(&light); }
        ++gFrameCount; gPipeline.advanceSelection();
        assert(LLProjectorShadowSelection::uniqueOwners(mProjectorSlots));
        for(auto& slot:mProjectorSlots) slot.pendingOwner=nullptr;
        for(int frame=0;frame<120;++frame) { ++gFrameCount; gPipeline.advanceSelection(); }
        for(auto& slot:mProjectorSlots) assert(slot.owner.isNull() && slot.fade==0.f);
    }
}
'''
    compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        raise RuntimeError("A C++17 compiler is required")
    with tempfile.TemporaryDirectory(prefix="no-shadow-test-") as tmp:
        source = Path(tmp) / "test.cpp"
        binary = Path(tmp) / ("test.exe" if os.name == "nt" else "test")
        source.write_text(harness, encoding="utf-8")
        subprocess.run([compiler, "-std=c++17", "-I", str(VIEWER), "-I", str(ROOT / "build-vc170-64/packages/include"), str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    print("PASS: tag parsing/removal, description preservation, exact-prim scope, refresh throttling/deduplication, cubemap behavior, shadow binding, 15 eligibility exclusions, retirement/re-enable/removal, main-view ordering, preview/probe isolation, current-frame/resource/owner validity/publication, resident retention, 30/60/144 Hz time-only fades, and 0-8-slot nomination/uniqueness/reordering/shrink/grow/retirement")


if __name__ == "__main__":
    main()
