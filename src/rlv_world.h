#pragma once
// RLV and what the agent does in the world (doc/rlv.md): sitting, touching, teleports, building, rezzing, paying, moving
// and the active group: whether each may be done, their forced actions and queries. Main thread only.
//
// It is the session's gate (session_gate.h): Session asks it as a person's or a script's action comes in, so that whatever
// started it comes past here. The may_...() questions are the same rules for what shows or hides a control beforehand. All
// are a counter test or two while nothing is held.
#include "rlv.h"
#include "session_gate.h"

namespace prism::session { class Session; struct GroupReply; }

namespace prism::rlv {
class WorldActions final : public session::ActionGate {
public:
    // A prim as the restrictions see it.
    struct Thing {
        Uuid root{},wearer{};         // its linkset's root; who wears it, null for one in the world
        bool hud=false;
        std::optional<Vec3> position; // of the prim, in the scene's coordinates (z up)
        session::CommerceObject part; // what a sit is asked with
    };
    // The agent's avatar.
    struct Place {
        std::uint64_t region=0;
        Vec3 local{},at{};            // in its region, and in the scene's coordinates
        bool seated=false;            // on an object or the ground
        Uuid seat{};                  // the object it sits on; null for the ground
        bool unknown_seat=false;      // on an object the scene has not got yet, as in a vehicle that just crossed a border
        session::CommerceObject self; // what standing up is asked with
    };
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
        std::function<std::optional<Thing>(const Uuid& prim)> thing;       // none: not in the scene
        std::function<std::vector<Uuid>(std::uint64_t region,std::span<const std::uint32_t> locals)> roots; // of the linksets these name
        std::function<std::optional<Place>()> place;
        std::function<void(float yaw)> face;                               // radians anticlockwise from east
        std::function<void(bool)> fly;
        std::function<bool()> flying;
        std::function<std::optional<float>()> pelvis_to_foot;              // metres, of the agent's own avatar
        std::function<double()> idle;                                      // seconds since the person did anything
        std::function<void(bool)> away;                                    // the away pose and mark
        std::function<void()> stop_building;                               // closes build mode
    };
    WorldActions(Engine&,Access); // registers its queries, forced actions and checks
    WorldActions(const WorldActions&)=delete;
    WorldActions& operator=(const WorldActions&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login: whatever it has under way is dropped. The engine has told of every entry before.
    void reset();
    // A reply to a group request: true when it was this one's (the titles of a group set by @setgroup with a role).
    bool group_reply(const session::GroupReply&);

    // ---- What may be done, for the controls
    bool any() const {return engine_.any();}
    // `point` is where it was clicked, in the scene's coordinates; without one the object's own place counts.
    bool may_touch(const Uuid& prim,std::optional<Vec3> point={}) const;
    bool may_edit(const Uuid& prim) const;    // the object itself: edit, editobj, editworld, editattach
    bool may_reach(const Uuid& prim,std::optional<Vec3> point={}) const; // its menu, its hover text: fartouch and interact
    bool may_sit_on(const Uuid& prim) const;
    bool may_sit() const;                     // at all, the ground too
    bool may_stand() const;
    bool may_build() const;                   // the Build window opens
    bool may_rez() const;                     // rezzing, making, copying, deleting and returning objects
    bool may_return() const {return !engine_.held(Behaviour::rez);} // objects on the agent's land
    bool may_buy() const {return !engine_.held(Behaviour::buy) && !engine_.held(Behaviour::interact);} // from objects; also paying them
    bool may_pay() const {return !engine_.held(Behaviour::pay);} // people
    bool touch_limited() const;               // something may answer no to may_touch: the test before asking per frame
    struct Moves { bool no_fly=false,no_jump=false,no_temporary_run=false,no_always_run=false; };
    Moves moves() const;
    // Where the person clicked an object. What they then choose for it (Sit, Edit) is measured from there.
    void clicked(const Uuid& prim,const Vec3& point) {click_=Click{prim,point};}

    // ---- session::ActionGate
    bool teleport(const session::TeleportDestination&,session::TeleportLimits&) override;
    bool seat(session::SeatCommand&) override;
    bool touch(const session::Touch&) override;
    bool edit(const session::ObjectEdit&) override;
    bool task(const session::TaskRequest&) override;
    bool commerce(const session::CommerceCommand&) override;
    bool parcel(const session::ParcelAction&) override;
    bool change(const Uuid& prim) override;
    bool group() override {return !engine_.held(Behaviour::setgroup);}

    // ---- Without a login (rlv_script.h): a made-up avatar and objects, and what would have been sent, as text.
    //   me <x> <y> <z> [on <object>|ground|unknown]   where the avatar is, in global metres, and what it sits on
    //   arrived                               a teleport of the person's got there
    //   thing <object> <x> <y> <z> [on <avatar>|mine|hud]
    //   groups <name>; <name>...              the first is active; "none" may be
    //   idle <seconds>
    //   try <action> [<object>] [<x> <y> <z>] what the person would be told: "allowed" or "refused"
    // None for a directive that is not one of these. What forced actions would have sent goes to Host::log.
    std::optional<std::string> offline(std::string_view directive,std::string_view rest,const std::function<Uuid(std::string_view)>& object);
private:
    struct Click { Uuid prim{}; Vec3 point{}; };
    struct Offline {
        std::optional<Place> place;
        std::map<Uuid,Thing> things;
        std::vector<session::AgentGroup> groups;
        Uuid group{};
        double idle=0;
        float hover=0;
        bool flying=false;
        std::uint64_t arrivals=0;
        Uuid self{};
    };
    Result force_sit(const Call&);
    Result force_ground(const Call&);
    Result force_stand(const Call&);
    Result force_teleport(const Call&);
    Result force_fly(const Call&);
    Result force_face(const Call&);
    Result force_hover(const Call&);
    Result force_group(const Call&);
    std::optional<std::string> hover_text(const Call&) const;
    std::optional<Thing> thing(const Uuid&) const;
    std::optional<Place> place() const;
    session::Session* online() const {return access_.session ? access_.session() : nullptr;}
    Uuid self() const {return offline_ ? offline_->self : access_.agent ? access_.agent() : Uuid{};}
    void say(const std::string& line) const {if(engine_.host().log)engine_.host().log(line);} // offline
    double distance(const Uuid& prim,std::optional<Vec3> point) const; // infinity when it can't be told
    bool excepted(Behaviour,const Uuid& root,const Uuid& wearer) const;
    void limits(session::TeleportLimits&,const Place*) const;
    void apply();                                   // what is held changed
    bool may_seat(session::SeatCommand&) const;     // the person's: seat()'s rules
    void asked_seat(const session::SeatCommand&);   // one that goes out, whoever asked
    bool send(const session::SeatCommand&);
    bool send(session::TeleportDestination,bool& refused);
    void watch_seat(Clock::time_point now);         // @standtp, @notify's sitting, the ground or the standing a script waits for
    std::uint64_t arrivals() const;                 // teleports that got there
    void keep_group(Clock::time_point now);
    void sit_on_ground();
    Uuid active_group() const;
    bool group_known() const; // "none" is the group, and not that the region has yet to say
    std::vector<session::AgentGroup> groups() const;
    bool activate(const Uuid& group);
    Engine& engine_;
    Access access_;
    std::optional<Offline> offline_;
    std::optional<Click> click_;
    Clock::time_point now_=Clock::now();            // the last update's; commands can come before the first
    bool changed_=false,land_=false,leave_build_=false;
    // The teleport under way, whose limits are worked out again when what is held changes.
    struct Trip { std::optional<Uuid> actor; bool landmark=false,home=false,lure=false,free=false; };
    std::optional<Trip> trip_;
    bool returning_=false,forcing_=false;           // while @standtp's way back, or a script's teleport, is being sent
    std::optional<bool> was_seated_;
    Uuid was_on_{};
    std::optional<Place> stood_,return_to_;         // @standtp: where it last stood, and where it goes back to
    std::uint64_t return_arrivals_=0;               // arrivals() when return_to_ was set: later ones make it void
    bool going_back_=false;                         // it stood up, and the way back is not sent yet
    std::optional<Clock::time_point> stand_asked_,sit_asked_; // when a stand, and a sit on an object, last went out
    std::optional<Clock::time_point> unseated_;     // since when a seat is gone that nobody asked to leave
    struct Pending { Uuid actor{}; Clock::time_point until{}; };
    std::optional<Pending> ground_;                 // @sitground while it still stands up from an object
    std::optional<Pending> stand_;                  // @unsit given while a sit was still on its way
    bool away_=false;
    std::optional<Clock::time_point> idle_since_;   // @allowidle: since when it is held
    std::optional<Uuid> kept_group_;                // @setgroup=n: the one that stays
    Clock::time_point group_tried_{};
    std::optional<Clock::time_point> group_forced_;
    bool group_extra_=false;
    struct Title { Uuid group{},request{}; std::string role; Clock::time_point until{}; };
    std::optional<Title> title_;
};
}
