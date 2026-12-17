#pragma once
#include "asset_streamer.h"
#include "view_distance.h"
#include <variant>

namespace prism::streaming {
// CPU-only scene demand. The renderer supplies immutable bounds and consumes
// request handles; this worker never accesses renderer or world containers.
class SceneStreaming {
public:
    struct Dependency {
        AssetClient client;
        std::variant<Handle<material::Asset>,Handle<legacy::Asset>> root;
        std::vector<Handle<texture::Asset>> textures;
        unsigned dimension=128;
        bool ready=false;
        void poll();
    };
    struct Texture {
        std::uint64_t serial=0;
        session::Uuid id{},avatar{};
        std::optional<avatar::BakeSlot> bake;
        texture::Sampling sampling=texture::Sampling::srgb_mips;
        unsigned requested=0;
        bool sculpt=false,enabled=true;
        Handle<texture::Asset> request;
        unsigned minimum=0;
        std::uint64_t revision=0;
    };
    // repeat: how many times the face's texture transform repeats the image (below 1 magnifies it).
    struct Use {std::uint64_t serial=0;float repeat=1;bool surface=true;};
    struct Object {
        std::array<float,3> center{};
        float radius=1;
        // Metres of surface one full texture width covers (texture_span.h); the object's diameter if that is larger.
        float texture_span=0;
        bool force_visible=false,full_detail=false,avatar=false,projector=false;
        // Hidden behind something nearer (Renderer::occluded_objects): out of view, as off screen is.
        bool occluded=false;
        // The player's own avatar or HUD: highest tier, full resolution, even offscreen.
        bool self=false;
        std::shared_ptr<const std::vector<Use>> uses;
    };
    struct Input {
        AssetClient client;
        std::uint64_t epoch=0;
        std::array<float,3> camera{};
        float yaw=0,pitch=0;
        unsigned width=1,height=1;
        float draw_distance=default_draw_distance;
        bool adaptive=false;
        // No image is newly asked for above this but sculpt maps and the player's own; one already held
        // is kept. The scene lowers it when its texture budget cannot hold what is in view.
        unsigned detail_cap=2048;
        std::vector<Texture> textures;
        std::vector<Object> objects;
    };
    struct Demand {
        std::uint64_t serial=0;
        bool visible=false;
        unsigned dimension=128;
        Handle<texture::Asset> request;
        texture::Sampling sampling=texture::Sampling::srgb_mips;
        unsigned requested=0;
        std::uint64_t revision=0;
        int priority=-20;
        bool self=false;
    };
    struct Output {std::uint64_t epoch=0;std::vector<Demand> textures;};
    SceneStreaming();
    ~SceneStreaming();
    std::shared_ptr<Dependency> watch(AssetClient,Handle<material::Asset>,unsigned dimension);
    std::shared_ptr<Dependency> watch(AssetClient,Handle<legacy::Asset>,unsigned dimension);
    void submit(Input);
    std::optional<Output> poll();
    // A result the scene has taken what it wants from. Each request in it that nothing adopted is let go when the
    // result is, one lock of the texture cache and one cancelled job apiece, against the decoders that hold that
    // lock: let go in the frame it was 40 ms of the application thread on every scan, twice a second, with 1,200
    // textures asked for and not adopted (2026-12-13). The worker lets it go.
    void retire(Output);
    void clear();
private:
    std::shared_ptr<Dependency> watch(Dependency);
    static Output evaluate(Input,std::stop_token);
    void run(std::stop_token);
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<Input> pending_;
    std::optional<Output> completed_;
    std::vector<Output> retired_;
    std::vector<std::weak_ptr<Dependency>> dependencies_;
    std::uint64_t generation_=0;
    std::jthread worker_;
};
}
