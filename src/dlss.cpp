#include "dlss.h"
#include <d3d11.h>
#include "include/nvsdk_ngx_helpers_d3d.h"
#include <cstdlib>
#include <filesystem>

namespace prism {
namespace {
// NGX asks a custom engine for a GUID of its own, made once for this viewer.
constexpr const char* project_id="6b1f0c2e-58d4-4a7b-9e3f-2d8c41a7b905";
std::wstring data_directory() {
    wchar_t* local=nullptr;std::size_t size=0;
    std::filesystem::path directory=std::filesystem::temp_directory_path();
    if(_wdupenv_s(&local,&size,L"LOCALAPPDATA")==0 && local) {directory=std::filesystem::path(local)/L"Prism";std::free(local);}
    std::error_code ignored;std::filesystem::create_directories(directory,ignored);
    return directory.wstring();
}
// The quality mode nearest the share of the window the scene is drawn at: it picks NVIDIA's model for that ratio.
NVSDK_NGX_PerfQuality_Value quality(unsigned render,unsigned output) {
    const float scale=float(render)/float(output);
    return scale>.99f ? NVSDK_NGX_PerfQuality_Value_DLAA : scale>.62f ? NVSDK_NGX_PerfQuality_Value_MaxQuality :
        scale>.54f ? NVSDK_NGX_PerfQuality_Value_Balanced : NVSDK_NGX_PerfQuality_Value_MaxPerf;
}
const char* quality_name(NVSDK_NGX_PerfQuality_Value value) {
    switch(value) {
    case NVSDK_NGX_PerfQuality_Value_DLAA: return "DLAA";
    case NVSDK_NGX_PerfQuality_Value_MaxQuality: return "Quality";
    case NVSDK_NGX_PerfQuality_Value_Balanced: return "Balanced";
    default: return "Performance";
    }
}
}

struct Dlss::State {
    ID3D12Device* device=nullptr;
    NVSDK_NGX_Parameter* parameters=nullptr;
    NVSDK_NGX_Handle* feature=nullptr;
    unsigned render_width=0,render_height=0,width=0,height=0;
    NVSDK_NGX_PerfQuality_Value mode=NVSDK_NGX_PerfQuality_Value_DLAA;
};

std::unique_ptr<Dlss> Dlss::load(ID3D12Device* device,std::string& why) {
    const auto directory=data_directory();
    auto result=NVSDK_NGX_D3D12_Init_with_ProjectID(project_id,NVSDK_NGX_ENGINE_TYPE_CUSTOM,"1.0",directory.c_str(),device);
    if(NVSDK_NGX_FAILED(result)) {why="NGX refused to start ("+std::to_string(unsigned(result))+"): not an NVIDIA RTX GPU, or the driver is too old";return nullptr;}
    NVSDK_NGX_Parameter* parameters=nullptr;
    result=NVSDK_NGX_D3D12_GetCapabilityParameters(&parameters);
    int available=0,old_driver=0;
    if(NVSDK_NGX_SUCCEED(result) && parameters) {
        NVSDK_NGX_Parameter_GetI(parameters,NVSDK_NGX_Parameter_SuperSampling_Available,&available);
        NVSDK_NGX_Parameter_GetI(parameters,NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,&old_driver);
    }
    if(!available) {
        why=old_driver ? "the driver is too old for DLSS" : "DLSS is not available on this GPU, or nvngx_dlss.dll is not beside prism.exe";
        if(parameters)NVSDK_NGX_D3D12_DestroyParameters(parameters);
        NVSDK_NGX_D3D12_Shutdown1(device);
        return nullptr;
    }
    std::unique_ptr<Dlss> dlss(new Dlss);
    dlss->state_=std::make_unique<State>();
    dlss->state_->device=device;dlss->state_->parameters=parameters;
    return dlss;
}

Dlss::~Dlss() {close(true);}

void Dlss::close(bool shutdown) {
    auto& s=*state_;
    if(!s.device)return;
    release_feature();
    if(s.parameters)NVSDK_NGX_D3D12_DestroyParameters(s.parameters);
    s.parameters=nullptr;
    if(shutdown)NVSDK_NGX_D3D12_Shutdown1(s.device);
    s.device=nullptr;
}

void Dlss::release_feature() {
    if(state_->feature)NVSDK_NGX_D3D12_ReleaseFeature(state_->feature);
    state_->feature=nullptr;
}

bool Dlss::evaluate(const Inputs& in) {
    auto& s=*state_;
    if(s.feature && (s.render_width!=in.render_width || s.render_height!=in.render_height || s.width!=in.width || s.height!=in.height))return false;
    if(!s.feature) {
        s.render_width=in.render_width;s.render_height=in.render_height;s.width=in.width;s.height=in.height;
        s.mode=quality(in.render_width,in.width);
        NVSDK_NGX_DLSS_Create_Params create{};
        create.Feature.InWidth=in.render_width;create.Feature.InHeight=in.render_height;
        create.Feature.InTargetWidth=in.width;create.Feature.InTargetHeight=in.height;create.Feature.InPerfQualityValue=s.mode;
        // HDR colour before exposure, motion at the scene's size without the jitter, depth 0 near.
        create.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_IsHDR|NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
        if(NVSDK_NGX_FAILED(NGX_D3D12_CREATE_DLSS_EXT(in.commands,1,1,&s.feature,s.parameters,&create))) {s.feature=nullptr;return false;}
    }
    NVSDK_NGX_D3D12_DLSS_Eval_Params eval{};
    eval.Feature.pInColor=in.color;eval.Feature.pInOutput=in.output;
    eval.pInDepth=in.depth;eval.pInMotionVectors=in.motion;eval.pInBiasCurrentColorMask=in.bias;eval.pInExposureTexture=in.exposure;
    // The projection was moved by the jitter, so each pixel saw the point at its centre less it (Renderer::draw).
    eval.InJitterOffsetX=in.jitter.x;eval.InJitterOffsetY=in.jitter.y;
    eval.InRenderSubrectDimensions={in.render_width,in.render_height};
    eval.InReset=in.reset ? 1 : 0;
    eval.InMVScaleX=float(in.render_width);eval.InMVScaleY=float(in.render_height); // UV to the scene's pixels
    eval.InPreExposure=1;eval.InExposureScale=1;
    eval.InFrameTimeDeltaInMsec=in.interval_ms;
    return NVSDK_NGX_SUCCEED(NGX_D3D12_EVALUATE_DLSS_EXT(in.commands,s.feature,s.parameters,&eval));
}

std::string Dlss::describe() const {
    const auto& s=*state_;
    return std::string(quality_name(s.mode))+", "+std::to_string(s.render_width)+"x"+std::to_string(s.render_height)+" to "+std::to_string(s.width)+"x"+std::to_string(s.height);
}
}
