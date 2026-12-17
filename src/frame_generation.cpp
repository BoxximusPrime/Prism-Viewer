#include "frame_generation.h"
#include "api/include/ffx_api.h"
#include "api/include/dx12/ffx_api_dx12.h"
#include "framegeneration/include/ffx_framegeneration.h"
#include "framegeneration/include/dx12/ffx_api_framegeneration_dx12.h"
#include <filesystem>
#include <iostream>
#include <utility>

namespace prism {
struct FrameGeneration::Functions {
    PfnFfxCreateContext create;PfnFfxDestroyContext destroy;PfnFfxConfigure configure;PfnFfxQuery query;PfnFfxDispatch dispatch;
};

std::unique_ptr<FrameGeneration> FrameGeneration::load() {
    // By its full path beside the executable, never from the search path. It loads the frame generation library from
    // the same folder. Never unloaded: AMD's swap chain and the resources it hands out live in its code.
    std::wstring path(MAX_PATH,L'\0');
    const auto length=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
    if(!length || length>=path.size())return nullptr;
    path.resize(length);
    const auto loader=std::filesystem::path(path).parent_path()/L"amd_fidelityfx_loader_dx12.dll";
    if(!std::filesystem::exists(loader) || !std::filesystem::exists(loader.parent_path()/L"amd_fidelityfx_framegeneration_dx12.dll"))return nullptr;
    const HMODULE module=LoadLibraryExW(loader.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!module)return nullptr;
    Functions functions{reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(module,"ffxCreateContext")),
        reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(module,"ffxDestroyContext")),reinterpret_cast<PfnFfxConfigure>(GetProcAddress(module,"ffxConfigure")),
        reinterpret_cast<PfnFfxQuery>(GetProcAddress(module,"ffxQuery")),reinterpret_cast<PfnFfxDispatch>(GetProcAddress(module,"ffxDispatch"))};
    if(!functions.create || !functions.destroy || !functions.configure || !functions.query || !functions.dispatch)return nullptr;
    std::unique_ptr<FrameGeneration> result(new FrameGeneration);
    result->module_=module;result->functions_=std::make_unique<Functions>(functions);
    return result;
}

FrameGeneration::~FrameGeneration() {
    if(generation_)functions_->destroy(&generation_,nullptr);
    if(swapchain_context_)functions_->destroy(&swapchain_context_,nullptr);
}

Microsoft::WRL::ComPtr<IDXGISwapChain4> FrameGeneration::create_swapchain(HWND window,const DXGI_SWAP_CHAIN_DESC1& desc,IDXGIFactory* factory,ID3D12CommandQueue* queue) {
    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 version{};
    version.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;version.version=FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
    auto copy=desc;
    IDXGISwapChain4* swapchain=nullptr;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 create{};
    create.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;create.header.pNext=&version.header;
    create.swapchain=&swapchain;create.hwnd=window;create.desc=&copy;create.fullscreenDesc=nullptr;create.dxgiFactory=factory;create.gameQueue=queue;
    const auto code=functions_->create(&swapchain_context_,&create.header,nullptr);
    if(code!=FFX_API_RETURN_OK || !swapchain) {
        std::cout << "Frame generation: AMD's swap chain was refused (" << code << ")" << std::endl;
        if(swapchain)swapchain->Release();
        if(swapchain_context_)functions_->destroy(&swapchain_context_,nullptr);
        swapchain_context_=nullptr;return {};
    }
    Microsoft::WRL::ComPtr<IDXGISwapChain4> result;result.Attach(swapchain);
    return result;
}

bool FrameGeneration::create_context(ID3D12Device* device,unsigned width,unsigned height,bool hdr) {
    if(!swapchain_context_)return false;
    ffxCreateBackendDX12Desc backend{};
    backend.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;backend.device=device;
    ffxCreateContextDescFrameGenerationVersion version{};
    version.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;version.header.pNext=&backend.header;version.version=FFX_FRAMEGENERATION_VERSION;
    // Plain depth (0 near, 1 far, a far plane), motion without the jitter, and an 8-bit sRGB back buffer or an scRGB one.
    ffxCreateContextDescFrameGeneration create{};
    create.header.type=FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;create.header.pNext=&version.header;
    create.flags=hdr ? FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE : 0u;create.displaySize={width,height};create.maxRenderSize={width,height};
    create.backBufferFormat=hdr ? FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT : FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    const auto code=functions_->create(&generation_,&create.header,nullptr);
    if(code!=FFX_API_RETURN_OK) {
        std::cout << "Frame generation: the generation context was refused (" << code << ")" << std::endl;
        generation_=nullptr;return false;
    }
    width_=width;height_=height;frame_id_=0;hdr_=hdr;
    return true;
}

