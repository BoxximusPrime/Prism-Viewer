// environment::Control (doc/environment-ui.md): the edit and local layers, settings assets fetched on threads of their
// own, the settings item list, and saving, making and sharing settings through the session.
#include "environment_control.h"
#include "session.h"
#include "user_prefs.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <set>

namespace prism::environment {
namespace {
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr std::uint32_t copy_right=0x8000,modify_right=0x4000,transfer_right=0x2000; // bits of an item's masks

std::string fetch_error(const session::HttpResult& result) {
    switch (result.error) {
    case session::HttpError::status: return "The asset server answered "+std::to_string(result.status);
    case session::HttpError::timeout: return "The asset server did not answer in time";
    case session::HttpError::not_ready: return "The region's asset service is not ready";
    case session::HttpError::capability_unavailable: return "The region offers no asset service";
    case session::HttpError::too_large: return "The asset is too large";
    case session::HttpError::cancelled: return "Cancelled";
    default: return "The asset could not be fetched";
    }
}
// A sky or water as drawn, made to hold still: a texture blend under way ends where it was going.
std::shared_ptr<const Sky> still(const Sky& drawn) {
    auto sky=std::make_shared<Sky>(drawn);
    if (sky->texture_blend>=.5f) sky->textures=sky->next;
    sky->next={};sky->texture_blend=0;sky->fading_probe_ambiance=0;
    return sky;
}
std::shared_ptr<const Water> still(const Water& drawn) {
    auto water=std::make_shared<Water>(drawn);
    if (water->texture_blend>=.5f) water->textures=water->next;
    water->next={};water->texture_blend=0;
    return water;
}
// Names compared without case (ASCII letters only; other bytes as they are).
int compare_folded(std::string_view a,std::string_view b) {
    const auto fold=[](char c){const auto u=static_cast<unsigned char>(c);return u>='A' && u<='Z' ? u+32 : u;};
    for (std::size_t i=0;i<a.size() && i<b.size();++i) if (const int x=fold(a[i]),y=fold(b[i]);x!=y) return x<y ? -1 : 1;
    return a.size()<b.size() ? -1 : a.size()>b.size() ? 1 : 0;
}
// A name as an item can have it: at most 63 bytes, cut where a character starts (Inventory::rename refuses a longer one).
std::string item_name(std::string name) {
    if (name.size()>63) {std::size_t end=63;while (end && (static_cast<unsigned char>(name[end])&0xc0)==0x80) --end;name.resize(end);}
    return name;
}
std::string_view kind_key(Kind kind) {return kind==Kind::sky ? "sky" : kind==Kind::water ? "water" : "day";}
}

std::string_view kind_name(Kind kind) {return kind==Kind::sky ? "Sky" : kind==Kind::water ? "Water" : "Day";}

std::optional<Kind> item_kind(const session::InventoryItem& item) {
    if (item.type!="56" && item.type!="settings") return std::nullopt;
    if (!item.inventory_type.empty() && item.inventory_type!="25" && item.inventory_type!="settings") return std::nullopt;
    switch (item.flags&0xff) {
    case 0: return Kind::sky;
    case 1: return Kind::water;
    case 2: return Kind::day;
    default: return std::nullopt;
    }
}

std::string_view source_name(Shown::Source source) {
    switch (source) {
    case Shown::Source::edit: return "Editing";
    case Shown::Source::local: return "Personal";
    case Shown::Source::preset: return "Preset";
    case Shown::Source::parcel: return "Parcel";
    case Shown::Source::region: return "Region";
    case Shown::Source::default_day: case Shown::Source::midday: return "Default";
    case Shown::Source::script: return "Object";
    default: return "";
    }
}

struct Control::Pending {
    using Job=std::function<void(std::stop_token)>;
    // What a thread brings back: an asset, or the result of a save.
    struct Done { std::uint64_t epoch=0; session::Uuid asset{}; Asset value; std::optional<Result> result; };
    // An asset to become the local layer once it arrives; only the latest asked for is kept.
    struct Apply {
        session::Uuid asset{}; std::string name,item; float transition=0; std::optional<std::pair<std::int32_t,std::int32_t>> timing;
        std::shared_ptr<const Sky> sky; std::shared_ptr<const Water> water; // what goes with water or a sky alone, if known
    };
    // A new item the inventory is making: what to save into it, or for a copy the asset it comes with.
    struct Create { std::uint64_t ticket=0,inventory=0; std::optional<std::string> body; bool no_transfer=false,copied=false; std::string asset; };
    struct Change { std::uint64_t ticket=0,session=0; };
    // A save waiting for the server to take transfer from its item (`rights`, the inventory's ticket); name: the item's new one.
    struct Restrict { std::uint64_t ticket=0,rights=0; Result::Action action{}; std::string item; session::Uuid id{}; std::string body,name; };
    // An item's asset as last saved here, and the ones it had before, which the inventory goes on listing for a while.
    struct Saved { std::string asset; std::set<std::string> stale; };
    session::Session* session=nullptr;
    // One login: its inventory (a new one is a new login), and an epoch that drops what threads bring back late.
    std::shared_ptr<session::Inventory> inventory;
    std::uint64_t epoch=0,ticket=0;
    std::map<session::Uuid,Asset> assets;
    std::optional<Apply> waiting;
    std::optional<std::pair<std::string,Kind>> local_asset; // the asset the local layer came from, for keeping it
    std::vector<Create> creates;
    std::vector<Change> changes;
    std::vector<Restrict> restricts;
    std::map<std::uint64_t,Result::Action> saving; // the saves with a thread
    std::map<std::uint64_t,Result> results;
    std::map<std::string,Saved,std::less<>> saved;
    std::optional<std::uint64_t> arrivals; // the session's count of teleports when last looked
    bool restored=false,persist_dirty=false;
    bool unkept=false; // the local layer is the command line's: its going is not the person dropping what is kept
    Clock::time_point persist_at{};
    // The item list: the inventory's revision is read at most once a frame (its mutex is contended), and while it keeps
    // changing the list is rebuilt at most twice a second.
    ItemList list;
    std::map<std::string,std::size_t,std::less<>> index;
    std::uint64_t list_source=UINT64_MAX;
    bool list_checked=false,list_force=false;
    Clock::time_point list_built{};
    // At most four threads take jobs in turn; applies and saves go first.
    std::mutex mutex;
    std::condition_variable_any wake;
    std::deque<Job> jobs;
    std::vector<Done> done;
    unsigned idle=0;
    std::vector<std::jthread> threads; // last: joined before what the threads use goes

