// Adapted from llboxxyao, Copyright (c) 2026 Boxxy Viewer contributors. LGPL-2.1-or-later.
#include "animation_overrider.h"
#include <algorithm>

namespace prism::ao {
namespace {
const std::array<const char*,25> stock_ids={
 "2408fe9e-df1d-1d7d-f4ff-1384fa7b350f","6ed24bd8-91aa-4b12-ccc7-c97c857ab4e0","05ddbff8-aaa9-92a1-2b74-8fe77a29b445",
 "1a5fe8ac-a804-8a5d-7cbd-56bd83184568","1a2bd58e-87ff-0df8-0b4c-53e047b0bb6e","201f3fdf-cb1f-dbec-201f-7333e328ae7c",
 "47f5f6fb-22e5-ae44-f871-73aaaf4a6022","7a17b059-12b2-41b1-570a-186368b6aa6f","f4f00d6e-b9fe-9292-f4cb-0ae06ea58d57",
 "3da1d753-028a-5446-24f3-9c9b856d9422","666307d9-a860-572d-6fd4-c3ab8865c094","20f063ea-8306-2562-0b07-5c853b37b31e",
 "62c5de58-cb33-5743-3d07-9e4cd4352864","aec4610c-757f-bc4e-c092-c6e9caf18daf","2b5a38b2-5e00-3a97-a495-4c826bc443e6",
 "4ae8016b-31b9-03bb-c401-b1ea941db41d","2305bd75-1ca9-b03b-1faa-b176b8a8c49e","7a4e87fe-de39-6fcb-6223-024b00893244",
 "2d6daa51-3192-6794-8e2e-a15f8338ec30","56e0ba0d-4a9f-7f27-6117-32f2ebbf6135","c541c47f-e0c0-058b-ad1a-d6ae3a4584d9",
 "4ae8016b-31b9-03bb-c401-b1ea941db41d","aec4610c-757f-bc4e-c092-c6e9caf18daf","62c5de58-cb33-5743-3d07-9e4cd4352864","20f063ea-8306-2562-0b07-5c853b37b31e"};
}
Controller::Uuid Controller::stock(unsigned state) {return state<stock_ids.size()?*session::parse_uuid(stock_ids[state]):Uuid{};}
int Controller::state_for(const Uuid& id,bool underwater) {
    static const auto map=[] {
        std::map<Uuid,int> result;for(int i=0;i<21;++i)result[stock(unsigned(i))]=i;
        for(const auto& [text,state]:std::initializer_list<std::pair<const char*,int>>{
            {"15468e00-3400-bb66-cecc-646d7c14458e",0},{"370f3a20-6ca6-9971-848c-9a01bc42ae3c",0},{"42b46214-4b44-79ae-deb8-0df61424ff4b",0},{"f22fed8b-a5ed-2c93-64d5-bdd8b93c889f",0},
            {"f5fc7433-043d-e819-8298-f519a119b688",1},{"d60c41d2-7c24-7074-d3fa-6101cea22a51",1},{"85995026-eade-5d78-d364-94a64512cb66",2},{"33339176-7ddc-9397-94a4-bf3403cbc8f5",1},{"1ab1b236-cd08-21e6-0cbc-0d923fc6eca2",2},{"b1709c8d-ecd3-54a1-4f28-d55ac0840782",3},{"1c7600d6-661f-b87b-efe2-d7421eb93c86",4}})result[*session::parse_uuid(text)]=state;
        return result;
    }();
    auto found=map.find(id);if(found==map.end())return -1;int state=found->second;
    if(underwater){if(state==15)return 21;if(state==13 || state==14)return 22;if(state==12)return 23;if(state==11)return 24;}return state;
}
void Controller::configure(const session::AnimationOverrideView::Set* set) {
    const auto id=set?set->folder:std::string{};
    if(id!=set_){set_=id;selected_={};dirty_=true;}
    override_sits_=set && set->override_sits;
    for(unsigned i=0;i<25;++i){states_[i]={};states_[i].name=notecard::STATE_NAMES[i];}
    if(set)for(const auto& state:set->states){int i=notecard::stateIndex(state.name);if(i>=0)states_[i]=state;}
}
void Controller::cycle(int direction){cycle_request_=direction<0?-1:1;}
void Controller::reset(){active_=retiring_=typing_={};pending_stops_.clear();stopped_stock_.clear();state_=0;active_state_=-1;echoed_=false;dirty_=true;}
void Controller::play(unsigned index){if(state_>=0){selected_[state_]=index;play_request_=true;}}
void Controller::update(const Context& context,double now,const Ready& ready,const Request& request) {
    const auto stop=[&](Uuid& id){if(id!=Uuid{} && !request(id,false))pending_stops_.insert(id);id={};};
    if(!context.online)return; // Keep ownership through a teleport or a temporarily missing avatar snapshot.
    // A stop refused during a teleport or reconnect is retried; a lost stop leaves the override playing on the simulator.
    std::erase_if(pending_stops_,[&](const Uuid& id){return id==active_ || id==retiring_ || id==typing_ || request(id,false);});
    if(region_!=context.region){stop(active_);stop(retiring_);stop(typing_);state_=0;observed_.clear();stopped_stock_.clear();active_state_=-1;region_=context.region;dirty_=true;}
    std::map<Uuid,std::uint32_t> playing;
    if(context.animations)for(const auto& motion:context.animations->playing)playing[motion.id]=motion.sequence;
    const auto transient=[](int state){return state==7 || state==8 || state==9 || state==16 || state==17;};
    int next=state_;bool new_state=false,typing=false;std::uint32_t newest=0;
    for(const auto& [id,seq]:playing){const int state=state_for(id,context.below_water);if(state<0)continue;if(state==20){typing=true;continue;}
        if((!observed_.contains(id) || observed_[id]!=seq) && (!stopped_stock_.contains(id) || stopped_stock_[id]!=seq) && (!new_state || std::int32_t(seq-newest)>0)){next=state;newest=seq;new_state=true;}}
    if(context.seated)next=3;
    else if(next==3)next=context.airborne?15:0;
    if(!new_state && next!=0 && next!=20 && !context.seated){
        bool signaled=false;for(const auto& [id,seq]:playing)if(state_for(id,context.below_water)==next)signaled=true;
        if(!signaled && (active_==Uuid{} || transient(next)))next=context.airborne?15:0;
    }
    // Landing need not signal a new state (a stand that never stopped): settled ground contact ends falling and flying.
    if(!context.grounded || context.airborne || context.seated)ungrounded_=now;
    else if(!new_state && now-ungrounded_>=.25 && next>=10 && next!=16 && next!=17 && next!=18 && next!=19 && next!=20)next=0;
    // On a floor that moves, the simulator has a walking avatar at rest on alternate frames and signals stand and walk
    // in turn, many times a second. While the avatar is seen to travel, a stand does not end its walk or run; the
    // stand stays unseen, so it takes effect once the travel ends.
    const bool held=context.travelling && new_state && next==0 && (state_==1 || state_==2);
    if(held){next=state_;new_state=false;}
    if(context.below_water){if(next==15)next=21;else if(next==13 || next==14)next=22;else if(next==12)next=23;else if(next==11)next=24;}
    else if(next>=21){constexpr int dry[]{15,13,12,11};next=dry[next-21];}
    observed_=playing;
    if(held)std::erase_if(observed_,[&](const auto& item){return state_for(item.first,context.below_water)==0;});
    // Restart a stock animation only where this controller stopped it. Starting any other makes it a viewer request
    // that the simulator never ends, such as a falldown that outlives the landing.
    const auto restore=[&](int state) {
        if(state<0 || state==10 || transient(state))return;
        const auto id=stock(unsigned(state));const auto found=stopped_stock_.find(id);
        if(found!=stopped_stock_.end() && !playing.contains(id) && request(id,true))stopped_stock_.erase(found);
    };
    if(!enabled_ || set_.empty()){
        if(active_!=Uuid{} || retiring_!=Uuid{}){stop(active_);stop(retiring_);restore(next);}
        stop(typing_);state_=next;active_state_=-1;dirty_=false;return;
    }
    const bool had_override=active_!=Uuid{};
    const bool changed=next!=state_ || dirty_ || (new_state && transient(next));state_=next;dirty_=false;
    suppressed_=state_==3 && context.scripted_sit && !override_sits_;
    if(changed || suppressed_){stop(active_);stop(retiring_);active_state_=-1;echoed_=false;deadline_=now+states_[state_].seconds;
        auto& state=states_[state_];if(changed && state.randomize_on_start && !state.animations.empty())selected_[state_]=unsigned(random_()%state.animations.size());}
    // Typing is a separate layer and never resets the locomotion cycle.
    auto& type=states_[20];
    if(!typing || type.animations.empty())stop(typing_);
    else if(typing_==Uuid{}){auto id=session::parse_uuid(type.animations[selected_[20]%type.animations.size()].asset);if(id && ready(*id) && request(*id,true)){typing_=*id;}}
    auto& state=states_[state_];
    if(suppressed_ || state.animations.empty()){stop(active_);stop(retiring_);if(had_override && !suppressed_)restore(state_);return;}
    auto& index=selected_[state_];index%=unsigned(state.animations.size());
    const bool airborne_stand=state_==0 && context.airborne;
    if(airborne_stand){deadline_=now+state.seconds;return;}
    if(active_!=Uuid{} && playing.contains(active_))echoed_=true;
    if(retiring_!=Uuid{} && playing.contains(active_) && ready(active_))stop(retiring_);
    const bool ended=active_!=Uuid{} && echoed_ && !playing.contains(active_);
    const auto chosen=session::parse_uuid(state.animations[index].asset);
    bool cycle=cycle_request_!=0 || (active_!=Uuid{} && chosen && *chosen==active_ && state.cycle && state.animations.size()>1 && (now>=deadline_ || (ended && state_==0)));
    if(retiring_!=Uuid{})cycle=false;
    if(cycle){if(state.randomize && state.animations.size()>1)index=(index+1+unsigned(random_()%(state.animations.size()-1)))%unsigned(state.animations.size());
        else index=(index+unsigned(state.animations.size())+(cycle_request_<0?-1:1))%unsigned(state.animations.size());}
    const auto id=session::parse_uuid(state.animations[index].asset);
    if(id && ready(*id) && (*id!=active_ || play_request_ || (ended && state_==0) || (!echoed_ && now-requested_>3))){
        if(request(*id,true)){if(active_!=*id){stop(retiring_);retiring_=active_;}active_=*id;active_state_=state_;echoed_=false;requested_=now;deadline_=now+state.seconds;}
    }
    // The stock ground sit stays: its presence in the simulator's list is the only sign that the avatar sits on the ground.
    if(!transient(state_) && state_!=4 && active_!=Uuid{} && playing.contains(active_) && ready(active_))for(const auto& [stock_id,seq]:playing)if(state_for(stock_id,context.below_water)==state_ && (!stopped_stock_.contains(stock_id) || stopped_stock_[stock_id]!=seq))if(request(stock_id,false))stopped_stock_[stock_id]=seq;
    cycle_request_=0;play_request_=false;
}
}
