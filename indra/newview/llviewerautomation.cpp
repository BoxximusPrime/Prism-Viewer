#include "llviewerprecompiledheaders.h"
#include "llviewerautomation.h"
#include "llhairmesh.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llagentpilot.h"
#include "llviewerjoystick.h"
#include "llappviewer.h"
#include "llcontrol.h"
#include "lldir.h"
#include "llenvironment.h"
#include "llsettingsvo.h"
#include "lleventapi.h"
#include "lltimer.h"
#include "llsdutil.h"
#include "llgl.h"
#include "llleap.h"
#include "llnotificationsutil.h"
#include "llpanellogin.h"
#include "llstartup.h"
#include "llversioninfo.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "llviewerwindow.h"
#include "llvovolume.h"
#include "llwindow.h"
#include "pipeline.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <deque>
#include <filesystem>
#include <map>
#include <vector>

extern bool gCubeSnapshot;

namespace
{
bool camera_locked = false;
struct CameraPose
{
    LLVector3d position;
    LLVector3 forward, up;
    F32 fov = 1.f;
    LLUUID region;
};
struct CameraStep { S32 frame; CameraPose pose; };
CameraPose camera_pose, replay_original_pose;
std::vector<CameraStep> camera_steps;
size_t next_camera_step = 0;
bool replay_restore_pending = false;
LLSD capture_camera_steps, replay_restoration;
LLSD original_settings = LLSD::emptyMap();
std::deque<LLSD> requests;
LLLeap::weak_t bridge;
bool bridge_started = false;

struct Query { std::string name; GLuint start, end; };
struct Frame
{
    std::vector<Query> queries;
    std::map<std::string, F64> cpu_times;
    LLSD shadows, camera;
    S32 camera_step = -1;
    GLuint completion = 0;
    S32 index = 0;
    bool cpu_complete = false;
    F64 interval = 0, submit = 0, elapsed = 0;
};
Frame current_frame;
std::deque<Frame> pending;
std::vector<GLuint> query_pool, free_queries;
std::vector<LLSD> samples;
LLSD capture_metadata, capture_end_metadata;
std::string capture_state = "idle", capture_error, capture_id;
S32 shadow_event_details = 0, shadow_candidate_details = 0, shadow_benefit_details = 0;
constexpr S32 MAX_SHADOW_DETAILS = 4096;
constexpr S32 MAX_SAMPLE_PAGE = 64;
S32 target_frames = 0, warmup_frames = 0, submitted_frames = 0;
F64 previous_frame_time = 0, submission_start = 0, capture_started = 0;
bool recording_frame = false, main_view_ended = false;
bool shadow_diagnostics = true;
bool query_overflow = false;
thread_local bool recording_cpu = false;
std::map<std::string, F64> cpu_times;
F64 cpu_frame_start = 0;
S32 cpu_frame_submission = 0;

F64 captureClock()
{
    static const auto origin = std::chrono::steady_clock::now();
    // Local elapsed seconds avoid epoch precision loss; zero remains the inactive sentinel.
    return std::chrono::duration<F64>(std::chrono::steady_clock::now() - origin).count() + 1.;
}
bool active() { return capture_state == "warming" || capture_state == "capturing" || capture_state == "draining"; }
LLSD vector3(const LLVector3& v) { LLSD a; for (int i=0; i<3; ++i) a.append(v.mV[i]); return a; }
LLSD vector3d(const LLVector3d& v) { LLSD a; for (int i=0; i<3; ++i) a.append(v.mdV[i]); return a; }
bool finiteVector(const LLSD& a)
{
    if (!a.isArray() || a.size() != 3) return false;
    for (const auto& v : llsd::inArray(a))
        if ((!v.isInteger() && !v.isReal()) || !std::isfinite(v.asReal())) return false;
    return true;
}
bool renderSetting(const std::string& name)
{
    return name.find("Render") == 0 || name.find("BoxxySSS") == 0 || name.find("BoxxyHair") == 0 ||
           name == "WindowWidth" || name == "WindowHeight" || name == "FullScreen" ||
           name == "MaxFPS" || name == "YieldTime" || name == "BackgroundYieldTime";
}
struct SettingsCollector : LLControlGroup::ApplyFunctor
{
    LLSD values = LLSD::emptyMap();
    void apply(const std::string& name, LLControlVariable* control) override
    {
        if (renderSetting(name))
            values[name] = control->type() == TYPE_BOOLEAN ? LLSD(control->getValue().asBoolean()) : control->getValue();
    }
};
LLSD settings()
{
    SettingsCollector collector;
    gSavedSettings.applyToAll(&collector);
    return collector.values;
}
LLSD camera()
{
    LLSD result;
    auto* cam = LLViewerCamera::getInstance();
    result["position_global"] = vector3d(gAgent.getPosGlobalFromAgent(cam->getOrigin()));
    result["forward"] = vector3(cam->getAtAxis());
    result["up"] = vector3(cam->getUpAxis());
    result["vertical_fov_degrees"] = cam->getView() * RAD_TO_DEG;
    result["locked"] = camera_locked;
    result["width"] = gViewerWindow->getWindowWidthRaw();
    result["height"] = gViewerWindow->getWindowHeightRaw();
    if (gAgent.getRegion())
    {
        result["region"] = gAgent.getRegion()->getName();
        result["region_id"] = gAgent.getRegion()->getRegionID();
        result["region_origin_global"] = vector3d(gAgent.getRegion()->getOriginGlobal());
    }
    return result;
}
bool parseCameraPose(const LLSD& request, CameraPose& pose, std::string& error)
{
    if (!finiteVector(request["position_global"]) || !finiteVector(request["forward"]) || !finiteVector(request["up"]))
    { error = "position_global, forward and up must each contain three finite numbers"; return false; }
    if (!request["vertical_fov_degrees"].isInteger() && !request["vertical_fov_degrees"].isReal())
    { error = "vertical_fov_degrees must be numeric"; return false; }
    const F64 fov = request["vertical_fov_degrees"].asReal();
    CameraPose parsed;
    parsed.position = LLVector3d(request["position_global"]);
    parsed.forward = LLVector3(request["forward"]); parsed.up = LLVector3(request["up"]);
    if (!parsed.forward.isFinite() || !parsed.up.isFinite() || !std::isfinite(fov) || fov < 10. || fov > 120. ||
        parsed.forward.normalize() < .0001f || parsed.up.normalize() < .0001f ||
        (parsed.forward % parsed.up).lengthSquared() < .0001f)
    { error = "Invalid camera basis or vertical FOV (10-120 degrees)"; return false; }
    if ((parsed.position - gAgent.getPositionGlobal()).lengthSquared() > 4096.*4096.)
    { error = "Camera must be within 4096 metres of the agent; move to the target region first"; return false; }
    if (!gAgent.getRegion() || (request.has("region_id") && request["region_id"].asUUID() != gAgent.getRegion()->getRegionID()))
    { error = "Saved camera belongs to a different region"; return false; }
    parsed.fov = (F32)(fov * DEG_TO_RAD); parsed.region = gAgent.getRegion()->getRegionID();
    pose = parsed;
    return true;
}
void setCameraPose(const CameraPose& pose, bool immediate = true)
{
    camera_pose = pose; camera_locked = true;
    gAgentCamera.changeCameraToThirdPerson(false);
    gAgentCamera.setFocusOnAvatar(false, false);
    gAgentCamera.setCameraPosAndFocusGlobal(pose.position, pose.position + LLVector3d(pose.forward)*10., LLUUID::null);
    gAgentCamera.stopCameraAnimation();
    gAgentCamera.stopCameraSmoothing();
    // Replay lets the ordinary camera update observe the move exactly once.
    if (immediate) LLViewerAutomation::applyCamera();
}
bool cameraReplayControllerReady()
{
    return !(gAgentPilot.isPlaying() && gAgentPilot.getOverrideCamera()) &&
        !LLViewerJoystick::getInstance()->getOverrideCamera() && LLViewerJoystick::getInstance()->getCameraNeedsUpdate();
}
bool parseCameraSteps(const LLSD& requested, S32 frames, std::vector<CameraStep>& steps, std::string& error)
{
    if (!cameraReplayControllerReady()) { error = "Camera replay requires the ordinary active camera controller"; return false; }
    if (!camera_locked) { error = "Camera replay requires an existing camera lock"; return false; }
    if (!requested.isArray() || requested.size() < 1 || requested.size() > 64)
    { error = "camera_steps must contain 1-64 camera poses with measured-frame indices"; return false; }
    std::vector<CameraStep> parsed;
    S32 previous = -1;
    for (const auto& item : llsd::inArray(requested))
    {
        if (!item.isMap() || !item["frame"].isInteger() || item["frame"].asInteger() <= previous || item["frame"].asInteger() >= frames)
        { error = "Camera step frames must be unique increasing integers in [0, frames)"; return false; }
        CameraStep step; step.frame = item["frame"].asInteger();
        if (!parseCameraPose(item, step.pose, error)) return false;
        parsed.push_back(step); previous = step.frame;
    }
    steps = std::move(parsed);
    return true;
}
LLSD cameraStepsMetadata(const std::vector<CameraStep>& steps)
{
    LLSD result = LLSD::emptyArray();
    for (const auto& step : steps)
    {
        LLSD item;
        item["frame"] = step.frame;
        item["position_global"] = vector3d(step.pose.position);
        item["forward"] = vector3(step.pose.forward); item["up"] = vector3(step.pose.up);
        item["vertical_fov_degrees"] = step.pose.fov * RAD_TO_DEG;
        item["region_id"] = step.pose.region;
        result.append(item);
    }
    return result;
}
void restoreCameraReplay()
{
    if (!replay_restore_pending) return;
    replay_restore_pending = false;
    if (!gDisconnected && gAgent.getRegion() && gAgent.getRegion()->getRegionID() == replay_original_pose.region)
    {
        setCameraPose(replay_original_pose);
        replay_restoration = "restored_original_locked_pose";
    }
    else
    {
        camera_locked = false;
        replay_restoration = "released_after_region_change_or_disconnect";
    }
    camera_steps.clear(); next_camera_step = 0;
}
void applyCameraStep()
{
    if (next_camera_step < camera_steps.size() && camera_steps[next_camera_step].frame == submitted_frames)
        setCameraPose(camera_steps[next_camera_step++].pose, false);
}
LLSD metadata()
{
    LLSD result;
    result["schema_version"] = 4;
    result["gl_debug_checks"] = gDebugGL;
    result["gl_debug_session"] = gDebugSession;
    result["shadow_diagnostics"] = shadow_diagnostics;
    result["capture_clock"] = "steady_clock_local_seconds";
    result["viewer"] = LLVersionInfo::instance().getChannelAndVersion();
    result["gpu"] = gGLManager.mGLRenderer;
    result["hair_mesh"] = LLHairMesh::diagnostics();
    result["projector_shadows"] = gPipeline.getProjectorShadowDiagnostics();
    result["driver"] = gGLManager.mGLVersionString;
    result["camera"] = camera();
    result["settings"] = settings();
    result["width"] = gViewerWindow->getWindowWidthRaw();
    result["height"] = gViewerWindow->getWindowHeightRaw();
    result["render_width"] = (S32)gPipeline.mRT->screen.getWidth();
    result["render_height"] = (S32)gPipeline.mRT->screen.getHeight();
    result["foreground"] = gViewerWindow->getActive();
    if (auto sky = LLEnvironment::instance().getCurrentSky()) result["sky"] = sky->getSettings();
    if (auto water = LLEnvironment::instance().getCurrentWater()) result["water"] = water->getSettings();
    result["timing_note"] = "GPU scopes are inclusive elapsed intervals; nested scopes must not be added. Frame GPU time ends before presentation, excluding VSync wait and post-present reflection maintenance. CPU frame interval includes idle/presentation. PCSS is embedded in shared lighting shaders: use paired on/off captures. Live scene motion/streaming can change between runs.";
    result["shadow_timing_note"] = "Shadow events span main and post-main rendering; phase identifies the window. end_of_render preserves the pre-present main snapshot; end_of_views follows reflection/snapshot work. GPU post_main_view.* scopes are separate from historical main-view aggregates. Collection waits for both the final GPU fence and this frame's completed CPU payload.";
    result["cpu_timing_note"] = "cpu_ms contains inclusive main-thread wall times for the same submitted frame, from after MCP request processing through main-loop completion, including idle, presentation and background work. Repeated calls accumulate; nested scopes must not be added. Includes waits, not CPU utilization or worker-thread execution. Skinning measures CPU palette preparation and rigged-volume updates, not GPU vertex skinning.";
    return result;
}
void releaseQueries()
{
    recording_cpu = false;
    cpu_times.clear();
    recording_frame = false; main_view_ended = false;
    restoreCameraReplay();
    if (!query_pool.empty()) glDeleteQueries((GLsizei)query_pool.size(), query_pool.data());
    query_pool.clear(); free_queries.clear(); pending.clear(); current_frame = Frame();
}
void failCapture(const std::string& error)
{
    capture_error = error; capture_state = "failed"; releaseQueries();
}
void collect()
{
    // Only read results after the frame's final timestamp is available.
    while (!pending.empty())
    {
        Frame& frame = pending.front();
        if (!frame.cpu_complete) break;
        GLint ready = 0;
        glGetQueryObjectiv(frame.completion, GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!ready) break;
        LLSD sample;
        sample["frame_index"] = frame.index;
        sample["capture_elapsed_ms"] = frame.elapsed;
        if (frame.camera.isDefined())
        {
            sample["camera"] = frame.camera;
            sample["camera_step"] = frame.camera_step;
        }
        sample["frame_interval_ms"] = frame.interval;
        sample["render_submit_ms"] = frame.submit;
        sample["cpu_ms"] = LLSD::emptyMap();
        for (const auto& item : frame.cpu_times) sample["cpu_ms"][item.first] = item.second;
        sample["shadows"] = frame.shadows;
        sample["gpu_ms"] = LLSD::emptyMap();
        for (const auto& query : frame.queries)
        {
            GLuint64 start = 0, end = 0;
            glGetQueryObjectui64v(query.start, GL_QUERY_RESULT, &start);
            glGetQueryObjectui64v(query.end, GL_QUERY_RESULT, &end);
            if (end < start) { failCapture("GPU timestamps were not monotonic"); return; }
            sample["gpu_ms"][query.name] = sample["gpu_ms"][query.name].asReal() + F64(end-start) / 1000000.;
            free_queries.push_back(query.start); free_queries.push_back(query.end);
        }
        free_queries.push_back(frame.completion);
        samples.push_back(sample);
        pending.pop_front();
    }
    if (capture_state == "draining" && pending.empty())
    {
        capture_end_metadata = metadata();
        if (!llsd_equals(capture_metadata["settings"], capture_end_metadata["settings"]))
        { failCapture("Rendering settings changed during capture"); return; }
        capture_state = "complete";
        releaseQueries();
    }
}
LLSD statistics(std::vector<F64> values)
{
    LLSD result;
    if (values.empty()) return result;
    std::sort(values.begin(), values.end());
    F64 total = 0; for (F64 value : values) total += value;
    result["mean"] = total / values.size();
    result["median"] = values.size()%2 ? values[values.size()/2] : (values[values.size()/2-1]+values[values.size()/2])*.5;
    result["p95"] = values[(size_t)std::ceil(values.size()*.95)-1];
    result["p99"] = values[(size_t)std::ceil(values.size()*.99)-1];
    result["min"] = values.front(); result["max"] = values.back();
    return result;
}
LLSD captureResult(bool raw)
{
    LLSD result;
    result["state"] = capture_state;
    result["capture_id"] = capture_id;
    result["sample_page_limit"] = MAX_SAMPLE_PAGE;
    result["camera_steps"] = capture_camera_steps;
    result["camera_replay_restoration"] = replay_restoration;
    result["error"] = capture_error;
    result["requested_frames"] = target_frames;
    result["submitted_frames"] = submitted_frames;
    result["completed_frames"] = (S32)samples.size();
    result["warmup_remaining"] = warmup_frames;
    if (capture_state != "complete" && capture_state != "failed") return result;
    result["metadata"] = capture_metadata;
    result["end_metadata"] = capture_end_metadata;
    for (const char* group : {"gpu_ms", "cpu_ms"})
    {
        std::map<std::string, std::vector<F64>> metrics;
        for (const auto& sample : samples)
            for (const auto& item : llsd::inMap(sample[group])) metrics[item.first];
        for (auto& metric : metrics)
        {
            S32 active_frames = 0;
            for (const auto& sample : samples)
            {
                const LLSD& v = sample[group][metric.first];
                metric.second.push_back(v.asReal());
                if (v.isDefined()) ++active_frames;
            }
            result[group][metric.first] = statistics(metric.second);
            result[group][metric.first]["active_frames"] = active_frames;
        }
    }
    for (const char* name : {"frame_interval_ms", "render_submit_ms"})
    {
        std::vector<F64> values;
        for (const auto& sample : samples) values.push_back(sample[name].asReal());
        result[name] = statistics(values);
    }
    if (raw) { result["samples"] = LLSD::emptyArray(); for (auto& sample : samples) result["samples"].append(sample); }
    return result;
}

LLSD captureSamples(S32 offset, S32 limit, const std::string& id)
{
    LLSD result;
    if ((capture_state != "complete" && capture_state != "failed") || id.empty() || id != capture_id)
    { result["error"] = "Capture is incomplete or has been replaced; fetch its current result first"; return result; }
    if (offset < 0 || offset > (S32)samples.size() || limit < 1 || limit > MAX_SAMPLE_PAGE)
    { result["error"] = "Sample offset or page size is outside supported bounds"; return result; }
    result["capture_id"] = capture_id;
    result["offset"] = offset;
    result["total_samples"] = (S32)samples.size();
    result["samples"] = LLSD::emptyArray();
    const S32 end = llmin(offset + limit, (S32)samples.size());
    for (S32 i = offset; i < end; ++i) result["samples"].append(samples[i]);
    result["next_offset"] = end;
    return result;
}

// Bounds come from the shipped graphics controls, keeping unsupported values out
// of shader quality indices and render-target dimensions.
const std::map<std::string, std::pair<F64,F64>>& writableSettings()
{
    static const std::map<std::string, std::pair<F64,F64>> values = {
#include "llviewerautomation_settings.inc"
    };
    return values;
}
bool environment_saved = false, environment_pending = false;
U32 environment_request = 0;
std::string environment_error;
LLEnvironment::DayInstance::ptr_t original_environment;
LLEnvironment::EnvSelection_t original_environment_selection = LLEnvironment::ENV_LOCAL;

LLSD environmentState()
{
    auto& env = LLEnvironment::instance();
    LLSD result;
    result["pending"] = environment_pending;
    result["error"] = environment_error;
    result["restore_available"] = environment_saved;
    result["selected_environment"] = S32(env.getSelectedEnvironment());
    result["has_local_environment"] = env.hasEnvironment(LLEnvironment::ENV_LOCAL);
    if (auto sky = env.getCurrentSky()) result["sky"] = sky->getSettings();
    if (auto water = env.getCurrentWater()) result["water"] = water->getSettings();
    return result;
}

void restoreEnvironment()
{
    ++environment_request; // Invalidate asset callbacks before restoring the original instance.
    environment_pending = false;
    environment_error.clear();
    if (!environment_saved) return;
    auto& env = LLEnvironment::instance();
    env.restoreLocalEnvironment(original_environment);
    env.setSelectedEnvironment(original_environment_selection, LLEnvironment::TRANSITION_INSTANT, true);
    original_environment.reset();
    environment_saved = false;
}

bool setEnvironmentPreset(const std::string& preset)
{
    if (preset == "restore") { restoreEnvironment(); return true; }
    LLUUID asset;
    if (preset == "midday") asset = LLEnvironment::KNOWN_SKY_MIDDAY;
    else if (preset == "sunrise") asset = LLEnvironment::KNOWN_SKY_SUNRISE;
    else if (preset == "sunset") asset = LLEnvironment::KNOWN_SKY_SUNSET;
    else if (preset == "midnight") asset = LLEnvironment::KNOWN_SKY_MIDNIGHT;
    else if (preset != "shared") return false;
    auto& env = LLEnvironment::instance();
    if (env.getSelectedEnvironment() == LLEnvironment::ENV_EDIT) return false;
    if (!environment_saved)
    {
        original_environment = env.getLocalEnvironment();
        original_environment_selection = env.getSelectedEnvironment();
        environment_saved = true;
    }
    const U32 request = ++environment_request;
    environment_error.clear();
    environment_pending = preset != "shared";
    if (!environment_pending)
    {
        env.clearEnvironment(LLEnvironment::ENV_LOCAL);
        env.setSelectedEnvironment(LLEnvironment::ENV_LOCAL, LLEnvironment::TRANSITION_INSTANT, true);
        gPipeline.mReflectionMapManager.reset();
        return true;
    }
    LLSettingsVOBase::getSettingsAsset(asset,
        [request](LLUUID, LLSettingsBase::ptr_t settings, S32 status, LLExtStat)
        {
            if (request != environment_request || LLApp::isQuitting()) return;
            environment_pending = false;
            if (status || !settings || settings->getSettingsType() != "sky")
            {
                environment_error = "Environment sky asset failed to load";
                return;
            }
            auto& env = LLEnvironment::instance();
            // Detach the saved instance so fixed presets cannot mutate its day cycle or overrides.
            env.clearEnvironment(LLEnvironment::ENV_LOCAL);
            env.setEnvironment(LLEnvironment::ENV_LOCAL, settings);
            env.setSelectedEnvironment(LLEnvironment::ENV_LOCAL, LLEnvironment::TRANSITION_INSTANT, true);
        });
    return true;
}

void restoreSettings()
{
    restoreEnvironment();
    for (const auto& item : llsd::inMap(original_settings))
        if (auto control = gSavedSettings.getControl(item.first)) control->setValue(item.second, false);
    original_settings = LLSD::emptyMap();
}

void bridgeFailure(const std::string& message)
{
    gSavedSettings.setBOOL("MCPBridgeEnabled", false);
    LLSD args;
    args["MESSAGE"] = message;
    LLNotificationsUtil::add("GenericAlertOK", args);
}

void updateBridge()
{
    static LLCachedControl<bool> enabled(gSavedSettings, "MCPBridgeEnabled", false);
    if (bridge_started && bridge.expired())
    {
        bridge_started = false;
        if (active()) failCapture("MCP bridge exited during capture");
        restoreSettings();
        camera_locked = false;
        if (replay_restoration.asString() == "restored_original_locked_pose") replay_restoration = "restored_pose_then_released_after_bridge_loss";
        bridgeFailure("Local MCP stopped unexpectedly. Check the viewer log, then enable it again from Develop (Debug at login).");
    }
    if (!enabled)
    {
        if (bridge_started)
        {
            // Closing the LEAP pipes lets the helper close its listener and
            // remove its session file. Other LEAP plugins are left alone.
            if (active()) failCapture("Local MCP was disabled during capture");
            requests.clear();
            restoreSettings();
            camera_locked = false;
            if (replay_restoration.asString() == "restored_original_locked_pose") replay_restoration = "restored_pose_then_released_after_bridge_loss";
            if (auto running = bridge.lock()) delete running.get();
            bridge.reset();
            bridge_started = false;
        }
        return;
    }
    if (bridge_started) return;

    // This developer bridge uses the checkout's existing private environment.
    // Walk from the executable, so ordinary launches do not depend on the CWD.
    namespace fs = std::filesystem;
    fs::path root(gDirUtilp->getExecutableDir());
    std::error_code error;
    for (int depth = 0; depth < 6 && !root.empty(); ++depth)
    {
        const auto scripts = root / "scripts" / "viewer_mcp";
#if LL_WINDOWS
        const auto python = scripts / ".venv" / "Scripts" / "python.exe";
#else
        const auto python = scripts / ".venv" / "bin" / "python";
#endif
        const auto helper = scripts / "leap_bridge.py";
        if (fs::is_regular_file(python, error) && fs::is_regular_file(helper, error))
        {
            LLProcess::Params params;
            params.desc = "Prism local MCP bridge";
            params.executable = python.string();
            params.args.add(helper.string());
            params.args.add("--session-file");
            params.args.add((root / ".logs" / "viewer-mcp" / "connection.json").string());
            // The helper exits on stdin EOF, including when this viewer quits.
            params.autokill = false;
            if (auto launched = LLLeap::create(params, false))
            {
                bridge = launched->getWeak();
                bridge_started = true;
                return;
            }
            bridgeFailure("Could not start Local MCP. Check the viewer log and run scripts/viewer_mcp/setup.ps1 in the checkout.");
            return;
        }
        auto parent = root.parent_path();
        if (parent == root) break;
        root = parent;
    }
    bridgeFailure("Local MCP needs the developer checkout and its Python environment. Run scripts/viewer_mcp/setup.ps1 in the checkout, then enable Local MCP again.");
}

class AutomationAPI : public LLEventAPI
{
public:
    AutomationAPI() : LLEventAPI("PrismAutomation", "Local rendering test tools; enable Local MCP from Develop (Debug at login)")
    {
        for (const char* op : {"status", "login", "camera_get", "camera_set", "camera_release", "settings_get", "settings_set", "environment_get", "environment_set", "restore", "profile_start", "profile_status", "profile_samples", "profile_cancel", "snapshot", "shaders_reload", "shader_resources", "quit"})
            add(op, "Prism developer automation operation", &AutomationAPI::dispatch);
    }
    void dispatch(const LLSD& request)
    {
        // LEAP dispatch runs inside pipe/event processing. Graphics setters can
        // rebuild shaders and pump events; execute after that callback unwinds.
        if (requests.size() >= 16)
        {
            Response reply(LLSD(), request);
            reply.error("Automation request queue is full");
            return;
        }
        requests.push_back(request);
    }
    void execute(const LLSD& request)
    {
        Response reply(LLSD(), request);
        try { handle(request, reply); }
        catch (const std::exception& error) { reply.error(error.what()); }
    }
    void handle(const LLSD& request, Response& reply)
    {
        const std::string op = request["op"].asString();
        if (op == "status")
        {
            reply["state"] = LLStartUp::getStartupStateString();
            reply["logged_in"] = LLStartUp::getStartupState() == STATE_STARTED;
            reply["disconnected"] = gDisconnected;
            reply["login_fields_populated"] = LLPanelLogin::isCredentialSet();
            reply["camera_locked"] = camera_locked;
            reply["capture_state"] = capture_state;
            reply["gl_debug_checks"] = gDebugGL;
            reply["gl_debug_session"] = gDebugSession;
            reply["mcp_enabled"] = gSavedSettings.getBOOL("MCPBridgeEnabled");
            reply["shader_directory"] = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "shaders");
            reply["viewer"] = LLVersionInfo::instance().getChannelAndVersion();
            return;
        }
        if (op == "login")
        {
            if (LLStartUp::getStartupState() != STATE_LOGIN_WAIT) { reply.error("Login requires STATE_LOGIN_WAIT"); return; }
            LLSD click; click["op"] = "onClickConnect";
            LLEventPumps::instance().obtain("LLPanelLogin").post(click);
            reply["submitted"] = true;
            return;
        }
        if (op == "quit") { LLAppViewer::instance()->requestQuit(); reply["requested"] = true; return; }
        if (op == "profile_status")
        {
            if (active() && captureClock()-capture_started > 180.) failCapture("Capture timed out; viewer may be paused or minimized");
            if (request["include_samples"].asBoolean() && samples.size() > MAX_SAMPLE_PAGE)
            { reply.error("Raw captures use profile_samples pagination; update the MCP client or request sample pages"); return; }
            reply.setResponse(captureResult(request["include_samples"].asBoolean())); return;
        }
        if (op == "profile_samples")
        {
            if (!request["offset"].isInteger() || !request["limit"].isInteger() || !request["capture_id"].isString())
            { reply.error("Sample pages require integer offset/limit and string capture_id"); return; }
            reply.setResponse(captureSamples(request["offset"].asInteger(), request["limit"].asInteger(), request["capture_id"].asString()));
            return;
        }
        if (op == "profile_cancel")
        {
            releaseQueries(); capture_state = "cancelled"; reply["state"] = capture_state; return;
        }
        if (op == "settings_get")
        {
            reply["values"] = settings();
            for (const auto& item : writableSettings())
            {
                reply["writable"][item.first]["min"] = item.second.first;
                reply["writable"][item.first]["max"] = item.second.second;
            }
            return;
        }
        if (op == "environment_get")
        {
            if (LLStartUp::getStartupState() != STATE_STARTED || gDisconnected)
            { reply.error("Environment inspection requires a connected, logged-in viewer"); return; }
            reply.setResponse(environmentState()); return;
        }
        if (active()) { reply.error("Cancel or finish the active capture before changing camera/settings/environment, reloading shaders or taking a snapshot"); return; }
        if (op == "shader_resources")
        {
            if (!gGLManager.mInited) { reply.error("OpenGL is not initialized"); return; }
            LLSD result = LLGLSLShader::getResourceReport();
            result["viewer"] = LLVersionInfo::instance().getChannelAndVersion();
            result["settings"] = settings();
            reply.setResponse(result);
            return;
        }
        if (op == "restore") { restoreSettings(); camera_locked = false; reply["restored"] = true; return; }
        if (op == "settings_set")
        {
            const LLSD& values = request["values"];
            if (!values.isMap() || values.size() > 128) { reply.error("values must be a map of at most 128 settings"); return; }
            for (const auto& item : llsd::inMap(values))
            {
                auto found = writableSettings().find(item.first);
                auto control = gSavedSettings.getControl(item.first);
                const LLSD& value = item.second;
                if (!control || found == writableSettings().end()) { reply.error("Setting is not writable: " + item.first); return; }
                if (control->type() == TYPE_BOOLEAN ? !value.isBoolean() : (!value.isInteger() && !value.isReal()))
                { reply.error("Wrong type for " + item.first); return; }
                F64 n = value.isBoolean() ? (value.asBoolean() ? 1. : 0.) : value.asReal();
                if (!std::isfinite(n) || n < found->second.first || n > found->second.second ||
                    ((control->type() == TYPE_S32 || control->type() == TYPE_U32) && n != std::floor(n)))
                { reply.error("Value outside supported range for " + item.first); return; }
            }
            for (const auto& item : llsd::inMap(values))
            {
                auto control = gSavedSettings.getControl(item.first);
                if (!original_settings.has(item.first)) original_settings[item.first] = control->getValue();
                control->setValue(item.second, false); // Never persist experimental settings.
                reply["values"][item.first] = control->getValue();
            }
            return;
        }
        if (op == "camera_release") { camera_locked = false; reply["released"] = true; return; }
        if (LLStartUp::getStartupState() != STATE_STARTED || gDisconnected || !gAgent.getRegion())
        { reply.error("This operation requires a connected, logged-in viewer"); return; }
        if (op == "environment_set")
        {
            if (!request["preset"].isString() || !setEnvironmentPreset(request["preset"].asString()))
            { reply.error("Use midday, sunrise, sunset, midnight, shared or restore; close environment previews first"); return; }
            reply.setResponse(environmentState()); return;
        }
        if (environment_pending) { reply.error("Wait for environment_get pending=false, or restore the environment first"); return; }
        if (op == "shaders_reload")
        {
            // Same full reload as Develop's Purge Shader Cache, deferred until
            // the LEAP pipe callback has unwound. Never mix it into a capture.
            LLTimer timer;
            auto* shaders = LLViewerShaderMgr::instance();
            shaders->clearShaderCache();
            const bool loaded = shaders->setShaders();
            reply["reloaded"] = loaded;
            reply["elapsed_seconds"] = F64(timer.getElapsedTimeF64());
            reply["shader_directory"] = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "shaders");
            reply["source_version"] = gSavedSettings.getString("RenderShaderCacheVersion");
            if (!loaded) reply.error("Shader reload was skipped or failed; inspect the viewer log for compiler diagnostics");
            return;
        }
        if (op == "camera_get") { reply.setResponse(camera()); return; }
        if (op == "camera_set")
        {
            CameraPose pose; std::string error;
            if (!parseCameraPose(request, pose, error)) { reply.error(error); return; }
            setCameraPose(pose);
            reply.setResponse(camera()); return;
        }
        if (op == "snapshot")
        {
            const std::string path = request["filename"].asString();
            if (path.empty() || path.size() > 1024) { reply.error("A snapshot filename is required"); return; }
            const bool ok = gViewerWindow->saveSnapshot(path, gViewerWindow->getWindowWidthRaw(), gViewerWindow->getWindowHeightRaw(),
                request["show_ui"].asBoolean(), request["show_hud"].asBoolean(), false, false,
                LLSnapshotModel::SNAPSHOT_TYPE_COLOR, LLSnapshotModel::SNAPSHOT_FORMAT_PNG);
            if (!ok) { reply.error("Snapshot failed"); return; }
            reply["filename"] = path; reply["metadata"] = metadata(); return;
        }
        if (op == "profile_start")
        {
            S32 frames = request["frames"].asInteger(), warmup = request["warmup_frames"].asInteger();
            if (!request["frames"].isInteger() || !request["warmup_frames"].isInteger() || frames < 10 || frames > 2000 || warmup < 1 || warmup > 2000)
            { reply.error("frames must be 10-2000; warmup_frames must be 1-2000"); return; }
            if (request.has("shadow_diagnostics") && !request["shadow_diagnostics"].isBoolean())
            { reply.error("shadow_diagnostics must be boolean"); return; }
            std::vector<CameraStep> steps;
            std::string error;
            if (request.has("camera_steps") && !parseCameraSteps(request["camera_steps"], frames, steps, error))
            { reply.error(error); return; }
            if (!gViewerWindow->getWindow()->getVisible() || gViewerWindow->getWindow()->getMinimized())
            { reply.error("Viewer must be visible and not minimized"); return; }
            if (!glQueryCounter) { reply.error("GPU timestamp queries are unavailable"); return; }
            releaseQueries(); samples.clear(); capture_error.clear();
            query_pool.resize(4096); glGenQueries((GLsizei)query_pool.size(), query_pool.data()); free_queries = query_pool;
            target_frames = frames; warmup_frames = warmup; submitted_frames = 0;
            capture_id = LLUUID::generateNewID().asString();
            shadow_event_details = 0; shadow_candidate_details = 0; shadow_benefit_details = 0;
            shadow_diagnostics = !request.has("shadow_diagnostics") || request["shadow_diagnostics"].asBoolean();
            capture_camera_steps = cameraStepsMetadata(steps);
            replay_restoration = steps.empty() ? "not_requested" : "pending";
            camera_steps = std::move(steps); next_camera_step = 0;
            replay_restore_pending = !camera_steps.empty();
            if (replay_restore_pending) replay_original_pose = camera_pose;
            capture_metadata = metadata(); capture_end_metadata = LLSD();
            previous_frame_time = 0; capture_started = captureClock(); capture_state = "warming";
            reply.setResponse(captureResult(false)); return;
        }
        reply.error("Unknown operation");
    }
};
AutomationAPI api;
}