void FrameGeneration::destroy_context(IDXGISwapChain* swapchain) {
    if(!generation_)return;
    // Turning it off waits for the generated frames and interface composition still on the GPU.
    ffxConfigureDescFrameGeneration off{};
    off.header.type=FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;off.swapChain=swapchain;off.frameGenerationEnabled=false;
    functions_->configure(&generation_,&off.header);
    functions_->destroy(&generation_,nullptr);generation_=nullptr;
}

void FrameGeneration::destroy(IDXGISwapChain* swapchain) {
    destroy_context(swapchain);
    if(swapchain_context_) {functions_->destroy(&swapchain_context_,nullptr);swapchain_context_=nullptr;}
}

void FrameGeneration::frame(IDXGISwapChain* swapchain,const Inputs* inputs,bool debug_view) {
    if(!generation_)return;
    // The same number for the configuration and the preparation, one more each frame: any other step starts over.
    const auto id=++frame_id_;
    ffxConfigureDescFrameGeneration config{};
    config.header.type=FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    config.swapChain=swapchain;
    // Called from Present to record the generated frame, on the queue the frame was drawn on.
    config.frameGenerationCallback=[](ffxDispatchDescFrameGeneration* params,void* user) -> ffxReturnCode_t {
        auto* self=static_cast<FrameGeneration*>(user);
        return self->functions_->dispatch(&self->generation_,&params->header);
    };
    config.frameGenerationCallbackUserContext=this;
    config.frameGenerationEnabled=inputs!=nullptr;
    config.allowAsyncWorkloads=false;
    if(inputs) {
        // Where it differs from the back buffer is the interface, kept from being warped.
        config.HUDLessColor=ffxApiGetResourceDX12(inputs->hudless,FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
        config.HUDLessColor.description.format=hdr_ ? FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT : FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    }
    config.flags=debug_view ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_VIEW : 0u;
    config.generationRect={0,0,std::int32_t(width_),std::int32_t(height_)};
    config.frameID=id;
    if(const auto code=functions_->configure(&generation_,&config.header);code!=FFX_API_RETURN_OK) {
        static bool told=false;
        if(!std::exchange(told,true))std::cout << "Frame generation: configuration refused (" << code << ")" << std::endl;
        return;
    }
    if(!inputs)return;
    ffxDispatchDescFrameGenerationPrepareV2 prepare{};
    prepare.header.type=FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    prepare.frameID=id;prepare.flags=config.flags;prepare.commandList=inputs->commands;
    prepare.renderSize={inputs->render_width,inputs->render_height};
    prepare.jitterOffset={inputs->jitter.x,inputs->jitter.y};
    // The motion is in the scene's UV; AMD's is in its pixels.
    prepare.motionVectorScale={float(inputs->render_width),float(inputs->render_height)};
    prepare.frameTimeDelta=inputs->interval_ms;prepare.reset=inputs->reset;
    prepare.cameraNear=inputs->near_plane;prepare.cameraFar=inputs->far_plane;prepare.cameraFovAngleVertical=inputs->fov_y;
    prepare.viewSpaceToMetersFactor=1;
    prepare.depth=ffxApiGetResourceDX12(inputs->depth,FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    prepare.motionVectors=ffxApiGetResourceDX12(inputs->motion,FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    const auto put=[](float* out,const DirectX::XMFLOAT3& v) {out[0]=v.x;out[1]=v.y;out[2]=v.z;};
    put(prepare.cameraPosition,inputs->position);put(prepare.cameraUp,inputs->up);put(prepare.cameraRight,inputs->right);put(prepare.cameraForward,inputs->forward);
    if(const auto code=functions_->dispatch(&generation_,&prepare.header);code!=FFX_API_RETURN_OK) {
        static bool told=false;
        if(!std::exchange(told,true))std::cout << "Frame generation: preparation refused (" << code << ")" << std::endl;
    }
}

std::string FrameGeneration::describe() const {
    const auto version=[&](void* context) -> std::string {
        if(!context)return "none";
        ffxQueryGetProviderVersion query{};
        query.header.type=FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        return functions_->query(&context,&query.header)==FFX_API_RETURN_OK && query.versionName ? query.versionName : "unknown";
    };
    return "frame generation "+version(generation_)+", swap chain "+version(swapchain_context_);
}
}
