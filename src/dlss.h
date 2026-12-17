#pragma once
// NVIDIA DLSS super resolution (doc/dlss.md): in place of temporal antialiasing's resolve, the scene brought up to the
// window's size by NVIDIA's network, from its jittered colour, depth and motion. NVIDIA's runtime (nvngx_dlss.dll) is
// loaded through the driver from beside the executable; without it, or on a GPU without DLSS, the viewer keeps its own
// temporal antialiasing.
#include <d3d12.h>
#include <DirectXMath.h>
#include <memory>
#include <string>

namespace prism {
class Dlss {
public:
    // Null where DLSS cannot run; why says what refused it, for the log.
    static std::unique_ptr<Dlss> load(ID3D12Device* device,std::string& why);
    ~Dlss();
    Dlss(const Dlss&)=delete;
    Dlss& operator=(const Dlss&)=delete;
    struct Inputs {
        ID3D12GraphicsCommandList* commands; // the frame's, recorded into before it closes
        ID3D12Resource* color;    // the scene's size: linear HDR, before exposure
        ID3D12Resource* depth;    // R32F at the scene's size: 0 near, 1 far
        ID3D12Resource* motion;   // RG16F at the scene's size: movement to last frame's position, in the scene's UV
        ID3D12Resource* bias;     // R8 at the scene's size: how much of the pixel to take from this frame alone
        ID3D12Resource* exposure; // R32F, 1 x 1: what the scene is multiplied by when shown
        ID3D12Resource* output;   // the window's size, writable
        unsigned render_width,render_height,width,height;
        DirectX::XMFLOAT2 jitter; // in the scene's pixels
        bool reset; // the view jumped: no history
        float interval_ms;
    };
    // Records the upscale, making the feature first when there is none. False if NGX refused.
    bool evaluate(const Inputs& inputs);
    // Lets go of the feature. Only when the GPU no longer uses it (Renderer::release_targets).
    void release_feature();
    // Lets go of the feature and its parameters while NGX still runs, then shuts NGX down for the device unless told
    // not to. NGX keeps one instance per device, and Streamline's frame generation starts it on the same device: the
    // first to shut it down frees the other's features too, so with Streamline it is left for Streamline. Nothing but
    // the destructor may be called after.
    void close(bool shutdown);
    // The version NVIDIA's runtime reports and the quality mode last made, for the log.
    std::string describe() const;
private:
    Dlss()=default;
    struct State;
    std::unique_ptr<State> state_;
};
}