double LLViewerAutomation::captureStarted()
{
    return active() ? capture_started : 0.0;
}

void LLViewerAutomation::recordProjectorFade(float amount, float frame_seconds)
{
    if (!recording_frame || !shadow_diagnostics) return;
    LLSD& input = current_frame.shadows["fade_input"];
    input["increment"] = amount;
    input["policy"] = "elapsed_seconds_once_per_main_frame";
    input["frame_seconds"] = frame_seconds;
}

void LLViewerAutomation::recordShadowEvent(const char* event, int slot)
{
    if (!recording_frame || !shadow_diagnostics) return;
    const char* view = (gCubeSnapshot || LLPipeline::sReflectionRender) ? "auxiliary" : "main";
    LLSD& count = current_frame.shadows["counts"][view][event];
    count = count.asInteger() + 1;
    LLSD& events = current_frame.shadows["events"];
    if (events.size() >= 64 || shadow_event_details >= MAX_SHADOW_DETAILS)
    {
        auto& dropped = current_frame.shadows["dropped_events"];
        dropped = dropped.asInteger() + 1;
        return;
    }
    LLSD item;
    item["view"] = view;
    item["phase"] = main_view_ended ? "post_main_view" : "main_view";
    item["event"] = event;
    item["slot"] = slot;
    if (slot >= 0 && slot < (S32)gPipeline.mProjectorSlots.size())
    {
        if (auto* light = gPipeline.mProjectorSlots[slot].owner.get()) item["owner"] = light->getVObj()->getID();
        item["fade"] = gPipeline.mProjectorSlots[slot].fade;
        item["width"] = (S32)gPipeline.getSpotShadowTarget(slot)->getWidth();
        item["height"] = (S32)gPipeline.getSpotShadowTarget(slot)->getHeight();
    }
    events.append(item);
    ++shadow_event_details;
}

