#pragma once
// RLV and what the person may read (doc/rlv.md): stand-in names under @shownames, hidden places under @showloc, and
// filtering them out of text. Main thread only.
#include "rlv.h"

namespace prism::session { class Session; }

namespace prism::rlv {
class Names {
public:
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
    };
    Names(Engine&,Access); // registers its queries, forced actions and checks
    Names(const Names&)=delete;
    Names& operator=(const Names&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login: whatever it has under way is dropped. The engine has told of every entry before.
    void reset();
private:
    Engine& engine_;
    Access access_;
};
}