    void local_changed(bool keep) {if (keep) {persist_dirty=true;persist_at=Clock::now();}}
    void run(Job job,bool urgent) {
        std::lock_guard lock(mutex);
        if (urgent) jobs.push_front(std::move(job)); else jobs.push_back(std::move(job));
        if (idle==0 && threads.size()<4) threads.emplace_back([this](std::stop_token stop){work(stop);});
        wake.notify_one();
    }
    void work(std::stop_token stop) {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);++idle;
                const bool ready=wake.wait(lock,stop,[&]{return !jobs.empty();});
                --idle;
                if (!ready || stop.stop_requested()) return;
                job=std::move(jobs.front());jobs.pop_front();
            }
            job(stop);
        }
    }
    void post(Done value) {std::lock_guard lock(mutex);done.push_back(std::move(value));}
    void stop() {
        {std::lock_guard lock(mutex);jobs.clear();}
        for (auto& thread:threads) thread.request_stop();
        threads.clear();
        std::lock_guard lock(mutex);idle=0;
    }
    // The asset's entry, fetching it when it is not known (or failed before, with retry).
    Asset& want(const session::Uuid& id,bool urgent,bool retry) {
        if (const auto found=assets.find(id);found!=assets.end() && !(retry && found->second.failed)) return found->second;
        auto& entry=assets[id];entry=Asset{};
        run([this,session=session,id,epoch=epoch](std::stop_token stop) {
            Done out;out.epoch=epoch;out.asset=id;out.value.pending=false;
            // Before the region's capabilities arrive (just after login) the fetch can't be asked yet: wait for them.
            for (int attempt=0;;++attempt) {
                const auto result=session->settings_get(id,stop);
                if (stop.stop_requested()) return;
                if (result.error==session::HttpError::not_ready && attempt<60) {
                    std::mutex m;std::condition_variable_any pause;std::unique_lock lock(m);
                    pause.wait_for(lock,stop,500ms,[]{return false;});
                    continue;
                }
                if (result.error!=session::HttpError::none) {out.value.failed=true;out.value.error=fetch_error(result);break;}
                auto value=decode_llsd(result.body);
                auto settings=value ? read_settings(*value) : std::nullopt;
                if (!settings) {out.value.failed=true;out.value.error="Not a sky, water or day cycle Prism can read";break;}
                out.value.settings=std::move(settings);out.value.value=std::make_shared<const llsd::Value>(std::move(*value));
                break;
            }
            post(std::move(out));
        },urgent);
        return entry;
    }
    static std::string unsaved(Result::Action action,std::string error) {
        return action==Result::Action::create ? "The item was made, but its settings were not saved: "+error : error;
    }
    void save(std::uint64_t number,Result::Action action,std::string item,const session::Uuid& id,std::string body) {
        saving[number]=action;
        run([this,session=session,number,action,item=std::move(item),id,body=std::move(body),epoch=epoch](std::stop_token stop) {
            const auto saved=session->save_settings(session::Uuid{},id,body,stop);
            Done out;out.epoch=epoch;
            std::string error;
            if (!saved.saved) error=unsaved(action,saved.failure.empty() ? "The settings could not be saved" : saved.failure);
            out.result=Result{action,number,saved.saved,std::move(error),item,
                saved.saved && saved.asset!=session::Uuid{} ? session::inventory_uuid(saved.asset) : std::string()};
            post(std::move(out));
        },true);
    }
    void answer(Result result) {
        results[result.ticket]=std::move(result);
        while (results.size()>256) results.erase(results.begin()); // ones nobody asked for
    }
    // What a save's thread brought back: the item list has the new asset at once, not when its folder is fetched again.
    void finish(Result result) {
        saving.erase(result.ticket);
        if (result.ok && !result.asset.empty()) {
            auto& known=saved[result.item];
            if (!known.asset.empty()) known.stale.insert(known.asset);
            if (const auto found=index.find(result.item);found!=index.end())
                if (auto& listed=list.items[found->second].asset;listed!=result.asset) {known.stale.insert(listed);listed=result.asset;++list.revision;}
            known.stale.erase(result.asset);known.asset=result.asset;
        }
        answer(std::move(result));
    }
    // The asset to list for an item the inventory has with `asset`: the saved one until the inventory has caught up.
    void newest(const std::string& item,std::string& asset) {
        const auto found=saved.find(item);
        if (found==saved.end()) return;
        auto& [latest,stale]=found->second;
        if (stale.empty() && asset!=latest) stale.insert(asset); // not listed yet when it was saved
        if (stale.contains(asset)) asset=latest; else saved.erase(found);
    }
    // Saves settings into an item, and its new name when there is one. Ones that can't be given on take transfer from the
    // item first, as the old viewer does; unlike there the save waits for the server to have done it, and fails if it doesn't.
    void write(std::uint64_t number,Result::Action action,std::string item,const session::Uuid& id,std::string body,std::string name,bool no_transfer) {
        Restrict save{number,0,action,std::move(item),id,std::move(body),std::move(name)};
        if (no_transfer) {
            const auto rights=inventory->restrict_item(save.item,transfer_right);
            if (!rights) {restricted(std::move(save),false);return;}
            if (*rights) {save.rights=*rights;restricts.push_back(std::move(save));return;}
        }
        restricted(std::move(save),true);
    }
    void restricted(Restrict value,bool ok) {
        if (!ok) {answer({value.action,value.ticket,false,unsaved(value.action,"The item could not be made no transfer"),std::move(value.item),{}});return;}
        if (!value.name.empty()) inventory->rename(value.item,std::move(value.name));
        save(value.ticket,value.action,std::move(value.item),value.id,std::move(value.body));
    }
    // Where an item saved as a new one from `source` goes: beside it. Empty (the inventory then takes the Settings folder,
    // else My Inventory) with no source, or one in the Library, the Marketplace listings or the trash.
    std::string folder_beside(const std::string& source) const {
        const auto parent=source.empty() ? std::nullopt : inventory->parent_of(source);
        if (!parent || !inventory->can_create(*parent)) return {};
        auto above=*parent;
        for (int depth=0;depth<128 && !above.empty();++depth) {
            if (inventory->folder_type(above)==53) return {};
            above=inventory->parent_of(above).value_or(std::string());
        }
        return *parent;
    }
};

