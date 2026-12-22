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
    states_={};always_.clear();
    const auto assets=[](const std::vector<session::AnimationOverrideView::Animation>& animations){std::vector<Uuid> out;for(const auto& a:animations)if(auto id=session::parse_uuid(a.asset);id && *id!=Uuid{} && std::find(out.begin(),out.end(),*id)==out.end())out.push_back(*id);return out;};
    if(set)for(const auto& from:set->states) {
        const int i=notecard::stateIndex(from.name);if(i<0)continue;
        State state{from.cycle,from.randomize,from.randomize_on_start,from.seconds};
        for(const auto& step:from.steps)state.steps.push_back(assets(step.members));
        for(const auto& track:from.tracks) {
            Channel channel{track.folder,track.cycle,track.randomize,track.randomize,track.seconds};
            for(const auto& animation:track.animations)if(auto one=assets({animation});!one.empty())channel.steps.push_back(std::move(one));
            state.tracks.push_back(std::move(channel));
        }
        if(i<25){states_[i]=std::move(state);continue;}
        always_.push_back({"always",state.cycle,state.randomize,state.randomize_on_start,state.seconds,std::move(state.steps)});
        for(auto& track:state.tracks)always_.push_back(std::move(track));
    }
}
void Controller::cycle(int state,int direction) {
    if(state!=int(notecard::ALWAYS)){cycle_request_=direction<0?-1:1;return;}
    if(always_.empty() || always_[0].steps.empty())return;
    auto& p=playback_["always"];const auto count=unsigned(always_[0].steps.size());p.next=(p.index+count+(direction<0?-1:1))%count;p.changing=true;p.since=0;
}
void Controller::reset(){layers_.clear();active_group_.clear();retiring_group_.clear();playback_.clear();active_=retiring_=typing_={};pending_stops_.clear();stopped_stock_.clear();state_=0;active_state_=-1;echoed_=false;dirty_=true;}
void Controller::play(int state,unsigned index) {
    if(state==int(notecard::ALWAYS)){auto& p=playback_["always"];p.next=index;p.changing=true;p.since=0;}
    else if(state_>=0){selected_[state_]=index;play_request_=true;}
}
void Controller::update(const Context& context,double now,const Ready& ready,const Request& request) {
    if(!context.online)return; // Keep ownership through a teleport or a temporarily missing avatar snapshot.
    update_state(context,now,ready,request);update_layers(context,now,ready,request);
}
void Controller::update_layers(const Context& context,double now,const Ready& ready,const Request& request) {
    std::set<Uuid> wanted,playing;
    if(context.animations)for(const auto& motion:context.animations->playing)playing.insert(motion.id);
    for(auto& [key,p]:playback_)p.seen=false;
    const auto run=[&](const Channel& channel) {
        if(channel.steps.empty())return;
        auto& p=playback_[channel.key];const auto count=unsigned(channel.steps.size());p.seen=true;
        if(!p.running){p.running=true;if(channel.random_start && !p.changing)p.index=unsigned(random_()%count);p.deadline=now+channel.seconds;}
        p.index%=count;
        if(!p.changing && channel.cycle && count>1 && now>=p.deadline){p.next=(p.index+1+(channel.randomize?unsigned(random_()%(count-1)):0))%count;p.changing=true;p.since=now;}
        if(p.changing) {
            // The old step plays on until the next has downloaded, or has had five seconds to.
            p.next%=count;bool loaded=true;for(const auto& id:channel.steps[p.next])loaded=ready(id) && loaded;
            if(loaded || now-p.since>5){p.index=p.next;p.changing=false;p.deadline=now+channel.seconds;++changes_;}
        }
        wanted.insert(channel.steps[p.index].begin(),channel.steps[p.index].end());
    };
    if(enabled_ && !set_.empty()) {
        for(const auto& channel:always_)run(channel);
        if(layered_state_>=0)for(const auto& track:states_[layered_state_].tracks)run(track);
        if(typing_!=Uuid{}) {
            const auto& type=states_[20];const auto& step=type.steps[selected_[20]%type.steps.size()];wanted.insert(step.begin(),step.end());
            for(const auto& track:type.tracks)run(track);
        }
        wanted.insert(active_group_.begin(),active_group_.end());wanted.insert(retiring_group_.begin(),retiring_group_.end());
    }
    for(auto& [key,p]:playback_)if(!p.seen)p.running=false;
    // An animation can be a layer and the state's own at once: it is started once, and stopped when neither wants it.
    const auto own=[&](const Uuid& id){return id==active_ || id==retiring_ || id==typing_;};
    for(const auto& id:wanted) {
        auto it=layers_.find(id);
        if(it==layers_.end()) {
            if(own(id))layers_.emplace(id,Layer{now,true});
            else if(ready(id) && request(id,true)){layers_.emplace(id,Layer{now,false});++changes_;}
        }
        else if(playing.contains(id))it->second.echoed=true;
        else if(!it->second.echoed && now-it->second.requested>3 && request(id,true))it->second.requested=now;
    }
    std::erase_if(layers_,[&](const auto& layer) {
        if(wanted.contains(layer.first))return false;
        if(!own(layer.first) && !request(layer.first,false))pending_stops_.insert(layer.first);
        ++changes_;return true;
    });
}
void Controller::update_state(const Context& context,double now,const Ready& ready,const Request& request) {
    const auto stop=[&](Uuid& id){if(id!=Uuid{} && !layers_.contains(id) && !request(id,false))pending_stops_.insert(id);id={};};
    const auto retire=[&]{stop(retiring_);retiring_group_.clear();};
    const auto clear=[&]{stop(active_);active_group_.clear();retire();};
    layered_state_=-1;
    // A stop refused during a teleport or reconnect is retried; a lost stop leaves the override playing on the simulator.
    std::erase_if(pending_stops_,[&](const Uuid& id){return id==active_ || id==retiring_ || id==typing_ || layers_.contains(id) || request(id,false);});
    if(region_!=context.region){clear();stop(typing_);for(auto& [id,layer]:layers_)layer={now-10,false};state_=0;observed_.clear();stopped_stock_.clear();active_state_=-1;region_=context.region;dirty_=true;}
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
        if(active_!=Uuid{} || retiring_!=Uuid{}){clear();restore(next);}
        stop(typing_);state_=next;active_state_=-1;dirty_=false;return;
    }
    const bool had_override=active_!=Uuid{};
    const bool changed=next!=state_ || dirty_ || (new_state && transient(next));state_=next;dirty_=false;
    suppressed_=state_==3 && context.scripted_sit && !override_sits_;
    if(changed || suppressed_){clear();active_state_=-1;echoed_=false;deadline_=now+states_[state_].seconds;
        auto& state=states_[state_];if(changed && state.randomize_on_start && !state.steps.empty())selected_[state_]=unsigned(random_()%state.steps.size());}
    // Typing is a separate layer and never resets the locomotion cycle.
    auto& type=states_[20];
    if(!typing || type.steps.empty())stop(typing_);
    else if(typing_==Uuid{}){const auto& step=type.steps[selected_[20]%type.steps.size()];if(!step.empty() && ready(step[0]) && request(step[0],true))typing_=step[0];}
    auto& state=states_[state_];
    const bool airborne_stand=state_==0 && context.airborne;
    if(!suppressed_ && !airborne_stand)layered_state_=state_;
    if(suppressed_ || state.steps.empty()){clear();if(had_override && !suppressed_)restore(state_);return;}
    auto& index=selected_[state_];index%=unsigned(state.steps.size());
    if(airborne_stand){deadline_=now+state.seconds;return;}
    if(active_!=Uuid{} && playing.contains(active_))echoed_=true;
    if(retiring_!=Uuid{} && playing.contains(active_) && ready(active_))retire();
    // A group has ended when none of it plays.
    const bool ended=active_!=Uuid{} && echoed_ && !playing.contains(active_) && std::none_of(active_group_.begin(),active_group_.end(),[&](const Uuid& id){return playing.contains(id);});
    const auto lead=[&]{const auto& step=state.steps[index];return step.empty()?std::optional<Uuid>{}:std::optional<Uuid>{step[0]};};
    const auto chosen=lead();
    bool cycle=cycle_request_!=0 || (active_!=Uuid{} && chosen && *chosen==active_ && state.cycle && state.steps.size()>1 && (now>=deadline_ || (ended && state_==0)));
    if(retiring_!=Uuid{})cycle=false;
    if(cycle){if(state.randomize && state.steps.size()>1)index=(index+1+unsigned(random_()%(state.steps.size()-1)))%unsigned(state.steps.size());
        else index=(index+unsigned(state.steps.size())+(cycle_request_<0?-1:1))%unsigned(state.steps.size());}
    const auto id=lead();
    if(id && ready(*id) && (*id!=active_ || play_request_ || (ended && state_==0) || (!echoed_ && now-requested_>3))){
        // One a layer already plays goes on rather than starting over.
        const bool going=*id!=active_ && !play_request_ && layers_.contains(*id) && playing.contains(*id);
        if(going || request(*id,true)){
            if(active_!=*id){retire();retiring_=active_;retiring_group_=std::move(active_group_);active_group_.clear();}
            else if(ended || play_request_)for(const auto& member:active_group_)if(!playing.contains(member))layers_.erase(member);
            active_=*id;active_state_=state_;echoed_=false;requested_=now;deadline_=now+state.seconds;}
    }
    if(id && *id==active_)active_group_.assign(state.steps[index].begin()+1,state.steps[index].end());
    // The stock ground sit stays: its presence in the simulator's list is the only sign that the avatar sits on the ground.
    if(!transient(state_) && state_!=4 && active_!=Uuid{} && playing.contains(active_) && ready(active_))for(const auto& [stock_id,seq]:playing)if(state_for(stock_id,context.below_water)==state_ && (!stopped_stock_.contains(stock_id) || stopped_stock_[stock_id]!=seq))if(request(stock_id,false))stopped_stock_[stock_id]=seq;
    cycle_request_=0;play_request_=false;
}
}
