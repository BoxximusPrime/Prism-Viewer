#pragma once
#include "session_messages.h"

namespace prism::session {
struct TouchSurface {
    Vec3 uv{},st{};
    std::int32_t face=-1;
    Vec3 position{},normal{},binormal{};
};
struct Touch {
    enum class Phase { begin,update,end } phase=Phase::begin;
    std::uint32_t local_id=0;
    Uuid object{};
    Vec3 grab_offset{},grab_position{};
    std::uint32_t elapsed_ms=0;
    TouchSurface surface;
};
bool valid(const Touch&);
std::optional<Packet> object_touch(const CircuitIdentity&,const Touch&);
}
