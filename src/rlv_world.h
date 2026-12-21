#pragma once
// RLV and what the agent does in the world (doc/rlv.md): sitting, touching, teleports, building, rezzing, paying, moving
// and the active group: whether each may be done, their forced actions and queries. Main thread only.
#include "rlv.h"

namespace prism::session { class Session; }

namespace prism::rlv {
class WorldActions {
public:
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
    };
    WorldActions(Engine&,Access); // registers its queries, forced actions and checks
    WorldActions(const WorldActions&)=delete;
    WorldActions& operator=(const WorldActions&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login: whatever it has under way is dropped. The engine has told of every entry before.
    void reset();
private:
    Engine& engine_;
    Access access_;
};
}
