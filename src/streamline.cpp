#include "streamline.h"
#include "runtime_paths.h"
#include "sl.h"
#include "sl_consts.h"
#include "sl_dlss_g.h"
#include "sl_reflex.h"
#include "sl_pcl.h"
#include "sl_security.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <mutex>

using namespace DirectX;
namespace prism {
namespace {
constexpr const char* project_id="6b1f0c2e-58d4-4a7b-9e3f-2d8c41a7b905"; // the viewer's own, as for NGX (dlss.cpp)
void log_message(sl::LogType type,const char* message) {
    if(type==sl::LogType::eInfo || !message)return;
    std::cout << "Streamline: " << message;
    if(!*message || message[std::strlen(message)-1]!='\n')std::cout << '\n';
    std::cout.flush();
}
sl::float4x4 matrix(const XMMATRIX& m) {
    XMFLOAT4X4 f;XMStoreFloat4x4(&f,m);
    sl::float4x4 r;
    for(unsigned i=0;i<4;++i)r[i]=sl::float4(f.m[i][0],f.m[i][1],f.m[i][2],f.m[i][3]);
    return r;
}
}

struct Streamline::State {
    HMODULE module=nullptr;
    PFun_slInit* init{};PFun_slShutdown* shutdown{};PFun_slIsFeatureSupported* supported{};PFun_slSetFeatureLoaded* set_loaded{};
    PFun_slSetTagForFrame* tag{};PFun_slSetConstants* constants{};PFun_slUpgradeInterface* upgrade{};PFun_slGetFeatureFunction* function{};
    PFun_slGetNewFrameToken* token{};PFun_slSetD3DDevice* set_device{};PFun_slGetNativeInterface* native{};
    PFun_slDLSSGSetOptions* generation_options{};PFun_slDLSSGGetState* generation_state{};
    PFun_slReflexSleep* sleep{};PFun_slReflexSetOptions* reflex_options{};PFun_slPCLSetMarker* pcl_marker{};
    ID3D12Device* proxy_device=nullptr;
    bool generation=false,reflex=false,pcl=false,low_latency=false,generating=false;
    unsigned frames=0,frames_max=1;
    std::atomic<sl::FrameToken*> frame{nullptr};
    mutable std::mutex status_mutex;std::string status;
};

std::unique_ptr<Streamline> Streamline::load(std::string& why) {
    const auto interposer=executable_directory()/L"sl.interposer.dll";
    if(!std::filesystem::exists(interposer)) {why="sl.interposer.dll is not beside prism.exe";return nullptr;}
    // Only NVIDIA's signed library: it loads the plugins beside it.
    if(!sl::security::verifyEmbeddedSignature(interposer.c_str())) {why="sl.interposer.dll is not signed by NVIDIA";return nullptr;}
    const HMODULE module=LoadLibraryExW(interposer.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!module) {why="sl.interposer.dll did not load";return nullptr;}
    std::unique_ptr<Streamline> result(new Streamline);
    result->state_=std::make_unique<State>();
    auto& s=*result->state_;
    s.module=module;
    const auto get=[&](auto& target,const char* name) {target=reinterpret_cast<std::remove_reference_t<decltype(target)>>(GetProcAddress(module,name));return target!=nullptr;};
    if(!(get(s.init,"slInit") && get(s.shutdown,"slShutdown") && get(s.supported,"slIsFeatureSupported") && get(s.set_loaded,"slSetFeatureLoaded") &&
         get(s.tag,"slSetTagForFrame") && get(s.constants,"slSetConstants") && get(s.upgrade,"slUpgradeInterface") &&
         get(s.function,"slGetFeatureFunction") && get(s.token,"slGetNewFrameToken") && get(s.set_device,"slSetD3DDevice") && get(s.native,"slGetNativeInterface"))) {
        why="sl.interposer.dll lacks the functions this viewer calls";s.init=nullptr;return nullptr;
    }
    static const sl::Feature features[]{sl::kFeatureDLSS_G,sl::kFeatureReflex,sl::kFeaturePCL};
    static const std::wstring plugins=executable_directory().wstring(),logs=log_directory().wstring();
    static const wchar_t* plugin_paths[]{plugins.c_str()};
    sl::Preferences preferences{};
    preferences.logLevel=sl::LogLevel::eDefault;preferences.logMessageCallback=&log_message;
    preferences.pathsToPlugins=plugin_paths;preferences.numPathsToPlugins=1;preferences.pathToLogsAndData=logs.c_str();
    // The viewer's own device, factory and swap chain; the versions shipped beside it, never newer ones fetched at run time.
    preferences.flags=sl::PreferenceFlags::eDisableCLStateTracking|sl::PreferenceFlags::eUseManualHooking|sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    preferences.featuresToLoad=features;preferences.numFeaturesToLoad=uint32_t(std::size(features));
    preferences.engine=sl::EngineType::eCustom;preferences.engineVersion="1.0";preferences.projectId=project_id;
    preferences.renderAPI=sl::RenderAPI::eD3D12;
    const auto initialised=s.init(preferences,sl::kSDKVersion);
    if(initialised!=sl::Result::eOk) {why="slInit refused ("+std::to_string(int(initialised))+")";s.init=nullptr;return nullptr;}
    return result;
}

Streamline::~Streamline() {
    if(!state_)return;
    if(state_->proxy_device)state_->proxy_device->Release();
    if(state_->init)state_->shutdown();
    // The module stays: the swap chain proxies released with the renderer's live in its code.
}

bool Streamline::set_device(ID3D12Device* device,const LUID& adapter,std::string& why) {
    auto& s=*state_;
    if(s.set_device(device)!=sl::Result::eOk) {why="slSetD3DDevice refused";return false;}
    ID3D12Device* proxy=device;proxy->AddRef();
    if(s.upgrade(reinterpret_cast<void**>(&proxy))==sl::Result::eOk)s.proxy_device=proxy;
    else proxy->Release();
    sl::AdapterInfo info{};
    info.deviceLUID=reinterpret_cast<uint8_t*>(const_cast<LUID*>(&adapter));info.deviceLUIDSizeInBytes=sizeof(LUID);
    const auto feature=[&](sl::Feature f,const char* name,void* target) {
        void* function=nullptr;
        if(s.function(f,name,function)!=sl::Result::eOk || !function)return false;
        std::memcpy(target,&function,sizeof(function));return true;
    };
    s.reflex=s.supported(sl::kFeatureReflex,info)==sl::Result::eOk && feature(sl::kFeatureReflex,"slReflexSleep",&s.sleep) &&
        feature(sl::kFeatureReflex,"slReflexSetOptions",&s.reflex_options);
    s.pcl=s.supported(sl::kFeaturePCL,info)==sl::Result::eOk && feature(sl::kFeaturePCL,"slPCLSetMarker",&s.pcl_marker);
    const auto generation=s.supported(sl::kFeatureDLSS_G,info);
    s.generation=generation==sl::Result::eOk && s.reflex && s.pcl && feature(sl::kFeatureDLSS_G,"slDLSSGSetOptions",&s.generation_options) &&
        feature(sl::kFeatureDLSS_G,"slDLSSGGetState",&s.generation_state);
    if(s.reflex) {sl::ReflexOptions options{};options.mode=sl::ReflexMode::eOff;s.reflex_options(options);}
    if(s.generation) {
        sl::DLSSGState state{};sl::DLSSGOptions options{};
        if(s.generation_state(sl::ViewportHandle(0),state,&options)==sl::Result::eOk)s.frames_max=(std::max)(1u,state.numFramesToGenerateMax);
        // Loaded only while its swap chain is (set_generation_loaded).
        s.set_loaded(sl::kFeatureDLSS_G,false);
    } else why=generation!=sl::Result::eOk ? "DLSS frame generation is not supported here ("+std::to_string(int(generation))+"): it needs an RTX 40 or 50 GPU, a recent driver and hardware GPU scheduling" :
        "Reflex or its latency markers are unavailable";
    return s.generation;
}

ID3D12Device* Streamline::queue_device() const {return state_->proxy_device;}

IUnknown* Streamline::native(IUnknown* proxy) const {
    void* base=nullptr;
    return state_->native(proxy,&base)==sl::Result::eOk ? static_cast<IUnknown*>(base) : nullptr;
}

Microsoft::WRL::ComPtr<IDXGISwapChain4> Streamline::create_swapchain(IDXGIFactory2* factory,ID3D12CommandQueue* queue,HWND window,const DXGI_SWAP_CHAIN_DESC1& desc) {
    auto& s=*state_;
    IDXGIFactory2* proxy=factory;proxy->AddRef();
    if(s.upgrade(reinterpret_cast<void**>(&proxy))!=sl::Result::eOk) {proxy->Release();return nullptr;}
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swap;Microsoft::WRL::ComPtr<IDXGISwapChain4> result;
    const HRESULT made=proxy->CreateSwapChainForHwnd(queue,window,&desc,nullptr,nullptr,&swap);
    proxy->Release();
    if(FAILED(made) || FAILED(swap.As(&result)))return nullptr;
    return result;
}

void Streamline::set_generation_loaded(bool loaded) {
    auto& s=*state_;
    if(!s.generation)return;
    s.set_loaded(sl::kFeatureDLSS_G,loaded);
    s.generating=false;
}

unsigned Streamline::frames_max() const {return state_->frames_max;}

void Streamline::begin_frame() {
    auto& s=*state_;
    if(!s.pcl)return;
    sl::FrameToken* token=nullptr;
    if(s.token(token,nullptr)!=sl::Result::eOk || !token)return;
    s.frame=token;
    if(s.reflex)s.sleep(*token);
    s.pcl_marker(sl::PCLMarker::eSimulationStart,*token);
}

void Streamline::marker(Marker marker) {
    auto& s=*state_;
    if(!s.pcl)return;
    auto* token=s.frame.load();
    if(!token) {
        // A frame the loop did not begin (the loading screen): a token of its own.
        if(s.token(token,nullptr)!=sl::Result::eOk || !token)return;
        s.frame=token;
    }
    static constexpr sl::PCLMarker markers[]{sl::PCLMarker::eSimulationEnd,sl::PCLMarker::eRenderSubmitStart,sl::PCLMarker::eRenderSubmitEnd,
        sl::PCLMarker::ePresentStart,sl::PCLMarker::ePresentEnd};
    s.pcl_marker(markers[unsigned(marker)],*token);
    if(marker==Marker::present_end)s.frame=nullptr;
}

void Streamline::generate(const Frame* frame,unsigned frames) {
    auto& s=*state_;
    if(!s.generation)return;
    auto* token=s.frame.load();
    if(!token) {if(s.token(token,nullptr)!=sl::Result::eOk || !token)return;s.frame=token;}
    const sl::ViewportHandle viewport(0);
    sl::DLSSGOptions options{};
    options.flags=sl::DLSSGFlags::eRetainResourcesWhenOff;
    if(frame) {
        const auto clip=XMLoadFloat4x4(&frame->view_to_clip),to_previous=XMLoadFloat4x4(&frame->clip_to_previous_clip);
        sl::Constants c{};
        c.cameraViewToClip=matrix(clip);c.clipToCameraView=matrix(XMMatrixInverse(nullptr,clip));c.clipToLensClip=matrix(XMMatrixIdentity());
        c.clipToPrevClip=matrix(to_previous);c.prevClipToClip=matrix(XMMatrixInverse(nullptr,to_previous));
        c.jitterOffset={frame->jitter.x,frame->jitter.y};c.mvecScale={1,1}; // motion in the scene's UV
        c.cameraPinholeOffset={0,0};
        c.cameraPos={frame->position.x,frame->position.y,frame->position.z};c.cameraUp={frame->up.x,frame->up.y,frame->up.z};
        c.cameraRight={frame->right.x,frame->right.y,frame->right.z};c.cameraFwd={frame->forward.x,frame->forward.y,frame->forward.z};
        c.cameraNear=frame->near_plane;c.cameraFar=frame->far_plane;c.cameraFOV=frame->fov_y;
        c.cameraAspectRatio=float(frame->render_width)/float(frame->render_height);
        c.depthInverted=sl::Boolean::eFalse;c.cameraMotionIncluded=sl::Boolean::eTrue;c.motionVectors3D=sl::Boolean::eFalse;
        c.reset=frame->reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
        c.orthographicProjection=sl::Boolean::eFalse;c.motionVectorsDilated=sl::Boolean::eFalse;c.motionVectorsJittered=sl::Boolean::eFalse;
        s.constants(c,*token,viewport);
        // Copied by Streamline into its own now: the next frame writes them again before this one is shown.
        constexpr uint32_t shader_resource=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        sl::Resource motion(sl::ResourceType::eTex2d,frame->motion,shader_resource),depth(sl::ResourceType::eTex2d,frame->depth,shader_resource),
            hudless(sl::ResourceType::eTex2d,frame->hudless,shader_resource);
        const sl::Extent scene{0,0,frame->render_width,frame->render_height},window{0,0,frame->width,frame->height};
        const sl::ResourceTag tags[]{sl::ResourceTag(&motion,sl::kBufferTypeMotionVectors,sl::ResourceLifecycle::eOnlyValidNow,&scene),
            sl::ResourceTag(&depth,sl::kBufferTypeDepth,sl::ResourceLifecycle::eOnlyValidNow,&scene),
            sl::ResourceTag(&hudless,sl::kBufferTypeHUDLessColor,sl::ResourceLifecycle::eOnlyValidNow,&window)};
        s.tag(*token,viewport,tags,uint32_t(std::size(tags)),reinterpret_cast<sl::CommandBuffer*>(frame->commands));
        options.mode=sl::DLSSGMode::eOn;
        options.numFramesToGenerate=frames<1 ? 1 : frames>s.frames_max ? s.frames_max : frames;
    } else options.mode=sl::DLSSGMode::eOff;
    s.generation_options(viewport,options);
    s.generating=frame!=nullptr;
    sl::DLSSGState state{};
    if(s.generation_state(viewport,state,nullptr)==sl::Result::eOk) {
        // Logged when it changes: whether it runs, and how many frames reach the window per drawn one.
        std::string status=state.status==sl::DLSSGStatus::eOk ? "running" : "status "+std::to_string(unsigned(state.status));
        if(s.generating)status+=", "+std::to_string(state.numFramesActuallyPresented)+" presented per drawn";
        std::scoped_lock lock(s.status_mutex);
        if(status!=s.status)std::cout << "Frame generation: NVIDIA DLSS " << status << std::endl;
        s.status=std::move(status);
    }
}

void Streamline::set_low_latency(bool on) {
    auto& s=*state_;
    if(!s.reflex || on==s.low_latency)return;
    sl::ReflexOptions options{};options.mode=on ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
    if(s.reflex_options(options)==sl::Result::eOk)s.low_latency=on;
}

std::string Streamline::describe() const {std::scoped_lock lock(state_->status_mutex);return state_->status;}
}