bool LLViewerAutomation::wantsProjectorBenefit()
{
    return recording_frame && shadow_diagnostics && !main_view_ended &&
        !gCubeSnapshot && !LLPipeline::sReflectionRender;
}

bool LLViewerAutomation::beginProjectorBenefit()
{
    if (!wantsProjectorBenefit()) return false;
    auto& queries = current_frame.shadows["benefit_queries"];
    if (queries.asInteger() >= 2048 || shadow_benefit_details >= MAX_SHADOW_DETAILS)
    {
        auto& dropped = current_frame.shadows["dropped_benefit_evidence"];
        dropped = dropped.asInteger() + 1;
        return false;
    }
    queries = queries.asInteger() + 1;
    return true;
}

void LLViewerAutomation::recordProjectorBenefit(const LLSD& evidence)
{
    if (!wantsProjectorBenefit()) return;
    auto& samples = current_frame.shadows["benefit_evidence"];
    for (S32 i = 0; i < samples.size(); ++i)
    {
        auto& sample = samples[i];
        if (sample["id"].asUUID() != evidence["id"].asUUID() ||
            sample["path"].asString() != evidence["path"].asString() ||
            sample["fallback"].asInteger() != evidence["fallback"].asInteger()) continue;
        const S32 count = sample["receiver_count"].asInteger() + 1;
        const bool valid = sample["valid"].asInteger() && evidence["valid"].asInteger();
        // Preserve one actual receiver contribution, not independent maxima of its factors.
        if (evidence["coverage"].asReal()*evidence["attenuation"].asReal() >
            sample["coverage"].asReal()*sample["attenuation"].asReal()) sample = evidence;
        sample["receiver_count"] = count;
        sample["valid"] = valid;
        return;
    }
    if (samples.size() >= 128 || shadow_benefit_details >= MAX_SHADOW_DETAILS)
    {
        auto& dropped = current_frame.shadows["dropped_benefit_evidence"];
        dropped = dropped.asInteger() + 1;
        return;
    }
    LLSD sample = evidence;
    sample["receiver_count"] = 1;
    samples.append(sample);
    ++shadow_benefit_details;
}

