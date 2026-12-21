#pragma once
// RLV and what the agent wears (doc/rlv.md): locks on attachments, clothing and folders, what may be worn or taken off,
// forced wearing and its queries, over InventoryManager and the #RLV tree (rlv_shared.h). Main thread only.
#include "rlv.h"

namespace prism::session { class Session; }

namespace prism::rlv {
class Wardrobe {
public:
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
    };
    Wardrobe(Engine&,Access); // registers its queries, forced actions and checks
    Wardrobe(const Wardrobe&)=delete;
    Wardrobe& operator=(const Wardrobe&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login: whatever it has under way is dropped. The engine has told of every entry before.
    void reset();
private:
    Engine& engine_;
    Access access_;
};
}
