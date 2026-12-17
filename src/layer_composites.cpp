#include "layer_composites.h"
#include "io_counters.h"
#include "asset_priority.h"
#include "wearable_asset.h"
#include <bit>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>

namespace prism::avatar {
namespace {
using Clock=std::chrono::steady_clock;
using TextureHandle=streaming::Handle<texture::Asset>;
// A wearable asset as the compositor takes it. Entries the asset leaves out take the type's default image.
std::optional<WornWearable> worn_wearable(std::string_view text,unsigned type) {
    const auto asset=session::parse_wearable(text);
    if(!asset || asset->type!=int(type))return {};
    WornWearable out;out.type=type;out.parameters=asset->parameters;
    for(const auto& [entry,image]:asset->textures)if(const auto id=session::parse_uuid(image))out.textures[entry]=*id;
    for(const auto& [entry,image]:session::default_wearable_textures(type))if(!out.textures.contains(entry))if(const auto id=session::parse_uuid(image))out.textures[entry]=*id;
    return out;
}
}
struct LayerComposites::State {
    std::shared_ptr<const AvatarDefinition> definition;
    std::filesystem::path content;
    Fetch fetch;
    std::array<std::uint32_t,11> slot_types{};
    std::array<unsigned,11> slot_sizes{};

    struct Wearable {
        enum class Phase { fetching, ready, failed } phase=Phase::fetching;
        WornWearable value;
        Clock::time_point retry{},used{};
    };
    std::map<session::Uuid,Wearable> wearables;

    std::optional<Edit> edit;
    unsigned resync_types=0; // slots whose saved edit now waits for the server's bake, from the next update
    struct Task {
        std::vector<WornItem> items;
        std::optional<Edit> edit;
        BakeSlot slot=BakeSlot::head;
        unsigned size=0;
        int priority=0;
        Clock::time_point started{};
        bool resolved=false;
        std::vector<WornWearable> wearables;
        unsigned unavailable=0;
        std::vector<session::Uuid> needed;
        std::map<session::Uuid,TextureHandle> handles;
        std::map<session::Uuid,std::shared_ptr<const texture::Image>> loaded;
        std::set<session::Uuid> failed;
        std::uint64_t job=0;        // the composite being drawn, 0 none
        bool job_settled=false;
        std::size_t composited_with=SIZE_MAX;
        Candidate result;
    };
    struct Slot {
        bool active=false;
        bool editing=false; // shows an edit in progress: kept however long it takes
        std::int32_t cof_at_change=-1;
        session::Uuid bake_at_change{};
        Clock::time_point changed_at{};
        std::shared_ptr<Task> task;
        std::uint64_t shown=0;
    };
    std::array<Slot,11> slots;
    std::map<Handle,std::shared_ptr<Task>> candidates;
    Handle next_handle=1;
    std::uint64_t next_job=1;

    // Shared with the worker.
    std::mutex mutex;
    std::condition_variable_any wake;
    std::deque<std::function<void(std::stop_token)>> jobs;
    struct Fetched { session::Uuid asset{}; std::optional<WornWearable> value; };
    struct Composited { std::uint64_t job=0; CompositeResult result; };
    std::vector<Fetched> fetched;
    std::vector<Composited> composited;
    // The worker's alone: the layer images, read when first drawn with.
    std::map<std::string,std::optional<LayerImage>,std::less<>> files;
    std::jthread worker;

