#pragma once
// RLV and what the person sees (doc/rlv.md): camera limits, the sky, vision spheres, the overlay and the few debug
// settings. The renderer never asks it: the frame is handed values. Main thread only.
#include "rlv.h"

namespace prism::session { class Session; }

namespace prism::rlv {
class View {
public:
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
    };
    View(Engine&,Access); // registers its queries, forced actions and checks
    View(const View&)=delete;
    View& operator=(const View&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login: whatever it has under way is dropped. The engine has told of every entry before.
    void reset();
private:
    Engine& engine_;
    Access access_;
};
}