Control::Control() : pending_(std::make_unique<Pending>()) {
    shared_after_teleport_=UserPrefs::Get("environment.shared_after_teleport",true);
    keep_after_relog_=UserPrefs::Get("environment.keep_after_relog",false);
}

Control::~Control() {
    if (pending_->persist_dirty) persist_local();
    pending_->stop();
}

void Control::set_session(session::Session* session) {
    if (session==session_) return;
    pending_->stop();
    forget_login();
    session_=session;pending_->session=session;
}

void Control::forget_login() {
    auto& p=*pending_;
    // A personal environment does not outlive its login: it is kept (Keep my environment after relog) and the next
    // login brings it back. Logging out is not the person dropping it, so what is kept stays.
    if (p.persist_dirty) persist_local();
    if (p.inventory && local_) {local_.reset();p.unkept=false;if (!edit_) release_transition_=0;}
    if (p.inventory) {clear_scripted();scripted_before_.reset();}
    // Every ticket is answered, or its window would wait for good: saves already done as they went, the rest as failed.
    std::vector<Pending::Done> done;
    {std::lock_guard lock(p.mutex);p.jobs.clear();done.swap(p.done);}
    for (auto& entry:done) if (entry.epoch==p.epoch && entry.result) p.finish(std::move(*entry.result));
    const auto ended=[&](std::uint64_t ticket,Result::Action action) {p.answer({action,ticket,false,"The login ended before this finished",{},{}});};
    for (const auto& [ticket,action]:std::exchange(p.saving,{})) ended(ticket,action);
    for (const auto& c:p.creates) ended(c.ticket,Result::Action::create);
    for (const auto& c:p.restricts) ended(c.ticket,c.action);
    for (const auto& c:p.changes) ended(c.ticket,Result::Action::shared);
    ++p.epoch;
    p.inventory.reset();p.assets.clear();p.waiting.reset();p.local_asset.reset();
    p.creates.clear();p.changes.clear();p.restricts.clear();p.saved.clear();
    p.arrivals.reset();p.restored=false;p.persist_dirty=false;
    p.index.clear();p.list_source=UINT64_MAX;
    if (!p.list.items.empty() || p.list.complete) {p.list.items.clear();p.list.complete=false;++p.list.revision;}
}

