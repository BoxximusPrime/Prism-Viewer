#pragma once
// NVIDIA Streamline (doc/dlss.md, "Frame generation"): DLSS frame generation and the Reflex latency markers it needs.
// Streamline's signed libraries are loaded at run time from beside the executable, with manual hooking: the renderer
// keeps its own D3D12 device, factory and swap chain, and only the queues and, while DLSS frame generation is chosen,
// the swap chain are made through Streamline. DLSS upscaling stays on NGX directly (src/dlss.h).
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <memory>
#include <string>

namespace prism {
class Streamline {
public:
    // Before the device's queues are made. Null where the libraries are missing, unsigned, or refuse; why says which.
    static std::unique_ptr<Streamline> load(std::string& why);
    ~Streamline();
    Streamline(const Streamline&)=delete;
    Streamline& operator=(const Streamline&)=delete;
    // Hands Streamline the device, and answers whether DLSS frame generation can run on it.
    bool set_device(ID3D12Device* device,const LUID& adapter,std::string& why);
    // What to make command queues through: Streamline's proxy of the device, so it sees them.
    ID3D12Device* queue_device() const;
    // The D3D12 object under one of Streamline's proxies (a queue made through queue_device), referenced; null if it is none.
    IUnknown* native(IUnknown* proxy) const;
    // DLSS frame generation's swap chain (a proxy), made through Streamline's factory; null if refused.
    Microsoft::WRL::ComPtr<IDXGISwapChain4> create_swapchain(IDXGIFactory2* factory,ID3D12CommandQueue* queue,HWND window,const DXGI_SWAP_CHAIN_DESC1& desc);
    // Loads frame generation before its swap chain is made, and unloads it after that swap chain is gone.
    void set_generation_loaded(bool loaded);
    // The most frames it may generate between two drawn (1 for 2x), once the device is set.
    unsigned frames_max() const;
    // Each frame: a new frame token, Reflex's sleep and the start of the simulation (the frame loop).
    void begin_frame();
    enum class Marker {simulation_end,render_start,render_end,present_start,present_end};
    void marker(Marker marker);
    struct Frame {
        ID3D12GraphicsCommandList* commands; // the frame's, before it closes
        ID3D12Resource *motion,*depth,*hudless; // RG16F scene UV and R32F at the scene's size; the window's scene before the interface
        unsigned render_width,render_height,width,height;
        DirectX::XMFLOAT4X4 view_to_clip,clip_to_previous_clip; // without the jitter; row vectors
        DirectX::XMFLOAT2 jitter; // in the scene's pixels
        DirectX::XMFLOAT3 position,up,right,forward;
        float near_plane,far_plane,fov_y;
        bool reset;
    };
    // Tags the frame's inputs and sets its constants; then frames generated between it and the last (frames 1 to 3).
    // Null: nothing to generate from on this frame (no world, no temporal antialiasing). On the presenting thread.
    void generate(const Frame* frame,unsigned frames);
    // Reflex's low latency mode; DLSS frame generation needs it on.
    void set_low_latency(bool on);
    // For the log: what Streamline says about frame generation after the last frame.
    std::string describe() const;
private:
    Streamline()=default;
    struct State;
    std::unique_ptr<State> state_;
};
}
