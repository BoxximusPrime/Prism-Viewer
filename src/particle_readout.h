#pragma once

#include <cstddef>

namespace prism {

// Script particles stage by stage, as of the last frame, for the asset streaming window (F5): what the
// simulator sent, what was given a place in the scene, what is emitting and what is drawn. A system that is
// expected and not seen shows here where it stopped.
struct ParticleReadout {
    bool live=false;                        // false while there is no world to show
    std::size_t sources=0,worn=0,ribbons=0; // particle systems received; of those, on worn prims and making ribbons
    std::size_t unreadable=0;               // prims that named a system this viewer could not read
    std::size_t placed=0,undrawn=0;         // sources given a place; of those, at a prim with nothing drawn
    std::size_t lost_worn=0,lost_world=0,hud=0; // sources given none: no place found (worn, in world); on a HUD
    std::size_t emitting=0;                 // sources placed and alive in the simulation
    std::size_t particles=0,drawn=0,waiting=0; // alive; drawn; left out because their image is not ready
    float burst_rate=1;                     // below 1, bursts are being thinned to hold the count down
};

}