void Control::update() {
    auto& p=*pending_;
    p.list_checked=false;
    if (session_) if (auto inventory=session_->inventory();inventory!=p.inventory) {forget_login();p.inventory=std::move(inventory);}
    std::vector<Pending::Done> done;
    {std::lock_guard lock(p.mutex);done.swap(p.done);}
    for (auto& entry:done) {
        if (entry.epoch!=p.epoch) continue;
        if (entry.result) {p.finish(std::move(*entry.result));continue;}
        p.assets[entry.asset]=std::move(entry.value);
    }
    if (!done.empty()) apply_waiting();
    if (!session_ || !p.inventory) return;
    for (auto c=p.creates.begin();c!=p.creates.end();) {
        auto id=p.inventory->created_item(c->inventory);
        if (!id) {++c;continue;}
        const auto parsed=session::parse_uuid(*id);
        if (!parsed) p.answer({Result::Action::create,c->ticket,false,c->copied ? "The item could not be copied" : "The item could not be made",{},{}});
        else {
            // As the old viewer: anyone may copy a settings item it makes (the server allows that only with transfer).
            if (!c->copied && !c->no_transfer) p.inventory->set_everyone_mask(*id,copy_right);
            if (c->body) p.write(c->ticket,Result::Action::create,*id,*parsed,std::move(*c->body),{},c->no_transfer);
            else {
                if (const auto record=p.inventory->item_record(*id);record && !record->asset.empty()) c->asset=record->asset;
                p.answer({Result::Action::create,c->ticket,true,{},*id,std::move(c->asset)});
            }
        }
        p.list_force=true;
        c=p.creates.erase(c);
    }
    for (auto r=p.restricts.begin();r!=p.restricts.end();) {
        const auto taken=p.inventory->rights_taken(r->rights);
        if (!taken) {++r;continue;}
        auto save=std::move(*r);r=p.restricts.erase(r);
        p.restricted(std::move(save),*taken);
    }
    for (auto c=p.changes.begin();c!=p.changes.end();) {
        auto answer=session_->environment_change_result(c->session);
        if (!answer) {++c;continue;}
        p.answer({Result::Action::shared,c->ticket,answer->empty(),std::move(*answer),{},{}});
        c=p.changes.erase(c);
    }
    if (!std::exchange(p.restored,true) && keep_after_relog_) restore_local();
    // Arriving from a teleport goes back to the shared environment (the old viewer's SwitchToSharedEnvAfterTeleport);
    // after one that failed the agent, and the person's environment, stay as they were.
    const auto arrivals=session_->teleport_arrivals();
    if (const auto before=std::exchange(p.arrivals,arrivals);before && arrivals>*before && shared_after_teleport_) {
        clear_local(5);
        // Locked, the script's sky is not the person's to lose; what unlocking puts back is.
        scripted_before_.reset();
        if (shared_listener_) shared_listener_();
    }
    if (p.persist_dirty && Clock::now()-p.persist_at>2s) persist_local();
}

