#pragma once
// What may stand between the person and the grid: RLV's say in going places and acting on the world (rlv_world.h,
// doc/rlv.md). Session's public methods ask it on the thread that called them (the main one), before they take the
// session's mutex. The circuit never asks: what it needs later it is handed (TeleportLimits, Session::set_keep_seat), and
// what waits in a queue when a restriction arrives is asked about again (Session::recheck_actions).
#include "session_teleport.h"
#include "session_touch.h"
#include "task_inventory.h"
#include <cmath>

namespace prism::session {
inline constexpr std::string_view gate_refusal="Not allowed by an object you are wearing.";
// Where a teleport may still go, for one whose region has to be looked up: the circuit compares the place found. "Local"
// is nearer than 256 m on the map, across region borders too.
struct TeleportLimits {
    bool none=false;             // nowhere at all
    bool remote=true;            // 256 m away or further
    std::optional<double> local; // nearer than that, only within this many metres, height counted
    std::array<double,3> from{}; // the agent, in global metres
    bool quiet=false;            // a script asked: a refusal is not told to the person
    bool any() const {return none || !remote || local.has_value();}
    // `region` 0 is one not looked up yet, or a landmark's or an offer's, which no distance limits.
    bool allows(std::uint64_t region,const Vec3& position) const {
        if(none)return false;
        if(!region || !any())return true;
        const double x=double(region>>32)+position[0]-from[0],y=double(region&0xffffffffu)+position[1]-from[1],z=position[2]-from[2];
        const double flat=x*x+y*y;
        return flat>=256.*256. ? remote : !local || std::sqrt(flat+z*z)<*local;
    }
};
struct ActionGate {
    virtual ~ActionGate()=default;
    // Whether it may go, and the limits that hold until it has gone.
    virtual bool teleport(const TeleportDestination&,TeleportLimits&)=0;
    virtual bool seat(SeatCommand&)=0; // may make a sit into a stand
    virtual bool touch(const Touch&)=0;
    virtual bool edit(const ObjectEdit&)=0;
    virtual bool task(const TaskRequest&)=0;
    virtual bool commerce(const CommerceCommand&)=0;
    virtual bool parcel(const ParcelAction&)=0;
    virtual bool change(const Uuid& prim)=0; // its materials, media or a script or notecard in it
    virtual bool group()=0;
};
}
