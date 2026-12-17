#pragma once
#include "scene.h"
#include "occlusion.h"
#include "texture_decode.h"
#include "memory_budget.h"
#include <nvrhi/nvrhi.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace prism {
// Only the upload worker touches a request's result before publishing State::ready.
// Ready means the copy fence completed; graphics can then acquire the resources.
class GpuUploads {
public:
    enum class State { pending, ready, failed, cancelled };
    struct Request {
        std::atomic<State> state{State::pending};
        std::atomic_bool cancelled{false};
        std::shared_ptr<const MeshData> mesh;
        std::shared_ptr<const std::vector<mesh::Influence>> influences;
        // Skinned meshes with faces of skin: how far behind each vertex its thickness is measured,
        // in mesh units (skin_thickness.h). Zero stores none.
        float skin_reach=0;
        std::shared_ptr<const texture::Image> image;
        nvrhi::BufferHandle vertices, indices, weights;
        unsigned palette_size=0;
        nvrhi::TextureHandle texture;
        std::vector<MeshSection> sections;
        std::vector<DirectX::XMFLOAT3> section_centers;
        std::vector<OccluderTriangle> occluders;
        DirectX::XMFLOAT3 bounds_center{};
        float bounds_radius=0;
        float texture_span=0; // see texture_span.h; mesh units, 0 unknown
        std::chrono::steady_clock::time_point queued{};
        bool raw_vertices=false;
        // The player's own avatar/HUD: copied ahead of ordinary scene uploads.
        bool urgent=false;
        std::uint64_t bytes=0, allocation=0, copy_instance=0;
    };
    explicit GpuUploads(nvrhi::DeviceHandle device);
    ~GpuUploads();
    bool submit(const std::shared_ptr<Request>&);
    void finish();
    void set_profiling(bool enabled) { profiling_=enabled; }
    std::uint64_t prepare_us() const {return prepare_us_.load();}
    std::uint64_t submit_us() const {return submit_us_.load();}
    std::uint64_t queue_us() const {return queue_us_.load();}
    std::uint64_t uploaded_bytes() const { return uploaded_.load(); }
    std::uint64_t staging_bytes() const { return staging_.load(); }
    std::uint64_t peak_staging_bytes() const { return peak_staging_.load(); }
private:
    void run(std::stop_token);
    void prepare(Request&,nvrhi::ICommandList*);
    nvrhi::DeviceHandle device_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<std::shared_ptr<Request>> queue_;
    std::size_t retained_=0;
    memory::Account memory_{memory::Pool::upload};
    bool closing_=false;
    std::atomic_uint64_t uploaded_{0},staging_{0},peak_staging_{0};
    std::atomic_bool profiling_{false};
    std::atomic_uint64_t prepare_us_{0},submit_us_{0},queue_us_{0};
    std::jthread worker_;
};
}