void Control::set_edit(Layer layer) {layer.revision=next_revision();edit_=std::move(layer);}

void Control::clear_edit(float transition) {
    if (!edit_) return;
    edit_.reset();
    if (scripted_) {scripted_->revision=next_revision();scripted_->transition=transition;}
    else if (local_ && !local_suppressed_) {local_->revision=next_revision();local_->transition=transition;}
    else release_transition_=transition;
}

void Control::set_scripted(Layer layer) {layer.revision=next_revision();scripted_=std::move(layer);}

void Control::clear_scripted(float transition) {
    if (!scripted_) return;
    scripted_.reset();
    if (edit_ && !locked_) return;
    if (local_ && !local_suppressed_) {local_->revision=next_revision();local_->transition=transition;}
    else release_transition_=transition;
}

void Control::lock(bool on) {
    if (on==locked_) return;
    locked_=on;
    if (on) {scripted_before_=scripted_;return;}
    if (auto before=std::exchange(scripted_before_,std::nullopt)) {
        // Untouched, it goes on without a break.
        if (!scripted_ || scripted_->revision!=before->revision) {before->transition=0;set_scripted(std::move(*before));}
    } else clear_scripted();
    apply_waiting();
}

Layer Control::drawn() const {
    Layer layer;
    if (shown_.sky) layer.sky=still(*shown_.sky);
    if (shown_.water) layer.water=still(*shown_.water);
    return layer;
}

Control::Picture Control::own_picture() const {
    if (!shown_.scripted) return {shown_.sky,shown_.water};
    const Layer* own=edit_ && !locked_ ? &*edit_ : local_ && !local_suppressed_ ? &*local_ : nullptr;
    return beneath_ ? beneath_(own) : Picture{};
}

void Control::set_local(Layer layer,bool notify) {
    auto& p=*pending_;
    if (notify && !locked_) scripted_.reset();
    const bool was=local_ && !local_suppressed_;
    layer.revision=next_revision();local_=std::move(layer);
    p.waiting.reset();p.local_asset.reset();p.unkept=!notify;
    if (!notify) return;
    p.local_changed(keep_after_relog_);
    if (!was) notify_local();
}

void Control::clear_local(float transition) {
    auto& p=*pending_;
    p.waiting.reset();
    if (!locked_) clear_scripted(transition);
    if (!local_) return;
    local_.reset();p.local_asset.reset();
    if (!edit_) release_transition_=transition;
    p.local_changed(keep_after_relog_ && !std::exchange(p.unkept,false));
}

void Control::set_local_suppressed(bool suppressed) {
    if (suppressed==std::exchange(local_suppressed_,suppressed) || !local_ || edit_) return;
    // Away and back at once, with no blend.
    if (suppressed) release_transition_=0; else local_->transition=0;
}

bool Control::apply_local(const Item& item) {return apply_asset(item.asset,item.name,item.id,0);}

bool Control::apply_local_asset(const std::string& asset,Kind,std::string name) {return apply_asset(asset,std::move(name),{},0);}

bool Control::apply_asset(const std::string& asset,std::string name,std::string item,float transition,std::optional<std::pair<std::int32_t,std::int32_t>> timing,
    std::shared_ptr<const Sky> sky,std::shared_ptr<const Water> water) {
    auto& p=*pending_;
    if (!session_ || !p.inventory) return false;
    const auto id=session::parse_uuid(asset);
    if (!id || *id==session::Uuid{}) return false;
    p.want(*id,true,true);
    p.waiting=Pending::Apply{*id,std::move(name),std::move(item),transition,timing,std::move(sky),std::move(water)};
    apply_waiting();
    return true;
}

