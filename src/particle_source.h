#pragma once

#include "world.h"
#include <DirectXMath.h>
#include <memory>
#include <optional>
#include <vector>

namespace prism::world {

// A prim's particle system as the world worker last saw it (particle_system.h). The worker publishes every
// source whole whenever any of them changes, as it does floating text; the main thread places them each
// frame from the scene as drawn (WorldScene::place_particle_sources) and the simulation runs there.
struct ParticleSource {
    ObjectId object=0;
    std::uint64_t lifetime=0;
    ParticleSystem system;
    // The sequence of the prim's last full update. Every update carries the system again, and the reference viewer
    // starts a new source from it once the old one has outlived its age (PSYS_SRC_MAX_AGE), so scripts re-trigger
    // a finished system by setting it again.
    std::uint32_t update=0;
    // Worn by an avatar (HUDs included): placed from the attachment as drawn, not the world pose.
    bool attached=false;
    // The prim the system names as its target (PSYS_SRC_TARGET_KEY), when that is a prim the world knows.
    // A target that is an avatar is found by its id in the avatar frame instead.
    ObjectId target=0;
    std::uint64_t target_lifetime=0;
    bool target_attached=false;
    // Where the worker last saw a prim that is not worn (Second Life's axes), for one the scene does not draw:
    // its mesh or sculpt not loaded, or failed. The reference viewer emits from a prim whatever it shows.
    // A worn prim with nothing drawn is placed by its avatar instead (AvatarRenderFrame::emitters).
    std::optional<Pose> pose;
    bool operator==(const ParticleSource&) const = default;
};
struct ParticleSources {
    std::uint64_t epoch=0,revision=0;
    std::vector<ParticleSource> items;
    // Prims whose last update named a particle system this viewer could not read (they have no source).
    std::size_t unreadable=0;
};
// What became of the sources in one placing (WorldScene::place_particle_sources), for the readout.
struct ParticlePlacementCounts {
    std::size_t worn=0,ribbons=0;        // of all the sources: on worn prims; making ribbons
    std::size_t placed=0,undrawn=0;      // given a place; of those, at a prim with nothing drawn
    std::size_t lost_worn=0,lost_world=0,hud=0; // given none: no place found (worn, in world); on a HUD
};
// One source where it is drawn this frame, in scene coordinates (y up; Second Life's (x,y,z) is (x,z,-y)).
struct ParticleSourcePlacement {
    const ParticleSource* source=nullptr;
    DirectX::XMFLOAT3 position{};
    DirectX::XMFLOAT4 rotation{0,0,0,1};
    std::optional<DirectX::XMFLOAT3> target;
};

}
