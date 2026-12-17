#pragma once

#include "particle_frame.h"
#include "particle_source.h"
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <span>

namespace prism::particles {

// Script particles, simulated as the reference viewer does (llviewerpartsim.cpp, llviewerpartsource.cpp and
// LLVOPartGroup::getGeometry): each source bursts on its own clock, particles move, fade, grow and follow or
// home in on targets, and the count is held under a limit by thinning bursts. Positions are in scene
// coordinates (y up); everything the script gave in Second Life's axes is turned once, where it is used.
// Rendering is Prism's own (particle_frame.h). Not thread-safe; the main thread owns it.
class Simulation {
public:
    struct Settings {
        // The reference viewer's RenderMaxPartCount (default 4096). Bursts thin out above it, and no particle is
        // added past twice it (MAX_PART_COUNT, 8192).
        unsigned max_particles=4096;
    };
    // `emitting`: the sources that were placed and alive at the last update.
    struct Stats {std::size_t sources=0,particles=0;float burst_rate=1;std::size_t emitting=0;};
    explicit Simulation(std::uint32_t seed=0x5eed);
    void set_settings(const Settings& settings) {settings_=settings;}
    // One frame: `sources` is the worker's latest snapshot and `placements` where those of them that are drawn
    // stand this frame (WorldScene::place_particle_sources). A source no longer in the snapshot dies; its
    // particles live out their age. `pixels_per_metre` is the view's height in pixels over the height it spans
    // one metre away (LLViewerCamera::getPixelMeterRatio), for the reference viewer's size throttling.
    void update(float seconds,const world::ParticleSources& sources,std::span<const world::ParticleSourcePlacement> placements,
                const DirectX::XMFLOAT3& eye,float pixels_per_metre);
    // Camera-facing geometry for this frame, back to front. `texture` gives the renderer's handle for a source's
    // image (the null id is the default particle); a source whose image is not ready draws nothing yet.
    void build(const DirectX::XMFLOAT3& eye,const std::function<std::uint64_t(const session::Uuid&)>& texture,ParticleFrame& out) const;
    void clear();
    Stats stats() const {return {sources_.size(),particles_.size(),burst_rate_,emitting_};}
    // The images in use by live sources and particles, for keeping them fetched.
    void textures(std::vector<session::Uuid>& out) const;
private:
    struct Source {
        world::ParticleSystem system;
        std::uint32_t update=0;
        DirectX::XMFLOAT3 position{},target{};
        DirectX::XMFLOAT4 rotation{0,0,0,1};
        DirectX::XMFLOAT4 spin{0,0,0,1}; // the angular velocity's turn so far (mRotation)
        float last_update=0,last_burst=0;
        std::uint32_t last_ribbon=0;
        bool placed=false,ever_placed=false,dead=false;
    };
    struct Particle {
        std::shared_ptr<Source> source;
        DirectX::XMFLOAT3 position{},velocity{},acceleration{},offset{},axis{0,1,0};
        std::array<float,4> color{},start_color{},end_color{};
        std::array<float,2> scale{},start_scale{},end_scale{};
        float glow=0,start_glow=0,end_glow=0,age=0,max_age=10;
        std::uint32_t flags=0,id=0,parent=0; // ribbons: parent is the next particle the source made
    };
    void emit(Source&,float seconds,const DirectX::XMFLOAT3& eye,float pixels_per_metre,const std::shared_ptr<Source>&);
    void simulate(float seconds);
    float random(float scale=1) {return std::uniform_real_distribution<float>(0,scale)(random_);}
    Settings settings_;
    std::map<std::pair<world::ObjectId,std::uint64_t>,std::shared_ptr<Source>> sources_;
    std::vector<Particle> particles_;
    std::uint64_t epoch_=0;
    std::uint32_t next_id_=1;
    std::uint64_t frame_=0;
    std::size_t emitting_=0;
    // LLViewerPartSim::sParticleBurstRate and sParticleAdaptiveRate.
    float burst_rate_=1,adaptive_rate_=.0625f;
    std::mt19937 random_;
};

}