void Control::apply_waiting() {
    auto& p=*pending_;
    if (!p.waiting || locked_) return;
    const auto found=p.assets.find(p.waiting->asset);
    if (found==p.assets.end() || found->second.pending) return;
    const auto apply=*std::exchange(p.waiting,std::nullopt);
    if (!found->second.settings) {apply_failure_={session::inventory_uuid(apply.asset),apply.name,found->second.error,apply_failure_.serial+1};return;}
    const auto& settings=*found->second.settings;
    Layer layer;layer.name=apply.name.empty() ? settings.name : apply.name;layer.item=apply.item;layer.transition=apply.transition;
    Kind kind=Kind::day;
    if (settings.day) {
        // A day keeps the shared day's length and offset, whatever is drawn; else the personal day's, else 4 h and 16 h.
        layer.day=settings.day;
        const auto land=shared();const auto& environment=land.parcel ? land.parcel : land.region;
        if (apply.timing) {layer.day_length=apply.timing->first;layer.day_offset=apply.timing->second;}
        else if (environment && environment->day_length>0) {layer.day_length=environment->day_length;layer.day_offset=environment->day_offset;}
        else if (local_ && local_->day) {layer.day_length=local_->day_length;layer.day_offset=local_->day_offset;}
    } else {
        // A sky alone keeps the water drawn now, water alone the sky; a fixed personal layer drawn now, or under a
        // script's sky, gives its own.
        kind=settings.sky ? Kind::sky : Kind::water;
        const bool own=local_ && !edit_ && !local_suppressed_ && local_->fixed();
        const auto drawn=own_picture();
        layer.sky=settings.sky ? settings.sky : apply.sky ? apply.sky : own && local_->sky ? local_->sky : drawn.sky ? still(*drawn.sky) : std::make_shared<const Sky>(default_sky());
        layer.water=settings.water ? settings.water : apply.water ? apply.water : own && local_->water ? local_->water : drawn.water ? still(*drawn.water) : std::make_shared<const Water>(default_water());
    }
    set_local(std::move(layer));
    p.local_asset=std::pair{session::inventory_uuid(apply.asset),kind};
}

void Control::notify_local() {if (local_listener_) local_listener_();}

std::uint64_t Control::next_revision() {return ++revision_;}

void Control::set_shared_after_teleport(bool on) {
    shared_after_teleport_=on;
    UserPrefs::Save("environment.shared_after_teleport",on);
}

void Control::set_keep_after_relog(bool on) {
    if (on==keep_after_relog_) return;
    keep_after_relog_=on;
    UserPrefs::Save("environment.keep_after_relog",on);
    persist_local(); // the local layer now, or nothing kept
}

// environment.local, per account: the local layer as an asset (kind, name, day length and offset; with a sky alone the
// water that went with it, with water alone the sky), or as the settings themselves in notation (sky and water, or
// day), and the item it came from. Null when nothing is kept.
void Control::persist_local() {
    auto& p=*pending_;
    p.persist_dirty=false;
    if (!p.inventory || p.inventory->account_id().empty()) return;
    try {
        nlohmann::json value;
        if (keep_after_relog_ && local_) {
            value={{"name",local_->name},{"day_length",local_->day_length},{"day_offset",local_->day_offset}};
            if (!local_->item.empty()) value["item"]=local_->item;
            if (p.local_asset) {value["asset"]=p.local_asset->first;value["kind"]=kind_key(p.local_asset->second);}
            else if (local_->day) value["day"]=llsd::format_notation(write_day(*local_->day,local_->name,true));
            if (local_->sky && !(p.local_asset && p.local_asset->second==Kind::sky)) value["sky"]=llsd::format_notation(write_sky(*local_->sky,local_->name,true));
            if (local_->water && !(p.local_asset && p.local_asset->second==Kind::water)) value["water"]=llsd::format_notation(write_water(*local_->water,local_->name));
        }
        UserPrefs::SaveForAccount(p.inventory->account_id(),"environment.local",value);
    } catch (const std::exception&) {}
}