    void post(std::function<void(std::stop_token)> job) {
        {std::lock_guard lock(mutex);jobs.push_back(std::move(job));}
        wake.notify_one();
    }
    void run(std::stop_token stop) {
        while(!stop.stop_requested()) {
            std::function<void(std::stop_token)> job;
            {
                std::unique_lock lock(mutex);
                // Idle for a minute: the layer images are not worth their memory.
                if(!wake.wait_for(lock,stop,std::chrono::seconds(60),[&]{return !jobs.empty();})) {
                    if(stop.stop_requested())return;
                    lock.unlock();files.clear();continue;
                }
                job=std::move(jobs.front());jobs.pop_front();
            }
            job(stop);
        }
    }
    const LayerImage* file(std::string_view name) {
        auto found=files.find(name);
        if(found==files.end()) {
            std::optional<LayerImage> image;
            // Layer images are plain file names from the definition, which refuses anything with a path in it.
            if(std::ifstream in(content/std::filesystem::path(name),std::ios::binary);in) {
                const std::vector<char> bytes{std::istreambuf_iterator<char>(in),{}};
                image=decode_tga({reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});
            }
            found=files.emplace(std::string(name),std::move(image)).first;
        }
        return found->second ? &*found->second : nullptr;
    }
    Wearable& wearable(const WornItem& item,Clock::time_point now) {
        auto [found,added]=wearables.try_emplace(item.asset);auto& entry=found->second;entry.used=now;
        if(added || (entry.phase==Wearable::Phase::failed && now>=entry.retry)) {
            entry.phase=Wearable::Phase::fetching;
            post([this,item](std::stop_token stop) {
                Fetched out;out.asset=item.asset;
                if(fetch && item.asset!=session::Uuid{}) {
                    const auto response=fetch(item.asset,item.type<=3,stop);
                    if(response.error==session::HttpError::none)out.value=worn_wearable({reinterpret_cast<const char*>(response.body.data()),response.body.size()},item.type);
                }
                std::lock_guard lock(mutex);fetched.push_back(std::move(out));
            });
        }
        return entry;
    }
    std::shared_ptr<Task> start(std::vector<WornItem> items,BakeSlot slot,unsigned size,int priority,Clock::time_point now,std::optional<Edit> with={}) {
        auto task=std::make_shared<Task>();task->items=std::move(items);task->slot=slot;task->size=size;task->priority=priority;task->started=now;task->edit=std::move(with);return task;
    }
    void advance(Task& task,const streaming::AssetClient& assets,Clock::time_point now) {
        if(task.result.final)return;
        if(task.started==Clock::time_point{})task.started=now;
        if(!task.resolved) {
            // The wearables first: without their parameters and texture ids there is nothing to draw.
            bool waiting=false;std::vector<WornWearable> ready;unsigned unavailable=0;
            for(const auto& item:task.items) {
                if(item.type>=32 || !(slot_types[unsigned(task.slot)] & (1u<<item.type)))continue;
                if(task.edit && item.asset==task.edit->asset && item.type==task.edit->type){ready.push_back(task.edit->value);continue;}
                const auto& entry=wearable(item,now);
                if(entry.phase==Wearable::Phase::fetching)waiting=true;
                else if(entry.phase==Wearable::Phase::ready)ready.push_back(entry.value);
                else ++unavailable;
            }
            if(waiting)return;
            task.wearables=std::move(ready);task.unavailable=unavailable;task.resolved=true;
            task.needed=composite_needs(*definition,task.wearables,task.slot).images;
        }
        if(!assets && !task.needed.empty())return;
        for(const auto& id:task.needed) {
            if(task.loaded.contains(id) || task.failed.contains(id))continue;
            auto& handle=task.handles[id];
            if(!handle)handle=assets.request_texture(id,{task.priority,task.size,texture::Sampling::exact});
            const auto asset=handle.snapshot();const auto status=asset.status();
            // The request went, not the image: counted as failed, the bake was made without that layer.
            if(status.failure==streaming::Failure::context_reset) {handle={};continue;}
            if(status.final()){if(asset.image)task.loaded[id]=asset.image;else task.failed.insert(id);}
            else if(!status.usable() && !status.needs_poll())task.failed.insert(id);
        }
        if(task.job)return;
        const bool settled=task.loaded.size()+task.failed.size()==task.needed.size();
        // Everything is here, or enough time has passed to show what is and there is more of it than last time.
        if(!settled && (now-task.started<std::chrono::milliseconds(1500) || task.loaded.size()==task.composited_with))return;
        task.job=next_job++;task.job_settled=settled;task.composited_with=task.loaded.size();
        post([this,job=task.job,wearables=task.wearables,loaded=task.loaded,slot=task.slot,size=task.size](std::stop_token stop) {
            if(stop.stop_requested())return;
            CompositeSources sources;
            sources.file=[this](std::string_view name){return file(name);};
            sources.image=[&](const session::Uuid& id) -> std::shared_ptr<const texture::Image> {const auto found=loaded.find(id);return found==loaded.end() ? nullptr : found->second;};
            Composited out;out.job=job;out.result=composite(*definition,wearables,slot,size,sources);
            std::lock_guard lock(mutex);composited.push_back(std::move(out));
        });
    }
    void finish(Task& task,CompositeResult&& result) {
        task.job=0;
        if(!result.image){task.result.state=Candidate::State::failed;task.result.final=true;}
        else {
            task.result.image=std::move(result.image);task.result.state=Candidate::State::ready;
            task.result.missing=result.missing+task.unavailable;task.result.invisible=result.invisible;
            ++task.result.revision;task.result.final=task.job_settled;
        }
        // The decoded textures were only needed to draw with.
        if(task.result.final){task.handles.clear();task.loaded.clear();}
    }
};
LayerComposites::LayerComposites(std::shared_ptr<const AvatarDefinition> definition,std::filesystem::path content,Fetch fetch):state_(std::make_unique<State>()) {
    auto& s=*state_;s.definition=std::move(definition);s.content=std::move(content);s.fetch=std::move(fetch);
    for(unsigned slot=0;slot<11;++slot) {
        s.slot_types[slot]=s.definition ? composite_wearables(*s.definition,BakeSlot(slot)) : 0;
        s.slot_sizes[slot]=1024;
        if(s.definition)for(const auto& set:s.definition->layer_sets)if(set.slot==slot)s.slot_sizes[slot]=std::clamp(std::bit_floor(set.width),16u,1024u);
    }
    s.worker=std::jthread([state=state_.get()](std::stop_token stop){counters::name_thread("Layer composites");state->run(stop);});
}
LayerComposites::~LayerComposites() {
    state_->worker.request_stop();state_->wake.notify_all();
    if(state_->worker.joinable())state_->worker.join();
}
session::Uuid LayerComposites::preview_id(BakeSlot slot) {
    return {'P','R','I','S','M',0xc0,'B','A','K','E',0,0,0,0,0,std::uint8_t(unsigned(slot)+1)};
}
void LayerComposites::set_worn(std::vector<WornItem> worn) {
    if(worn_known_ && worn!=worn_) {
        // The types whose list differs: an item added, removed, replaced or moved within its layers.
        for(unsigned type=0;type<32;++type) {
            const auto of=[&](const std::vector<WornItem>& list){std::vector<session::Uuid> out;for(const auto& item:list)if(item.type==type)out.push_back(item.asset);return out;};
            if(of(worn)!=of(worn_))changed_types_|=1u<<type;
        }
    }
    worn_=std::move(worn);worn_known_=true;
}
void LayerComposites::reset() {
    worn_.clear();worn_known_=false;changed_types_=0;
    for(auto& slot:state_->slots)slot={};
    for(auto& preview:previews_)if(preview.id!=session::Uuid{}){preview={};++revision_;}
}
void LayerComposites::update(const Self& self,const streaming::AssetClient& assets,std::chrono::steady_clock::time_point now) {
    auto& s=*state_;
    {
        std::vector<State::Fetched> fetched;std::vector<State::Composited> composited;
        {std::lock_guard lock(s.mutex);fetched.swap(s.fetched);composited.swap(s.composited);}
        for(auto& item:fetched)if(const auto found=s.wearables.find(item.asset);found!=s.wearables.end()) {
            auto& entry=found->second;
            if(item.value){entry.value=std::move(*item.value);entry.phase=State::Wearable::Phase::ready;}
            else {entry.phase=State::Wearable::Phase::failed;entry.retry=now+std::chrono::seconds(20);}
        }
        for(auto& done:composited) {
            for(auto& slot:s.slots)if(slot.task && slot.task->job==done.job)s.finish(*slot.task,std::move(done.result));
            for(auto& [handle,task]:s.candidates)if(task->job==done.job)s.finish(*task,std::move(done.result));
        }
    }
    if(changed_types_) {
        for(unsigned i=0;i<11;++i) {
            if(!(s.slot_types[i] & changed_types_))continue;
            auto& slot=s.slots[i];
            if(!slot.active){slot.active=true;slot.cof_at_change=self.appearance_cof;slot.bake_at_change=self.bakes[i];}
            slot.changed_at=now;slot.editing=s.edit && (s.slot_types[i] & (1u<<s.edit->type));
            // The picture already shown stays until the new one is drawn.
            slot.task=s.start(worn_,BakeSlot(i),s.slot_sizes[i],streaming::self_priority,now,slot.editing ? s.edit : std::nullopt);
        }
        changed_types_=0;
    }
    if(s.resync_types) {
        // A saved edit: from here it is an outfit change like any other, waiting for the bake of what was saved.
        for(unsigned i=0;i<11;++i)if((s.slot_types[i] & s.resync_types) && s.slots[i].active) {
            auto& slot=s.slots[i];slot.editing=false;slot.cof_at_change=self.appearance_cof;slot.bake_at_change=self.bakes[i];slot.changed_at=now;
        }
        s.resync_types=0;
    }
    for(unsigned i=0;i<11;++i) {
        auto& slot=s.slots[i];if(!slot.active)continue;
        s.advance(*slot.task,assets,now);
        if(const auto& result=slot.task->result;result.image && (slot.shown!=result.revision || previews_[i].image!=result.image)) {
            previews_[i].id=preview_id(BakeSlot(i));previews_[i].image=result.image;++previews_[i].revision;slot.shown=result.revision;++revision_;
        }
        // The server has baked this outfit (or, where it does not say which, the slot's bake changed): its bake takes over.
        // A preview nothing answers is given up after a while, so a bake that never comes cannot leave it up for good.
        const bool versions=self.appearance_cof>=0 && self.outfit_cof>=0;
        const bool baked=versions ? self.appearance_cof>slot.cof_at_change && self.appearance_cof>=self.outfit_cof : self.bakes[i]!=slot.bake_at_change;
        if(!slot.editing && (baked || now-slot.changed_at>std::chrono::seconds(90))) {
            slot={};
            if(previews_[i].id!=session::Uuid{}){previews_[i]={};++revision_;}
        }
    }
    for(auto& [handle,task]:s.candidates)s.advance(*task,assets,now);
    if(s.wearables.size()>256)std::erase_if(s.wearables,[&](const auto& entry) {
        return entry.second.phase!=State::Wearable::Phase::fetching && now-entry.second.used>std::chrono::minutes(2);
    });
}
LayerComposites::Handle LayerComposites::request(std::vector<WornItem> worn,BakeSlot slot,unsigned size) {
    auto& s=*state_;
    if(s.candidates.size()>=candidate_limit || unsigned(slot)>=11 || size<16 || size>2048 || (size & (size-1)))return 0;
    const auto handle=s.next_handle++;
    for(const auto& [other,task]:s.candidates)if(task->slot==slot && task->size==size && task->items==worn){s.candidates.emplace(handle,task);return handle;}
    s.candidates.emplace(handle,s.start(std::move(worn),slot,size,streaming::max_scene_priority,{}));
    return handle;
}
LayerComposites::Candidate LayerComposites::poll(Handle handle) const {
    const auto found=state_->candidates.find(handle);
    if(found==state_->candidates.end()){Candidate out;out.state=Candidate::State::failed;out.final=true;return out;}
    return found->second->result;
}
void LayerComposites::release(Handle handle) {state_->candidates.erase(handle);}
void LayerComposites::set_edit(Edit edit) {
    auto& s=*state_;
    if(s.edit && s.edit->asset==edit.asset && s.edit->type==edit.type && s.edit->value.parameters==edit.value.parameters && s.edit->value.textures==edit.value.textures)return;
    if(s.edit && edit.type<32 && s.edit->type<32)changed_types_|=1u<<s.edit->type;
    if(edit.type<32)changed_types_|=1u<<edit.type;
    s.edit=std::move(edit);
}
void LayerComposites::end_edit(bool saved) {
    auto& s=*state_;
    if(!s.edit)return;
    const auto type=s.edit->type;s.edit.reset();
    if(type>=32)return;
    if(saved){s.resync_types|=1u<<type;return;}
    for(unsigned i=0;i<11;++i)if(s.slot_types[i] & (1u<<type)) {
        s.slots[i]={};
        if(previews_[i].id!=session::Uuid{}){previews_[i]={};++revision_;}
    }
}
LayerComposites::Lookup LayerComposites::wearable(const WornItem& item) {
    Lookup out;
    if(item.asset==session::Uuid{} || item.type>=32){out.state=Lookup::State::failed;return out;}
    const auto& entry=state_->wearable(item,Clock::now());
    if(entry.phase==State::Wearable::Phase::ready){out.state=Lookup::State::ready;out.value=entry.value;}
    else if(entry.phase==State::Wearable::Phase::failed)out.state=Lookup::State::failed;
    return out;
}
}
