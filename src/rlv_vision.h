#pragma once
// RLV and what is drawn over the picture or taken out of it (doc/rlv.md): vision spheres (@setsphere, @camdraw...), the
// overlay (@setoverlay), plain textures (@setcam_textures), silhouettes (@setcam_avdist), the agent's own avatar
// (@showself, @showselfhead) and the see-through highlight (@viewtransparent). Main thread only. The renderer never asks
// it: frame() gives the values one frame is drawn with.
#include "rlv.h"
#include "rlv_vision_frame.h"
#include <memory>

namespace prism { class Renderer; }
namespace prism::streaming { class AssetClient; }

namespace prism::rlv {
class Vision {
public:
    // What it needs of the viewer; main.cpp fills it in. Any may be unset.
    struct Access {
        std::function<Clock::time_point()> now;              // the time Parts::update is given
        std::function<unsigned(const Uuid& prim)> link;      // its place in its linkset, 0 for the root
        std::function<unsigned()> squares;                   // above 1 the scene is shown in squares of that many pixels
    };
    Vision(Engine&,Access); // registers its queries and forced actions
    ~Vision();
    Vision(const Vision&)=delete;
    Vision& operator=(const Vision&)=delete;
    void update(Clock::time_point now);
    void reset();

    // Where the agent's avatar is this frame, in render axes: its middle, and its eyes. None: both are where the camera is.
    struct Places {DirectX::XMFLOAT3 avatar{},head{};};
    void set_places(const std::optional<Places>& places) {places_=places;}
    // This frame's values. Fetches the textures named and lets go of those that are not any more, so it is called every
    // frame; with nothing held and none left to let go it is a few counter tests.
    VisionFrame frame(const DirectX::XMFLOAT3& camera,Renderer&,const streaming::AssetClient&);
    // @camdraw...: no name tag or hover text further than this from the head. Asked for each only while the first says so.
    bool limits_sight() const {return engine_.any() && sight()!=std::numeric_limits<float>::infinity();}
    bool beyond_sight(const DirectX::XMFLOAT3& point) const;
    // Whether a click on the world at this part of the view (0 to 1 across and down) is stopped by @setoverlay_touch.
    bool blocks_touch(float u,float v) const;
    // Showing see-through surfaces is not allowed (@viewtransparent, and @camdraw...: it would draw through the dark).
    bool forbids_transparent() const;
    // Every sphere and overlay with its values now, a line each, and the rest in force: rlv_script.h's "vision".
    std::string describe() const;
private:
    // Numbers on their way from one value to another at an even pace; each change has the time it was given.
    template<std::size_t N> struct Moving {
        std::array<double,N> from{},to{};
        Clock::time_point start{};
        double seconds=0;
        std::array<double,N> at(Clock::time_point now) const;
        void set(const std::array<double,N>& value,double time,Clock::time_point now) {from=at(now);to=value;seconds=time;start=now;}
    };
    struct Sphere {
        double mode=0;
        unsigned origin=0,extend=1;
        double tween=0;
        Moving<4> param;
        Moving<1> distmin,distmax,valuemin{{1.},{1.}},valuemax{{1.},{1.}};
    };
    struct Overlay {
        Uuid texture{};
        Moving<1> alpha{{1.},{1.}};
        Moving<3> tint{{1.,1.,1.},{1.,1.,1.}};
    };
    struct Textures;
    Clock::time_point now() const {return access_.now ? access_.now() : Clock::now();}
    Result sphere(const Call&,std::string_view what);
    Result overlay(const Call&,std::string_view what);
    void choose_overlays();
    std::optional<VisionSphere> camdraw() const;
    float sight() const;
    Uuid world_texture() const; // the one @setcam_textures puts everywhere; only while it is held
    void follow_textures(Clock::time_point now);
    Engine& engine_;
    Access access_;
    std::map<Uuid,Sphere> spheres_;
    std::map<Uuid,Overlay> overlays_;
    std::vector<Uuid> shown_;       // the prims whose overlays are shown, in the order drawn
    Clock::time_point next_choice_{};
    std::unique_ptr<Textures> textures_;
    std::optional<Places> places_;
    // The texture the world is drawn with, none when with its own. It follows world_texture(), but each change makes every
    // face of the world again: a script that blinks it is not to have that done more than about once a second.
    Uuid drawn_texture_{};
    Clock::time_point drawn_since_{},wanted_last_{};
};
}