void Control::restore_local() {
    auto& p=*pending_;
    if (local_ || !p.inventory || p.inventory->account_id().empty()) return;
    try {
        const auto value=UserPrefs::GetForAccount(p.inventory->account_id(),"environment.local",nlohmann::json());
        if (!value.is_object()) return;
        const auto name=value.value("name",std::string()),item=value.value("item",std::string());
        const std::int32_t length=value.value("day_length",default_day_length),offset=value.value("day_offset",default_day_offset);
        const auto read=[&](const char* key)->std::optional<Settings> {
            const auto found=value.find(key);
            if (found==value.end() || !found->is_string()) return std::nullopt;
            const auto& text=found->get_ref<const std::string&>();
            const auto decoded=decode_llsd({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
            return decoded ? read_settings(*decoded) : std::nullopt;
        };
        const auto sky=read("sky"),water=read("water");
        // Brought back over 5 s, as the old viewer does at login.
        if (value.contains("asset")) {
            const bool day=value.value("kind",std::string())=="day";
            apply_asset(value.value("asset",std::string()),name,item,5,day ? std::optional(std::pair{length,offset}) : std::nullopt,sky ? sky->sky : nullptr,water ? water->water : nullptr);
            return;
        }
        Layer layer;layer.name=name;layer.item=item;layer.transition=5;
        if (const auto day=read("day");day && day->day) {layer.day=day->day;layer.day_length=length;layer.day_offset=offset;}
        else {
            if ((!sky || !sky->sky) && (!water || !water->water)) return;
            layer.sky=sky && sky->sky ? sky->sky : std::make_shared<const Sky>(default_sky());
            layer.water=water && water->water ? water->water : std::make_shared<const Water>(default_water());
        }
        set_local(std::move(layer));
    } catch (const nlohmann::json::exception&) {}
}

const Control::Asset* Control::asset(const std::string& asset_id,bool retry) {
    if (!session_ || !pending_->inventory) return nullptr;
    const auto id=session::parse_uuid(asset_id);
    if (!id || *id==session::Uuid{}) return nullptr;
    return &pending_->want(*id,false,retry);
}

const ItemList& Control::items() {
    auto& p=*pending_;
    if (!p.inventory || std::exchange(p.list_checked,true)) return p.list;
    const auto revision=p.inventory->revision();
    const auto now=Clock::now();
    if (revision==p.list_source || (p.list_source!=UINT64_MAX && !p.list_force && now-p.list_built<500ms)) return p.list;
    p.list_source=revision;p.list_built=now;p.list_force=false;
    auto listed=p.inventory->settings_items();
    std::vector<Item> items;items.reserve(listed.items.size());
    for (auto& entry:listed.items) {
        if (entry.trash) continue;
        const auto kind=item_kind(entry.item);
        if (!kind) continue;
        Item item;item.id=std::move(entry.item.id);item.asset=std::move(entry.item.asset);item.name=std::move(entry.item.name);item.folder=std::move(entry.folder);
        item.kind=*kind;item.library=entry.library;
        // The agent doesn't own Library items: what everyone may do counts, and they can always be copied.
        const auto mask=entry.library ? entry.item.everyone_mask|copy_right : entry.item.owner_mask;
        item.copy=(mask&copy_right)!=0;item.modify=(mask&modify_right)!=0;item.transfer=(mask&transfer_right)!=0;
        p.newest(item.id,item.asset);
        items.push_back(std::move(item));
    }
    std::sort(items.begin(),items.end(),[](const Item& a,const Item& b) {
        if (a.library!=b.library) return b.library;
        if (const int order=compare_folded(a.name,b.name)) return order<0;
        return a.name!=b.name ? a.name<b.name : a.id<b.id;
    });
    if (items!=p.list.items || listed.complete!=p.list.complete) {
        p.list.items=std::move(items);p.list.complete=listed.complete;++p.list.revision;
        p.index.clear();
        for (std::size_t i=0;i<p.list.items.size();++i) p.index.emplace(p.list.items[i].id,i);
    }
    return p.list;
}

const Item* Control::item(std::string_view id) {
    const auto& list=items();
    const auto found=pending_->index.find(id);
    return found==pending_->index.end() ? nullptr : &list.items[found->second];
}

Control::Shared Control::shared() const {
    if (!session_) return {};
    auto with_parcel=session_->region_environment(true);
    Shared out;out.revision=with_parcel.revision;
    if (with_parcel.source=="parcel") {
        out.parcel=std::move(with_parcel.value);
        auto region=session_->region_environment(false);
        out.region=std::move(region.value);out.region_source=std::move(region.source);
    } else {out.region=std::move(with_parcel.value);out.region_source=std::move(with_parcel.source);}
    return out;
}

bool Control::can_save() const {return session_ && session_->can_save_settings();}

bool Control::can_change_region() const {return session_ && session_->can_change_region_environment();}

std::uint64_t Control::save(const std::string& id,const llsd::Value& settings,std::string name) {
    auto& p=*pending_;
    if (!session_ || !p.inventory) return 0;
    const auto parsed=session::parse_uuid(id);
    if (!parsed || *parsed==session::Uuid{} || !can_save()) return 0;
    if (const auto* listed=item(id);listed && (listed->library || !listed->modify)) return 0;
    const auto ticket=++p.ticket;
    p.write(ticket,Result::Action::save,id,*parsed,format_asset(settings),item_name(std::move(name)),(settings_flags(settings)&no_transfer_flag)!=0);
    return ticket;
}

std::uint64_t Control::create(Kind kind,std::string name,std::string folder,std::optional<llsd::Value> settings,std::string source_item) {
    auto& p=*pending_;
    if (!session_ || !p.inventory || (settings && !can_save())) return 0;
    if (folder.empty()) folder=p.folder_beside(source_item);
    const auto source=source_item.empty() ? std::nullopt : p.inventory->item_record(source_item);
    const auto made=p.inventory->create_named_item(folder,kind==Kind::sky ? session::Inventory::NewItem::sky :
        kind==Kind::water ? session::Inventory::NewItem::water : session::Inventory::NewItem::day,std::move(name),source ? source->next_owner_mask : 0);
    if (!made) return 0;
    Pending::Create create{++p.ticket,made};
    if (settings) {create.body=format_asset(*settings);create.no_transfer=(settings_flags(*settings)&no_transfer_flag)!=0;}
    p.creates.push_back(std::move(create));
    return p.ticket;
}

std::uint64_t Control::copy(const std::string& id,std::string name) {
    auto& p=*pending_;
    if (!session_ || !p.inventory) return 0;
    const auto* listed=item(id);
    if (listed && !listed->copy) return 0;
    const auto made=p.inventory->copy_named_item(id,p.folder_beside(id),std::move(name));
    if (!made) return 0;
    Pending::Create create{++p.ticket,made};
    create.copied=true;if (listed) create.asset=listed->asset;
    p.creates.push_back(std::move(create));
    return p.ticket;
}

std::uint64_t Control::change_shared(SharedChange change) {
    auto& p=*pending_;
    if (!session_ || !p.inventory) return 0;
    session::Session::EnvironmentChange out;
    const bool region=change.target==SharedChange::Target::region;
    out.parcel=region ? -1 : change.parcel>=0 ? change.parcel : session_->agent_parcel();
    if (!region && out.parcel<0) return 0;
    out.reset=change.reset;out.track=change.track;
    if (change.item) {
        const auto asset=session::parse_uuid(change.item->asset);
        if (!asset || *asset==session::Uuid{}) return 0;
        out.asset=*asset;out.name=change.item->name;out.no_modify=!change.item->modify;out.no_transfer=!change.item->transfer;
    } else if (change.day) {
        out.name=change.day_name.empty() ? change.day->name : change.day_name;
        out.day_cycle=std::make_shared<const llsd::Value>(write_day(*change.day,out.name));
        if (change.day->source) {const auto flags=settings_flags(*change.day->source);out.no_modify=(flags&no_modify_flag)!=0;out.no_transfer=(flags&no_transfer_flag)!=0;}
    }
    out.no_modify|=change.no_modify;out.no_transfer|=change.no_transfer;
    out.day_length=change.day_length;out.day_offset=change.day_offset;
    if (region && change.altitudes) out.altitudes=*change.altitudes;
    if (!out.reset && !change.item && !change.day && !out.day_length && !out.day_offset && !out.altitudes) return 0;
    const auto sent=session_->change_environment(std::move(out));
    if (!sent) return 0;
    const auto ticket=++p.ticket;
    p.changes.push_back({ticket,sent});
    return ticket;
}

std::optional<Control::Result> Control::take_result(std::uint64_t ticket) {
    auto& results=pending_->results;
    const auto found=results.find(ticket);
    if (found==results.end()) return std::nullopt;
    auto out=std::move(found->second);results.erase(found);
    return out;
}
}
