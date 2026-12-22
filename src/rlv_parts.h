#pragma once
// The parts of the viewer that act on what the RLV engine holds (doc/rlv.md), made and registered in one place. main.cpp
// owns one beside the engine and fills in what each may use; the Ui is handed it with the engine.
#include "rlv_names.h"
#include "rlv_view.h"
#include "rlv_vision.h"
#include "rlv_wardrobe.h"
#include "rlv_world.h"

namespace prism::rlv {
struct Parts {
    struct Access {
        Wardrobe::Access wardrobe;
        WorldActions::Access world;
        Names::Access names;
        View::Access view;
        Vision::Access vision;
    };
    Parts(Engine&,Access);
    void update(Clock::time_point now);
    void reset();
    Wardrobe wardrobe;
    WorldActions world;
    Names names;
    View view;
    Vision vision;
};
}
