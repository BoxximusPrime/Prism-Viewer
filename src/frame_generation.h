#pragma once
// AMD FSR frame generation (doc/frame-generation.md): a swap chain of AMD's in place of DXGI's, which presents a frame
// it generates between each two the viewer draws, from their motion, depth and the scene without the interface.
// AMD's libraries are loaded at run time from beside the executable; without them the viewer presents as before.
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <memory>
#include <string>

namespace prism {
class FrameGeneration {
public:
    // Null when amd_fidelityfx_loader_dx12.dll, or the frame generation library it loads, is not beside the executable.
    static std::unique_ptr<FrameGeneration> load();
    ~FrameGeneration();
    FrameGeneration(const FrameGeneration&)=delete;
    FrameGeneration& operator=(const FrameGeneration&)=delete;
    // AMD's swap chain for the window, in place of DXGI's; null if the library refused it.
    Microsoft::WRL::ComPtr<IDXGISwapChain4> create_swapchain(HWND window,const DXGI_SWAP_CHAIN_DESC1& desc,IDXGIFactory* factory,ID3D12CommandQueue* queue);
    // The generation context for the window's size: after the swap chain, and again after each resize. False if refused.
    // hdr: the back buffer and the scene without the interface are scRGB (RGBA16F) for HDR output.
    bool create_context(ID3D12Device* device,unsigned width,unsigned height,bool hdr=false);
    // Waits for generated frames still on their way to the screen, then lets go of the generation context.
    void destroy_context(IDXGISwapChain* swapchain);
    // The generation context, then the swap chain's; the swap chain itself goes with its last reference.
    void destroy(IDXGISwapChain* swapchain);
    struct Inputs {
        ID3D12GraphicsCommandList* commands; // the frame's, recorded into before it closes
        ID3D12Resource* motion; // RG16F at the scene's size: movement to last frame's position, in the scene's UV
        ID3D12Resource* depth;  // R32F at the scene's size: 0 near, 1 far
        ID3D12Resource* hudless; // the window's size: the finished scene before the interface, as the back buffer holds it
        unsigned render_width,render_height,width,height;
        DirectX::XMFLOAT2 jitter; // in the scene's pixels
        float interval_ms;
        bool reset; // the view jumped: nothing to generate from
        float near_plane,far_plane,fov_y;
        DirectX::XMFLOAT3 position,up,right,forward;
    };
    // Once for each frame presented, before Present: with inputs a frame is generated ahead of it, without it is shown alone.
    void frame(IDXGISwapChain* swapchain,const Inputs* inputs,bool debug_view);
    bool active() const {return generation_!=nullptr;}
    // The versions AMD's library chose, for the log.
    std::string describe() const;
private:
    FrameGeneration()=default;
    struct Functions;
    std::unique_ptr<Functions> functions_;
    void* module_=nullptr; // HMODULE
    void* swapchain_context_=nullptr;
    void* generation_=nullptr;
    std::uint64_t frame_id_=0;
    unsigned width_=0,height_=0;
    bool hdr_=false;
};
}