void LLViewerAutomation::recordProjectorCandidate(const LLUUID& id, float score, const char* reason, bool nominated)
{
    if (!recording_frame || !shadow_diagnostics) return;
    const char* view = (gCubeSnapshot || LLPipeline::sReflectionRender) ? "auxiliary" : "main";
    LLSD& count = current_frame.shadows["candidate_counts"][view][reason];
    count = count.asInteger() + 1;
    LLSD& candidates = current_frame.shadows["candidates"];
    if (candidates.size() >= 256 || shadow_candidate_details >= MAX_SHADOW_DETAILS)
    {
        auto& dropped = current_frame.shadows["dropped_candidates"];
        dropped = dropped.asInteger() + 1;
        return;
    }
    LLSD item;
    item["id"] = id;
    if (std::isfinite(score)) item["score"] = score;
    else item["score_nonfinite"] = true;
    item["phase"] = main_view_ended ? "post_main_view" : "main_view";
    item["reason"] = reason;
    item["view"] = (gCubeSnapshot || LLPipeline::sReflectionRender) ? "auxiliary" : "main";
    item["nominated_at_visit"] = nominated;
    candidates.append(item);
    ++shadow_candidate_details;
}

void LLViewerAutomation::processRequests()
{
    static bool processing = false;
    if (processing) return;
    processing = true;
    updateBridge();
    std::deque<LLSD> ready;
    ready.swap(requests);
    for (const auto& request : ready) api.execute(request);
    processing = false;
}

