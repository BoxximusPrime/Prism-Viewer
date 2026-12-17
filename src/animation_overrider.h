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
    void cycle(int direction);
    // After Stop Animations: forget what this controller started (the viewer stopped it) and re-apply the current state.
    void reset();
    void play(unsigned index);
    int state() const {return state_;}
    unsigned selection(unsigned state) const {return state<25?selected_[state]:0;}
    Uuid playing() const {return active_;}
    bool suppressed() const {return suppressed_;}
    static int state_for(const Uuid&,bool underwater=false);
    static Uuid stock(unsigned);
private:
    std::array<session::AnimationOverrideView::State,25> states_;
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
