#pragma once
#include "inventory.h"
#include "avatar_protocol.h"
#include "ao_notecard.h"
#include <random>
#include <set>

namespace prism::ao {
// State names, stock mappings and timing behavior follow llboxxyao in the original Prism viewer.
class Controller {
public:
    using Uuid=session::Uuid;
    struct Context {
        // grounded: support contact at rest (CharacterController); ends falling and flying states that land silently.
        // travelling: the avatar is seen to travel while the simulator's velocity for it cannot be trusted
        // (avatar::RootMotion::observed); the simulator then signals stand and walk in turn.
        bool online=false,airborne=false,seated=false,scripted_sit=false,below_water=false,grounded=false,travelling=false;
        std::uint64_t region=0;
        const avatar::Animations* animations=nullptr;
    };
    using Ready=std::function<bool(const Uuid&)>;
    using Request=std::function<bool(const Uuid&,bool)>;
    explicit Controller(unsigned seed=std::random_device{}()):random_(seed) {}
    void configure(const session::AnimationOverrideView::Set*);
    void enable(bool value) {if(enabled_!=value){enabled_=value;dirty_=true;}}
    bool enabled() const {return enabled_;}
    void update(const Context&,double now,const Ready&,const Request&);
    // `state` is a state index; notecard::ALWAYS moves the Always layer, any other the current state.
    void cycle(int state,int direction);
    // After Stop Animations: forget what this controller started (the viewer stopped it) and re-apply the current state.
    void reset();
    void play(int state,unsigned index);
    int state() const {return state_;}
    Uuid playing() const {return active_;}
    // Whether the AO plays this animation now, as the state's own or in any layer.
    bool plays(const Uuid& id) const {return id!=Uuid{} && (id==active_ || id==typing_ || layers_.contains(id));}
    // Counts up when a layer starts or stops something.
    std::uint64_t changes() const {return changes_;}
    bool suppressed() const {return suppressed_;}
    static int state_for(const Uuid&,bool underwater=false);
    static Uuid stock(unsigned);
private:
    // A list of steps with its own timer: a track, or the Always state. Each step's animations play together.
    struct Channel { std::string key; bool cycle=false,randomize=false,random_start=false; float seconds=30; std::vector<std::vector<Uuid>> steps; };
    struct State { bool cycle=false,randomize=false,randomize_on_start=true; float seconds=30; std::vector<std::vector<Uuid>> steps; std::vector<Channel> tracks; };
    struct Playback { unsigned index=0,next=0; double deadline=0,since=0; bool running=false,seen=false,changing=false; };
    struct Layer { double requested=0; bool echoed=false; };
    // The movement states: a step's first animation leads (active_), and decides when the step has started and ended.
    void update_state(const Context&,double now,const Ready&,const Request&);
    // Everything beside it: the rest of a group, tracks and Always. Starts what should play and stops what no longer should.
    void update_layers(const Context&,double now,const Ready&,const Request&);
    std::array<State,25> states_;
    std::vector<Channel> always_;
    std::map<std::string,Playback> playback_;
    std::map<Uuid,Layer> layers_;
    std::vector<Uuid> active_group_,retiring_group_;
    int layered_state_=-1; // the state whose tracks play
    std::uint64_t changes_=0;
    std::array<unsigned,25> selected_{};
    std::mt19937 random_;
    std::string set_;
    bool enabled_=false,dirty_=false,override_sits_=false,suppressed_=false,echoed_=false;
    int state_=0,active_state_=-1,cycle_request_=0;
    bool play_request_=false;
    Uuid active_{},retiring_{},typing_{};
    std::map<Uuid,std::uint32_t> observed_,stopped_stock_;
    std::set<Uuid> pending_stops_;
    double deadline_=0,requested_=0,ungrounded_=0;
    std::uint64_t region_=0;
};
}