void LLViewerAutomation::applyCamera()
{
    if (!camera_locked || gCubeSnapshot) return;
    if (!gAgent.getRegion() || gDisconnected || gAgent.getRegion()->getRegionID() != camera_pose.region)
    {
        camera_locked = false;
        if (active()) failCapture("Region changed or viewer disconnected during capture");
        return;
    }
    auto* cam = LLViewerCamera::getInstance();
    LLVector3 position = gAgent.getPosAgentFromGlobal(camera_pose.position);
    cam->setOriginAndLookAt(position, camera_pose.up, position + camera_pose.forward);
    cam->setViewNoBroadcast(camera_pose.fov);
    cam->resetCameraSmoothing();
}
void LLViewerAutomation::beginCPUFrame()
{
    recording_cpu = active() && capture_state != "draining" && warmup_frames == 0;
    if (!recording_cpu) return;
    cpu_times.clear();
    cpu_frame_start = captureClock();
    cpu_frame_submission = submitted_frames;
    if (replay_restore_pending && (!cameraReplayControllerReady() || !camera_locked || gDisconnected || !gAgent.getRegion() ||
        gAgent.getRegion()->getRegionID() != replay_original_pose.region))
    { failCapture("Camera replay lost its camera controller, lock or region"); return; }
    applyCameraStep();
}
void LLViewerAutomation::endCPUFrame()
{
    if (!recording_cpu) return;
    // A queued render is not collectible until its own main-loop CPU work finishes.
    if (submitted_frames == cpu_frame_submission + 1 && !pending.empty() &&
        pending.back().index == cpu_frame_submission)
    {
        cpu_times["frame"] = (captureClock() - cpu_frame_start) * 1000.;
        pending.back().cpu_times = std::move(cpu_times);
        pending.back().cpu_complete = true;
    }
    recording_cpu = false;
}
LLViewerAutomation::CPUScope::CPUScope(const char* name)
{
    if (!recording_cpu || !name) return;
    mElapsed = &cpu_times[name];
    mStart = captureClock();
}
LLViewerAutomation::CPUScope::~CPUScope()
{
    if (mElapsed && recording_cpu) *mElapsed += (captureClock() - mStart) * 1000.;
}
void LLViewerAutomation::beginFrame()
{
    if (!active()) return;
    if (replay_restore_pending && !cameraReplayControllerReady())
    { failCapture("Camera controller changed during replay"); return; }
    if (gDisconnected || !gViewerWindow->getWindow()->getVisible() || gViewerWindow->getWindow()->getMinimized())
    { failCapture("Viewer disconnected, hidden or minimized"); return; }
    if (!gAgent.getRegion() || gAgent.getRegion()->getRegionID() != capture_metadata["camera"]["region_id"].asUUID())
    { failCapture("Region changed during capture"); return; }
    if (captureClock()-capture_started > 180.) { failCapture("Capture exceeded 180 seconds"); return; }
    if (capture_metadata["width"].asInteger() != gViewerWindow->getWindowWidthRaw() || capture_metadata["height"].asInteger() != gViewerWindow->getWindowHeightRaw())
    { failCapture("Window resized during capture"); return; }
    collect();
    if (!active()) return;
    const F64 now = captureClock();
    const F64 interval = previous_frame_time ? (now-previous_frame_time)*1000. : 0.;
    previous_frame_time = now;
    if (capture_state == "draining") return;
    if (warmup_frames > 0) { --warmup_frames; return; }
    if (free_queries.size() < 256) { failCapture("GPU query backlog exceeded bounded capacity"); return; }
    capture_state = "capturing"; recording_frame = true; main_view_ended = false;
    current_frame = Frame(); current_frame.interval = interval; submission_start = now; query_overflow = false;
    current_frame.index = submitted_frames;
    current_frame.elapsed = (now - capture_started) * 1000.;
    if (replay_restore_pending)
    {
        current_frame.camera = camera();
        current_frame.camera_step = (S32)next_camera_step - 1;
    }
    current_frame.completion = free_queries.back(); free_queries.pop_back();
    if (shadow_diagnostics)
    {
        current_frame.shadows["events"] = LLSD::emptyArray();
        current_frame.shadows["candidates"] = LLSD::emptyArray();
    }
    Query query; query.name = "frame";
    query.start = free_queries.back(); free_queries.pop_back();
    query.end = free_queries.back(); free_queries.pop_back();
    glQueryCounter(query.start, GL_TIMESTAMP); current_frame.queries.push_back(query);
}
void LLViewerAutomation::endMainView()
{
    if (!recording_frame || main_view_ended) return;
    glQueryCounter(current_frame.queries.front().end, GL_TIMESTAMP);
    if (shadow_diagnostics) current_frame.shadows["end_of_render"] = gPipeline.getProjectorShadowDiagnostics();
    current_frame.submit = (captureClock()-submission_start)*1000.;
    main_view_ended = true;
}
void LLViewerAutomation::endFrame()
{
    if (!recording_frame) return;
    endMainView();
    if (query_overflow) { failCapture("Too many GPU scopes in one frame"); return; }
    if (shadow_diagnostics) current_frame.shadows["end_of_views"] = gPipeline.getProjectorShadowDiagnostics();
    // The main-view timestamp cannot fence queries submitted by later probe views.
    glQueryCounter(current_frame.completion, GL_TIMESTAMP);
    recording_frame = false; pending.push_back(std::move(current_frame));
    if (++submitted_frames == target_frames) capture_state = "draining";
}
LLViewerAutomation::GPUScope::GPUScope(const char* name)
{
    if (!recording_frame || !name) return;
    if (free_queries.size() < 2) { query_overflow = true; return; }
    Query query; query.name = main_view_ended ? std::string("post_main_view.") + name : name;
    query.start = free_queries.back(); free_queries.pop_back();
    query.end = free_queries.back(); free_queries.pop_back();
    mEnd = query.end; glQueryCounter(query.start, GL_TIMESTAMP); current_frame.queries.push_back(query);
}
LLViewerAutomation::GPUScope::~GPUScope()
{
    if (mEnd && recording_frame) glQueryCounter(mEnd, GL_TIMESTAMP);
}
void LLViewerAutomation::cleanup()
{
    releaseQueries(); restoreEnvironment(); camera_locked = false;
}
