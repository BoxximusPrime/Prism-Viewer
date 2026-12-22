#include "rlv_wardrobe.h"
#include "session.h"
#include <algorithm>

namespace prism::rlv {
namespace {
using B=Behaviour;
using namespace std::chrono_literals;
// A locked attachment is put back once it has been off this long: sooner, and its scripts may not have been saved yet.
constexpr auto put_back_after=5s,put_back_again=20s;
constexpr unsigned put_back_tries=3,evict_tries=3;
constexpr auto put_back_stays=60s;    // on again for this long, and the tries count from none
constexpr auto arrive_wait=30s;       // after a teleport or a login: how long what was worn before may take to show
constexpr auto asked_wait=90s;        // what was asked for and never came is no longer counted on
constexpr auto over_wait=2s;          // nor, after this, what InventoryManager is done with and does not show
constexpr auto login_wait=20s;        // the longest commands wait for the folders
constexpr auto gift_wait=60s;
constexpr auto look_every=250ms,look_for_command=50ms;
constexpr std::size_t max_later=64,max_gifts=16,max_change=256;

bool about_wearing(B b) {return b<=B::detachallthis_except;}
bool is_object(const session::InventoryItem& item) {return item.type=="object" || item.type=="6";}
std::optional<ItemKind> kind_of(const session::InventoryItem& item) {
    if(is_object(item))return ItemKind::object;
    if(item.type=="clothing" || item.type=="5")return ItemKind::clothing;
    if(item.type=="bodypart" || item.type=="13")return ItemKind::body_part;
    return {};
}
std::uint8_t layer_of(const session::InventoryItem& item) {return std::uint8_t(item.flags&255);}
std::string_view place_name(const Worn& w) {return w.kind==ItemKind::object ? attachment_point_name(w.place) : clothing_layer_name(w.place);}
// As the viewer spells the points of data/avatar/avatar_lad.xml in its menus.
std::string point_label(std::uint8_t point) {
    if(point==40)return "Avatar Center";
    std::string out(attachment_point_name(point));
    for(std::size_t i=0;i<out.size();++i)if((!i || out[i-1]==' ') && out[i]>='a' && out[i]<='z')out[i]-=32;
    return point>=31 && point<=38 ? "HUD "+out : out;
}
constexpr std::string_view digit_layers[]={"gloves","jacket","pants","shirt","shoes","skirt","socks","underpants","undershirt","skin","eyes","hair","shape","alpha","tattoo","physics","universal"};
constexpr std::string_view listed_layers[]={"shape","skin","hair","eyes","shirt","pants","shoes","socks","jacket","gloves","undershirt","underpants","skirt","alpha","tattoo","physics","universal"};
constexpr std::uint8_t last_point=55;
}

// ---- What is forbidden

WearLocks::WearLocks(std::shared_ptr<const SharedTree> tree,const Outfit& outfit,std::span<const Entry> entries):tree_(std::move(tree)),folders_(tree_,outfit,entries) {
    const auto points=[](std::array<bool,64>& set,const Entry& e) {
        if(!e.has_option) {set.fill(true);return;}
        if(const auto point=attachment_point(e.option))set[*point]=true;
        else for(const auto p:attachment_group(e.option))set[p]=true;
    };
    const auto layers=[](std::array<bool,64>& set,const Entry& e) {
        if(!e.has_option)set.fill(true);
        else if(const auto layer=clothing_layer(e.option))set[*layer]=true;
    };
    for(const auto& e:entries)switch(e.behaviour) {
        case B::detach:
            if(e.has_option) {points(points_on_,e);points(points_off_,e);} // "locks it as it is now"
            else if(auto item=outfit.item_of ? outfit.item_of(e.object) : std::string();!item.empty())items_.insert(std::move(item));
            break;
        case B::addattach: points(points_on_,e);break;
        case B::remattach: points(points_off_,e);break;
        case B::addoutfit: layers(layers_on_,e);break;
        case B::remoutfit: layers(layers_off_,e);break;
        case B::sharedwear: shared_[0]=true;break;
        case B::sharedunwear: shared_[1]=true;break;
        case B::unsharedwear: shared_[2]=true;break;
        case B::unsharedunwear: shared_[3]=true;break;
        default: break;
    }
    keeps_=!items_.empty() || shared_[1] || shared_[3] || folders_.any() || std::ranges::find(points_off_,true)!=points_off_.end();
}
bool WearLocks::may_wear(std::string_view item,ItemKind kind,std::uint8_t place) const {
    if(!open(kind,place) || folders_.attach_locked(item))return false;
    return !(shared_[0] || shared_[2]) || !shared_[tree_ && tree_->shared(item) ? 0 : 2];
}
bool WearLocks::may_take_off(std::string_view item,ItemKind kind,std::uint8_t place) const {
    if((kind==ItemKind::object ? points_off_ : layers_off_)[place&63] || items_.contains(item) || folders_.detach_locked(item))return false;
    return !(shared_[1] || shared_[3]) || !shared_[tree_ && tree_->shared(item) ? 1 : 3];
}

// ---- Registering

Wardrobe::Wardrobe(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {
    for(const auto name:SharedTree::queries)engine_.on_query(name,[this](const Call& call) {look(true);return tree_->answer(call,outfit_);});
    for(const auto name:{"getattach","getoutfit","getattachnames","getaddattachnames","getremattachnames","getoutfitnames","getaddoutfitnames","getremoutfitnames"})
        engine_.on_query(name,[this](const Call& call) {look(true);return names(call);});
    for(const auto& command:wear_commands())engine_.on_force(command.name,[this,&command](const Call& call) {return force(command,call,true);});
    engine_.on_force("remoutfit",[this](const Call& call) {return strip(call);});
    engine_.on_force("detachme",[this](const Call& call) {return detach_me(call);});
    for(auto b=B::attachthis;b<=B::detachallthis_except;b=B(std::uint8_t(b)+1))
        engine_.on_add(b,[this](const Entry& entry) {look(true);return tree_known_ ? tree_->check(entry) : Result::ok;});
    // What the message picked before it changed a lock was asked for under the locks before.
    engine_.on_change([this](const Change& change) {if(about_wearing(change.entry.behaviour))flush();});
    engine_.on_message_end([this] {flush();});
}
bool Wardrobe::holds() const {
    if(!engine_.any())return false;
    for(auto b=B::detach;about_wearing(b);b=B(std::uint8_t(b)+1))if(engine_.present(b))return true;
    return false;
}

// ---- The copies

void Wardrobe::adopt(std::shared_ptr<const SharedTree> tree) {tree_=tree ? std::move(tree) : std::make_shared<const SharedTree>();}

// Takes the copies again where what they were made of has changed. For a command they are at most a twentieth of a second
// old, for a frame a quarter; a large #RLV, whose copy takes longer, is taken less often.
void Wardrobe::look(bool command) {
    // An object in a child prim says its first words when its root may be here and it is not: nothing the copies are made
    // of changes when it arrives, but what its item is does, and so its locks and what it asked for.
    const auto arrived=[&] {
        const auto known=[&](const Uuid& object) {return !item_of(object).empty();};
        bool any=std::ranges::any_of(unknown_,known);
        for(auto& l:later_)if(!l.known && known(l.call.object))any=l.known=true;
        if(any) {unknown_.clear();++looks_;}
    };
    auto* session=access_.session ? access_.session() : nullptr;
    const auto inventory=session ? session->inventory() : nullptr;
    if(!inventory) {
        const auto stand_in=!session && access_.stand_in ? access_.stand_in() : std::nullopt;
        tree_known_=!stand_in || stand_in->tree;attached_known_=stand_in.has_value();
        if(!stand_in) {
            if(!outfit_.all().empty() || tree_->exists()) {adopt({});outfit_={};attached_.clear();clothes_.clear();links_.clear();foreign_.clear();++looks_;}
            inventory_.reset();return;
        }
        const auto same=[](const Worn& a,const Worn& b) {return a.item==b.item && a.place==b.place && a.nostrip==b.nostrip;};
        const bool dressed=std::ranges::equal(outfit_.all(),stand_in->outfit->all(),same);
        if(stand_in->tree!=tree_ && (stand_in->tree || tree_->exists())) {adopt(stand_in->tree);++looks_;}
        if(!dressed) {
            ++looks_;clothes_.clear();attached_.clear();
            for(const auto& w:stand_in->outfit->all())if(w.kind==ItemKind::object)attached_.push_back({{},w.item,w.place});else clothes_.push_back(w);
        }
        outfit_=*stand_in->outfit;
        outfit_.item_of=[this](const Uuid& object) {return item_of(object);};
        arrived();return;
    }
    const auto before=Clock::now();
    if(command ? before-looked_<std::max<Clock::duration>(look_for_command,look_cost_*10) : before<next_look_)return;
    bool changed=false;
    const auto same_inventory=inventory_.lock()==inventory;
    if(!same_inventory) {inventory_=inventory;inventory_revision_=0;clothes_.clear();links_.clear();adopt({});tree_known_=false;changed=true;}
    auto attached=access_.attachments ? access_.attachments() : std::nullopt;
    attached_known_=attached.has_value();
    if(attached && *attached!=attached_) {attached_=std::move(*attached);changed=true;}
    if(const auto revision=inventory->revision();changed || revision!=inventory_revision_) {
        inventory_revision_=revision;++looks_;
        // Not known yet is not "not there": a path is only refused once all of #RLV is here. While a folder of it is
        // fetched again the copy before stands, or the locks on it would let go meanwhile.
        SharedSource source;const bool known=inventory->shared_folder(source);
        if(known || !tree_known_)adopt(std::make_shared<const SharedTree>(source));
        tree_known_|=known;
        std::set<std::string> worn;for(const auto& a:attached_)if(!a.item.empty())worn.insert(a.item);
        auto records=inventory->worn_records(worn);
        std::map<std::string_view,const session::Inventory::WornRecord*> of;for(const auto& r:records.items)of[r.item.id]=&r;
        Outfit outfit;foreign_.clear();
        for(const auto& a:attached_)if(!a.item.empty()) {
            const auto r=of.find(a.item);
            if(r==of.end())foreign_.insert(a.item);
            outfit.add({a.item,ItemKind::object,a.point,r!=of.end() && nostrip(r->second->item.name,r->second->folder)});
        }
        // The outfit folder is fetched again after every change to it; until it is here, what it held before stands.
        if(records.outfit) {
            links_=std::move(records.links);clothes_.clear();
            for(const auto& r:records.items)if(const auto kind=kind_of(r.item);r.linked && kind && *kind!=ItemKind::object)clothes_.push_back({r.item.id,*kind,layer_of(r.item),nostrip(r.item.name,r.folder)});
        }
        for(const auto& w:clothes_)outfit.add(w);
        outfit_=std::move(outfit);outfit_.item_of=[this](const Uuid& object) {return item_of(object);};
    }
    arrived();
    looked_=Clock::now();look_cost_=looked_-before;next_look_=looked_+std::max<Clock::duration>(look_every,look_cost_*50);
}
std::string Wardrobe::item_of(const Uuid& object) const {
    if(auto* session=access_.session ? access_.session() : nullptr;!session)if(const auto stand_in=access_.stand_in ? access_.stand_in() : std::nullopt)
        if(auto item=stand_in->outfit->item_of ? stand_in->outfit->item_of(object) : std::string();!item.empty())return item;
    const auto root=engine_.host().root ? engine_.host().root(object) : object;
    if(root!=Uuid{})if(const auto it=std::ranges::find(attached_,root,&Attached::object);it!=attached_.end())return it->item;
    // One that came off by itself is locked still, by its own entry too. It comes back as another object.
    if(const auto it=objects_.find(object);it!=objects_.end() && missing_.contains(it->second))return it->second;
    return {};
}
const WearLocks& Wardrobe::locks() {
    if(locks_revision_==engine_.revision() && locks_looks_==looks_)return locks_;
    locks_revision_=engine_.revision();locks_looks_=looks_;
    unknown_.clear();
    if(!holds()) {locks_={};objects_.clear();return locks_;}
    // Remembered for when it comes off: which item each object is.
    std::map<Uuid,std::string> objects;
    for(const auto& object:engine_.objects()) {
        auto item=item_of(object);
        if(item.empty()) {unknown_.push_back(object);if(const auto it=objects_.find(object);it!=objects_.end())item=it->second;}
        if(!item.empty())objects.emplace(object,std::move(item));
    }
    objects_=std::move(objects);
    Outfit outfit=outfit_;
    for(const auto& [item,m]:missing_)outfit.add({item,ItemKind::object,m.point,false});
    return locks_=WearLocks(tree_,outfit,engine_.entries());
}
// The locks as they were for what was asked before some of them were given. One lifted since binds nobody.
std::shared_ptr<const WearLocks> Wardrobe::locks_before(const Asker& asker) {
    if(asked_locks_ && asked_before_==asker.before && asked_revision_==engine_.revision() && asked_looks_==looks_)return asked_locks_;
    asked_before_=asker.before;asked_revision_=engine_.revision();asked_looks_=looks_;
    const auto& now=locks();
    if(!holds() || engine_.entries().back().serial<asker.before)return std::make_shared<const WearLocks>(now);
    std::vector<Entry> entries;for(const auto& e:engine_.entries())if(e.serial<asker.before)entries.push_back(e);
    return std::make_shared<const WearLocks>(tree_,outfit_,entries);
}

// ---- What may be done

bool Wardrobe::may_wear(const session::InventoryItem& item,std::uint8_t point,const Asker& asker) {
    const auto kind=kind_of(item);
    if(asker.returning || !kind || !holds())return true;
    look(true);
    const auto& locks=locks_for(asker);
    const auto place=*kind==ItemKind::object ? point : layer_of(item);
    if(!locks.may_wear(item.id,*kind,place))return false;
    // A body part is put on over the one of its kind, which must be free to go.
    if(*kind==ItemKind::body_part)for(const auto& w:outfit_.all())if(w.kind==*kind && w.place==place && w.item!=item.id && !locks.may_take_off(w))return false;
    if(*kind==ItemKind::object && !point && asker.plain && engine_.held(B::defaultwear) && std::ranges::any_of(outfit_.all(),[&](const Worn& w) {return w.kind==ItemKind::object && !locks.may_take_off(w);})) {
        const auto inventory=inventory_.lock();
        const auto folder=inventory ? inventory->name(item.parent) : std::nullopt;
        return point_in_name(item.name) || (folder && point_in_name(*folder));
    }
    return true;
}
bool Wardrobe::may_take_off(const session::InventoryItem& item,const Asker& asker) {
    const auto kind=kind_of(item);
    if(asker.returning || !kind || !holds())return true;
    look(true);
    const auto& locks=locks_for(asker);
    if(const auto* worn=outfit_.find(item.id))return locks.may_take_off(*worn);
    const auto missing=missing_.find(item.id);
    return locks.may_take_off(item.id,*kind,*kind!=ItemKind::object ? layer_of(item) : missing!=missing_.end() ? missing->second.point : std::uint8_t(0));
}
bool Wardrobe::may_wear(const std::string& id,std::uint8_t point,bool plain) {
    if(!holds())return true;
    auto* session=access_.session ? access_.session() : nullptr;const auto inventory=session ? session->inventory() : nullptr;if(!inventory)return true;
    auto item=inventory->attachment(id);if(!item)item=inventory->clothing(id);
    return !item || may_wear(*item,point,{.plain=plain});
}
bool Wardrobe::may_take_off(const std::string& id) {
    if(!holds())return true;
    auto* session=access_.session ? access_.session() : nullptr;const auto inventory=session ? session->inventory() : nullptr;if(!inventory)return true;
    auto item=inventory->attachment(id);if(!item)item=inventory->clothing(id);
    if(item)return may_take_off(*item,{});
    look(true);const auto* worn=outfit_.find(id);return !worn || locks().may_take_off(*worn);
}
bool Wardrobe::locked_on(const Uuid& object) {
    if(!holds())return false;
    look(false);
    const auto it=std::ranges::find(attached_,object,&Attached::object);
    if(it==attached_.end())return false;
    return !locks().may_take_off(it->item,ItemKind::object,it->point);
}
bool Wardrobe::may_let_go(const std::string& id) {
    if(!holds())return true;
    auto* session=access_.session ? access_.session() : nullptr;const auto inventory=session ? session->inventory() : nullptr;if(!inventory)return true;
    auto item=inventory->attachment(id);if(!item)item=inventory->clothing(id);
    if(!item || item->owner_mask&0x8000u)return true; // a copy goes
    look(true);hold_folders();
    const auto* worn=outfit_.find(item->id);
    return !inventory->item_held(item->id) && (!worn || locks().may_take_off(*worn));
}
void Wardrobe::sent(const std::string& item,bool on,std::uint8_t point,const Asker& asker) {sent_[item]={on,point,asker,now_};}
bool Wardrobe::returning(const Uuid& object) const {
    if(missing_.empty())return false;
    const auto it=objects_.find(object);return it!=objects_.end() && missing_.contains(it->second);
}

// ---- Queries

std::optional<std::string> Wardrobe::names(const Call& call) {
    std::array<bool,64> points{},layers{};
    for(const auto& a:attached_)points[a.point&63]=true;
    for(const auto& w:outfit_.all())if(w.kind!=ItemKind::object)layers[w.place&63]=true;
    points[0]=false;
    if(call.name=="getattach") {
        if(call.has_option && !call.option.empty()) {
            const auto point=attachment_point(call.option);if(!point)return {};
            return std::string(1,points[*point] ? '1' : '0');
        }
        std::string out;for(std::uint8_t p=0;p<=last_point;++p)out+=points[p] ? '1' : '0';
        return out;
    }
    if(call.name=="getoutfit") {
        const auto digit=[&](std::string_view layer) {return layers[*clothing_layer(layer)] ? '1' : '0';};
        if(call.has_option && !call.option.empty())return clothing_layer(call.option) ? std::optional(std::string(1,digit(call.option))) : std::nullopt;
        std::string out;for(const auto layer:digit_layers)out+=digit(layer);
        return out;
    }
    // By name. What could come off is what a forced command could take: neither locked, by the asking object too, nor
    // nostrip, nor a body part.
    const auto& now=locks();
    const auto removable=[&](const Worn& w) {return w.kind!=ItemKind::body_part && !w.nostrip && !tree_->nostrip(w.item) && now.may_take_off(w);};
    const bool add=call.name.starts_with("getadd"),remove=call.name.starts_with("getrem");
    std::string out;const auto list=[&](std::string_view name) {if(!out.empty())out+=',';out+=name;};
    if(call.name.find("attach")!=call.name.npos) {
        const auto group=attachment_group(call.option); // an unknown one lists everything (RLVa)
        for(std::uint8_t p=1;p<=last_point;++p) {
            if(!group.empty() && std::ranges::find(group,p)==group.end())continue;
            if(add ? now.open(ItemKind::object,p) : remove ? std::ranges::any_of(outfit_.all(),[&](const Worn& w) {return w.kind==ItemKind::object && w.place==p && removable(w);}) : points[p])list(point_label(p));
        }
        return out;
    }
    for(const auto name:listed_layers) {
        const auto layer=*clothing_layer(name);
        const auto on=[&](const auto& which) {return std::ranges::any_of(outfit_.all(),[&](const Worn& w) {return w.kind!=ItemKind::object && w.place==layer && which(w);});};
        if(add ? now.open(layer<4 ? ItemKind::body_part : ItemKind::clothing,layer) && (layer>=4 || !on([&](const Worn& w) {return !now.may_take_off(w);})) : remove ? on(removable) : layers[layer])list(name);
    }
    return out;
}

// ---- Forced

Outfit Wardrobe::planned() const {
    const auto off=[&](const std::string& item) {return going_off_.contains(item) || std::ranges::find(message_.take_off,item)!=message_.take_off.end();};
    Outfit out;out.item_of=outfit_.item_of;
    for(const auto& w:outfit_.all())if(!off(w.item))out.add(w);
    for(const auto& [item,going]:going_on_)if(!off(item))out.add(going.worn);
    for(const auto& w:message_.wear)out.add({w.item,w.kind,w.place,false});
    return out;
}
Result Wardrobe::force(const WearCommand& command,const Call& call,bool wait) {
    look(true);
    Picked picked;
    const auto result=tree_->select(command,call,planned(),picked);
    if(result==Result::failed && wait) {
        // "The folder I am in", from an object the viewer does not know as worn: at login it says so before it arrives.
        const auto& host=engine_.host();
        const Uuid id[]={call.object};const auto about=host.presence ? host.presence(id) : std::vector<Presence>{};
        if((!about.empty() && about.front()==Presence::present) || later_.size()>=max_later)return result;
        later_.push_back({call,&command,now_+arrive_wait});later_looks_=looks_;changed_=true;return Result::ok;
    }
    if(result==Result::ok)collect(std::move(picked),command.action!=WearCommand::Action::remove);
    return result;
}
Result Wardrobe::strip(const Call& call) {
    const auto layer=call.has_option && !call.option.empty() ? clothing_layer(call.option) : std::nullopt;
    if(call.has_option && !call.option.empty() && !layer)return Result::option;
    look(true);
    Picked picked;
    const auto on=planned();
    for(const auto& w:on.all())if(w.kind==ItemKind::clothing && (!layer || w.place==*layer) && !w.nostrip && !tree_->nostrip(w.item))picked.take_off.push_back(w.item);
    collect(std::move(picked),false);return Result::ok;
}
// At once, not with the rest of the message: what follows in it may be for an object that has gone.
Result Wardrobe::detach_me(const Call& call) {
    if(call.has_option && !call.option.empty())return Result::option;
    look(true);
    const auto item=item_of(call.object);const auto* worn=outfit_.find(item);
    if(item.empty() || !worn)return Result::failed;
    if(!locks().may_take_off(*worn))return Result::refused;
    flush();
    Picked picked;picked.take_off.push_back(item);collect(std::move(picked),false);flush();
    return Result::ok;
}
// What a command picked, less what a lock forbids now, joins what this message picked before: the later command wins.
void Wardrobe::collect(Picked picked,bool wearing) {
    changed_=true;
    if(!picking_) {picking_=true;message_={};message_before_=next_serial();message_locks_=std::make_shared<const WearLocks>(locks());}
    const auto& locks=*message_locks_;
    const auto on=planned();
    for(auto& w:picked.wear) {
        if(!w.worn && !locks.may_wear(w.item,w.kind,w.place))continue;
        if(w.kind==ItemKind::body_part && !w.worn) {
            // One of a kind: the first of a folder, and the one that is on must be free to go.
            if(std::ranges::any_of(picked.wear,[&](const Picked::Wear& other) {return &other<&w && other.kind==w.kind && other.place==w.place;}))continue;
            if(std::ranges::any_of(on.all(),[&](const Worn& o) {return o.kind==w.kind && o.place==w.place && o.item!=w.item && !locks.may_take_off(o);}))continue;
            std::erase_if(message_.wear,[&](const Picked::Wear& other) {return other.kind==w.kind && other.place==w.place;});
        }
        std::erase(message_.take_off,w.item);
        std::erase_if(message_.wear,[&](const Picked::Wear& other) {return other.item==w.item;});
        if(message_.wear.size()<max_change)message_.wear.push_back(w);
    }
    for(auto& item:picked.take_off) {
        const auto* worn=on.find(item);
        if(!worn || !locks.may_take_off(*worn))continue;
        std::erase_if(message_.wear,[&](const Picked::Wear& other) {return other.item==item;});
        if(std::ranges::find(message_.take_off,item)==message_.take_off.end())message_.take_off.push_back(std::move(item));
    }
    for(auto& item:picked.gestures) {std::erase_if(message_gestures_,[&](const auto& g) {return g.first==item;});message_gestures_.emplace_back(std::move(item),wearing);}
}
void Wardrobe::flush() {
    if(!picking_)return;
    picking_=false;
    const auto picked=std::exchange(message_,{});const auto gestures=std::exchange(message_gestures_,{});const auto locks=std::exchange(message_locks_,{});
    const auto on=planned();
    const auto room=displaced(picked.wear,*tree_,on,[&](const Worn& w) {return locks->may_take_off(w);});
    auto* session=access_.session ? access_.session() : nullptr;
    if(!session) {
        const auto stand_in=access_.stand_in ? access_.stand_in() : std::nullopt;if(!stand_in)return;
        for(const auto& item:picked.take_off)stand_in->change(item,false,0);
        for(const auto& item:room)stand_in->change(item,false,0);
        for(const auto& w:picked.wear)if(!w.worn && !on.find(w.item))stand_in->change(w.item,true,w.place);
        for(const auto& [item,active]:gestures)stand_in->gesture(item,active);
        look(true);return;
    }
    if(const auto inventory=inventory_.lock();inventory && access_.gesture)for(const auto& [item,active]:gestures)
        if(const auto record=inventory->item_record(item))access_.gesture(item,record->asset,active);
    if(picked.wear.empty() && picked.take_off.empty() && room.empty())return;
    if(out_.empty()) {out_.before=message_before_;out_since_=now_;}
    // Merged, all of it is judged again by the locks there were at the first: each part has been judged by its own.
    out_.before=std::min(out_.before,message_before_);
    const auto off=[&](const std::string& item) {
        out_.wear.erase(item);going_on_.erase(item);
        if(outfit_.find(item) || out_.take_off.size()<max_change) {out_.take_off.insert(item);going_off_[item]={{},now_};}
    };
    for(const auto& item:picked.take_off)off(item);
    for(const auto& item:room)off(item);
    for(const auto& w:picked.wear) {
        out_.take_off.erase(w.item);going_off_.erase(w.item);
        if(w.kind==ItemKind::body_part)std::erase_if(going_on_,[&](const auto& entry) {
            const auto& other=entry.second.worn;if(other.kind!=w.kind || other.place!=w.place || other.item==w.item)return false;
            out_.wear.erase(entry.first);return true;
        });
        if(on.find(w.item) || out_.wear.size()>=max_change)continue; // on, or asked for already
        out_.wear[w.item]=w.kind==ItemKind::object ? w.place : std::uint8_t(0);
        if(!outfit_.find(w.item))going_on_[w.item]={{w.item,w.kind,w.place,false},now_};
    }
    hand_over();
}
// One change at a time: what comes meanwhile is put together, so a burst of messages is two changes and two bakes. Nothing
// that is still on its way on or off is asked for the other way round.
void Wardrobe::hand_over() {
    if(out_.empty())return;
    auto* session=access_.session ? access_.session() : nullptr;auto* manager=access_.manager ? access_.manager() : nullptr;
    const auto inventory=inventory_.lock();
    if(!session || !manager || !inventory) {if(now_-out_since_>asked_wait)out_={};return;}
    if(manager->busy())return;
    const auto waits=[&](const std::string& item) {return manager->pending(item);};
    if(now_-out_since_<arrive_wait+10s && (std::ranges::any_of(out_.take_off,waits) || std::ranges::any_of(out_.wear,[&](const auto& w) {return waits(w.first);})))return;
    InventoryManager::Change change;change.asker.before=out_.before;
    for(const auto& [item,point]:out_.wear) {change.wear.push_back(item);if(point)change.points[item]=point;}
    for(const auto& item:out_.take_off) {
        if(!foreign_.contains(item)) {change.take_off.push_back(item);continue;}
        // Not in the inventory, a temporary attachment for one: taken off by its id alone, as Ui::request_attachment does.
        if(const auto id=session::parse_uuid(item)) {session::AttachmentItem gone;gone.id=*id;gone.owner=access_.agent();if(session->attachment_action(std::move(gone),false))sent(item,false,0,change.asker);}
    }
    if(change.wear.empty() && change.take_off.empty()) {out_={};return;}
    if(manager->apply(std::move(change)))out_={};
}

// ---- What the region and other scripts do

void Wardrobe::unlink(std::string item) {if(const auto id=session::parse_uuid(item))unlink_.push_back(*id);}
// Off with it: it was put on against a lock. It never was in the outfit folder, so this is no change of the outfit.
void Wardrobe::evict(const std::string& item,Clock::time_point now) {
    auto& e=evicted_[item];
    if(e.tries>=evict_tries || now<e.next)return;
    ++e.tries;e.next=now+8s;
    if(auto* session=access_.session ? access_.session() : nullptr) {
        const auto id=session::parse_uuid(item);if(!id)return;
        session::AttachmentItem gone;gone.id=*id;gone.owner=access_.agent();session->attachment_action(std::move(gone),false);
    } else if(const auto stand_in=access_.stand_in ? access_.stand_in() : std::nullopt)stand_in->change(item,false,0);
}
// Compares what is worn with what was, once the avatar is settled. Nothing that comes or goes while travelling is judged:
// what does not show again half a minute after counts as gone then.
void Wardrobe::observe(Clock::time_point now) {
    if(engine_.presence_paused() || !attached_known_) {paused_=true;return;}
    if(paused_) {paused_=false;arrived_=now;seen_looks_=0;}
    // Asked again where the region did not take it.
    for(const auto& [item,e]:evicted_)if(e.tries<evict_tries && now>=e.next && std::ranges::find(attached_,item,&Attached::item)!=attached_.end())evict(item,now);
    if(seen_looks_==looks_ && seen_revision_==engine_.revision() && !judging_)return;
    judging_=false;
    std::map<std::string_view,const Attached*> on;for(const auto& a:attached_)if(!a.item.empty())on.emplace(a.item,&a);
    std::vector<std::pair<std::string,Seen>> gone;
    for(auto it=seen_.begin();it!=seen_.end();) {
        if(on.contains(it->first)) {++it;continue;}
        if(it->second.at<arrived_ && now-arrived_<arrive_wait) {judging_=true;++it;continue;}
        gone.emplace_back(it->first,it->second);it=seen_.erase(it);
    }
    for(const auto& [item,was]:gone) {
        const bool travelled=was.at<arrived_;
        const auto asked=sent_.find(item);
        const bool asked_off=(asked!=sent_.end() && !asked->second.on) || evicted_.contains(item);
        bool kept=false;
        if(was.locked && !asked_off) {
            // Whether the lock is there still: "@clear" may have been its last word.
            missing_[item]={was.point,travelled ? now : now+put_back_after};++looks_;
            kept=!locks().may_take_off(item,ItemKind::object,was.point);
            if(!kept) {missing_.erase(item);++looks_;unlink(item);}
        }
        if(asked!=sent_.end() && !asked->second.on)sent_.erase(asked);
        evicted_.erase(item);
        if(!travelled)tell(kept ? "detached illegally" : "detached legally",attachment_point_name(was.point));
    }
    for(const auto& a:attached_)if(!a.item.empty()) {
        const auto known=seen_.find(a.item);const bool fresh=known==seen_.end();
        const bool back=fresh && missing_.erase(a.item);
        if(back) {++looks_;if(const auto p=put_back_.find(a.item);p!=put_back_.end()) {p->second.came=true;p->second.on=now;}}
        const auto& now_held=locks();
        if(fresh && seen_any_ && !evicted_.contains(a.item)) {
            bool legal=true;
            if(const auto asked=sent_.find(a.item);asked!=sent_.end() && asked->second.on)
                // Let through by its item; where it went on was not known then.
                legal=back || asked->second.point || asked->second.asker.returning || locks_for(asked->second.asker).may_wear(a.item,ItemKind::object,a.point);
            // What the outfit holds is put on by the region at login; it is not judged while the outfit is not known.
            else if(!back && !links_.contains(a.item) && (!links_.empty() || inventory_.expired()))legal=now_held.may_wear(a.item,ItemKind::object,a.point);
            if(!legal)evict(a.item,now);
            tell(back ? "reattached legally" : legal ? "attached legally" : "attached illegally",attachment_point_name(a.point));
        }
        seen_[a.item]={a.point,!locks().may_take_off(a.item,ItemKind::object,a.point),now};
    }
    std::map<std::string,Worn> clothes;for(const auto& w:clothes_)clothes.emplace(w.item,w);
    if(seen_any_) {
        for(const auto& [item,w]:clothes_seen_)if(!clothes.contains(item))tell("unworn legally",place_name(w));
        for(const auto& [item,w]:clothes)if(!clothes_seen_.contains(item))tell("worn legally",place_name(w));
    }
    clothes_seen_=std::move(clothes);
    seen_any_=true;seen_looks_=looks_;seen_revision_=engine_.revision();
}
void Wardrobe::bring_back(Clock::time_point now) {
    auto* session=access_.session ? access_.session() : nullptr;
    // What the circuit saw come off: its links stay only while the item is to come back.
    if(holding_ && session)for(const auto& id:session->take_detached())off_[session::inventory_uuid(id)]=now;
    for(auto it=off_.begin();it!=off_.end();) {
        const auto& item=it->first;const bool on=std::ranges::find(attached_,item,&Attached::item)!=attached_.end();
        if(missing_.contains(item) || (on && now-it->second>10s)) {it=off_.erase(it);continue;} // to come back, or back already
        if(on || seen_.contains(item)) {++it;continue;} // observe has not come to it
        unlink(item);it=off_.erase(it);
    }
    if(!paused_)for(auto it=missing_.begin();it!=missing_.end();) {
        auto& [item,m]=*it;
        if(locks().may_take_off(item,ItemKind::object,m.point)) {unlink(item);it=missing_.erase(it);++looks_;continue;}
        if(m.over || now<m.due) {++it;continue;}
        auto& back=put_back_[item];
        if(back.tries>=put_back_tries) {
            if(back.came) {
                // It came on each time and went again by its own doing: it stays off, at the next login too, and what holds
                // it and what it holds stay until the lock is lifted or the person puts it on.
                if(engine_.host().log)engine_.host().log("a locked attachment keeps coming off and stays off: "+item);
                m.over=true;unlink(item);++it;continue;
            }
            // It does not come: its link stays, so it is worn again at the next login.
            if(engine_.host().log)engine_.host().log("a locked attachment did not come back: "+item);
            it=missing_.erase(it);++looks_;continue;
        }
        const Asker asker{.returning=true};
        if(!session) {
            const auto stand_in=access_.stand_in ? access_.stand_in() : std::nullopt;
            if(stand_in) {++back.tries;m.due=now+put_back_again;const auto id=item;const auto point=m.point;++it;stand_in->change(id,true,point);continue;}
        } else if(auto* manager=access_.manager ? access_.manager() : nullptr;manager && !manager->busy() && !manager->pending(item)) {
            InventoryManager::Change change;change.wear={item};if(m.point)change.points[item]=m.point;change.asker=asker;
            if(manager->apply(std::move(change))) {++back.tries;m.due=now+put_back_again;sent(item,true,m.point,asker);}
        }
        ++it;
    }
    std::erase_if(put_back_,[&](const auto& p) {
        if(missing_.contains(p.first))return false;
        const auto on=seen_.find(p.first);return on==seen_.end() || !on->second.locked || now-p.second.on>=put_back_stays;
    });
    const bool hold=session && (locks().keeps() || !missing_.empty());
    if(hold!=holding_) {holding_=hold;if(session)session->hold_detached(hold);}
    if(!unlink_.empty()) {
        session::OutfitLinkEdit edit;edit.remove=unlink_;
        if(!session || session->outfit_links(std::move(edit)))unlink_.clear();
    }
}
void Wardrobe::hold_folders() {
    if(folders_revision_==engine_.revision() && folders_looks_==looks_)return;
    folders_revision_=engine_.revision();folders_looks_=looks_;
    const auto inventory=inventory_.lock();if(!inventory)return;
    std::map<std::string,bool,std::less<>> held;
    const auto& now=locks();
    for(const auto& [id,hold]:now.folders().folders())held.emplace(id,hold==FolderLocks::Hold::locked);
    if(held==held_folders_ && now.fence()==fenced_)return;
    inventory->set_held(held,now.fence());held_folders_=std::move(held);fenced_=now.fence();
}

// What InventoryManager dropped (the outfit could not be changed, the region did not answer) is no longer counted on, or the
// script's next try would be taken for done. It is over when the manager has nothing of it left; a copy taken after that
// would show it.
void Wardrobe::settle(Clock::time_point now) {
    if(going_on_.empty() && going_off_.empty())return;
    auto* manager=access_.manager ? access_.manager() : nullptr;const bool idle=manager && !manager->busy();
    const auto over=[&](const std::string& item,Going& g,bool waits) {
        if(waits)return false;
        if(now-g.at>asked_wait)return true;
        if(g.over==Clock::time_point{}) {if(idle && !manager->pending(item))g.over=now;return false;}
        return now-g.over>=over_wait && looked_>g.over;
    };
    std::erase_if(going_on_,[&](auto& g) {return outfit_.find(g.first) || over(g.first,g.second,out_.wear.contains(g.first));});
    std::erase_if(going_off_,[&](auto& g) {return !outfit_.find(g.first) || over(g.first,g.second,out_.take_off.contains(g.first));});
}
void Wardrobe::update(Clock::time_point now) {
    now_=now;
    const bool watching=holds() || engine_.present(B::notify);
    if(!watching && !changed_)return;
    changed_=watching;
    if(watching || !later_.empty() || !out_.empty() || !going_on_.empty() || !going_off_.empty() || !missing_.empty())look(false);
    if(!later_.empty()) {
        if(later_looks_!=looks_) {
            later_looks_=looks_;
            for(auto& l:std::exchange(later_,{})) {
                const Engine::Acting acting(engine_,l.call.object);
                if(force(*l.command,l.call,false)==Result::failed)later_.push_back(std::move(l));
            }
            flush();
        }
        std::erase_if(later_,[&](const Later& l) {return now>=l.until;});
    }
    if(watching)observe(now);
    else {seen_.clear();clothes_seen_.clear();seen_any_=false;paused_=true;evicted_.clear();}
    bring_back(now);
    hold_folders();
    settle(now);
    std::erase_if(sent_,[&](const auto& s) {return now-s.second.at>asked_wait;});
    hand_over();
    gifts(now);
    changed_|=!later_.empty() || !out_.empty() || !going_on_.empty() || !going_off_.empty() || !missing_.empty() || !gifts_.empty() || !unlink_.empty() || !off_.empty() || !sent_.empty();
}
void Wardrobe::reset() {
    auto* session=access_.session ? access_.session() : nullptr;
    // Switched off while something locked was off: it stays off, also at the next login. At a logout there is nobody to tell.
    for(const auto& [item,m]:missing_)unlink(item);
    for(const auto& [item,at]:off_)if(std::ranges::find(attached_,item,&Attached::item)==attached_.end())unlink(item);
    if(session) {
        if(holding_)session->hold_detached(false);
        if(!unlink_.empty()) {session::OutfitLinkEdit edit;edit.remove=unlink_;session->outfit_links(std::move(edit));}
    }
    if(const auto inventory=inventory_.lock();inventory && (!held_folders_.empty() || fenced_))inventory->set_held({},false);
    holding_=false;off_.clear();unlink_.clear();held_folders_.clear();fenced_=false;folders_revision_=0;
    picking_=false;message_={};message_gestures_.clear();message_locks_.reset();out_={};going_on_.clear();going_off_.clear();later_.clear();
    seen_.clear();clothes_seen_.clear();seen_any_=false;paused_=true;judging_=false;missing_.clear();put_back_.clear();sent_.clear();evicted_.clear();
    objects_.clear();unknown_.clear();asked_ready_.reset();made_folder_=false;ready_looks_=0;gifts_.clear();changed_=false;
    inventory_.reset();inventory_revision_=0;next_look_=looked_={};locks_revision_=0;asked_locks_.reset();++looks_;
}

// ---- The login, and what is given

bool Wardrobe::folders_ready(Clock::time_point now) {
    auto* session=access_.session ? access_.session() : nullptr;const auto inventory=session ? session->inventory() : nullptr;
    if(!inventory)return false;
    if(!asked_ready_)asked_ready_=now;
    look(false);
    // Only with a new copy: this is asked every frame, while the inventory is at its busiest.
    if(!made_folder_ && ready_looks_!=looks_) {
        ready_looks_=looks_;
        if(!tree_->exists() && inventory->folder_loaded(inventory->root_id()) && inventory->child_folder(inventory->root_id(),"#RLV").empty()) {made_folder_=true;inventory->create_named_folder(inventory->root_id(),"#RLV");}
    }
    return (tree_known_ && !links_.empty()) || now-*asked_ready_>=login_wait;
}
namespace {
// The name in an offer: an object's says "'<name>'  ( <place> )", a person's the name alone.
std::string offered_name(const session::Notification& n) {
    std::string text=n.attachment.empty() ? n.message : n.attachment;
    if(text.starts_with('\''))if(const auto end=text.find("'  (");end!=text.npos)return text.substr(1,end-1);
    if(text.size()>1 && text.starts_with('\'') && text.ends_with('\''))return text.substr(1,text.size()-2);
    return text;
}
constexpr std::string_view shared_prefix="#RLV/~";
}
void Wardrobe::offer_answered(const session::Notification& offer,bool accepted) {
    if(!engine_.enabled() || offer.kind!=session::Notification::Kind::inventory_offer)return;
    const auto name=offered_name(offer);
    const auto told=[&](std::string_view what) {engine_.announce("/"+std::string(what)+" inv_offer "+name);};
    if(!accepted) {told("declined");return;}
    auto* session=access_.session ? access_.session() : nullptr;const auto inventory=session ? session->inventory() : nullptr;
    std::vector<std::string> path{"#RLV"};
    for(const auto part:split(std::string_view(name).substr(std::min(name.size(),shared_prefix.size()-1)),'/'))path.emplace_back(part);
    // At most three folders deep (RLVa), each with a name.
    if(offer.asset_type!=8 || !inventory || !name.starts_with(shared_prefix) || path.size()>4 || gifts_.size()>=max_gifts || std::ranges::any_of(path,&std::string::empty)) {told("accepted_in_inv");return;}
    Gift gift;gift.name=name;gift.path=std::move(path);gift.until=now_+gift_wait;
    if(offer.dialog==4)gift.id=session::inventory_uuid(offer.item);
    else for(std::string id;!(id=inventory->child_folder(inventory->root_id(),name,gift.before)).empty();)gift.before.insert(id);
    gifts_.push_back(std::move(gift));changed_=true;
}
// One at a time: the folder arrives in the inventory under the name offered, then is renamed and moved into #RLV, with the
// folders on the way made or used again. Scripts are told once the server has it so and what is in it is known, because what
// they do next is "@attach:~name=force".
void Wardrobe::gifts(Clock::time_point now) {
    if(gifts_.empty())return;
    auto* session=access_.session ? access_.session() : nullptr;const auto inventory=session ? session->inventory() : nullptr;
    auto& g=gifts_.front();
    const auto done=[&](bool shared) {
        engine_.announce(shared ? "/accepted_in_rlv inv_offer "+g.name.substr(shared_prefix.size()-1) : "/accepted_in_inv inv_offer "+g.name);
        gifts_.erase(gifts_.begin());
    };
    if(!inventory || now>=g.until) {done(inventory && g.step==3);return;}
    if(now<g.next)return;
    g.next=now+250ms;
    if(g.step==0) {
        if(g.id.empty())g.id=inventory->child_folder(inventory->root_id(),g.name,g.before);
        if(g.id.empty() || !inventory->folder_record(g.id)) {if(++g.looks%12==0)inventory->refresh(inventory->root_id());return;}
        g.step=1;g.parent=inventory->root_id();
    }
    if(g.step==1) {
        if(g.ticket) {
            const auto made=inventory->created_folder(g.ticket);if(!made)return;
            g.ticket=0;if(made->empty()) {done(false);return;}
        }
        while(g.at+1<g.path.size()) {
            const auto found=inventory->child_folder(g.parent,g.path[g.at]);
            if(found.empty()) {
                if(g.asked!=g.at+1) {g.asked=g.at+1;g.ticket=inventory->create_named_folder(g.parent,g.path[g.at]);if(!g.ticket)done(false);}
                return; // made, and shown once the folder it is in has been fetched
            }
            g.parent=found;++g.at;
        }
        if(!inventory->can_move({g.id},g.parent) || !inventory->rename(g.id,g.path.back()) || !inventory->move({g.id},g.parent)) {done(false);return;}
        g.step=2;return;
    }
    if(g.step==2) {
        if(inventory->edit_pending(g.id))return;
        const auto record=inventory->folder_record(g.id);
        if(!record || record->name!=g.path.back() || record->parent!=g.parent) {done(false);return;}
        g.step=3;
    }
    // It is fetched again after the move. The copy commands work on is only taken with all of #RLV known, so one that has
    // the folder has what is in it.
    look(true);
    if(tree_known_ && tree_->has_folder(g.id))done(true);
}

// ---- Without a login

std::optional<std::string> Wardrobe::offline(std::string_view directive,std::string_view rest,const std::function<Uuid(std::string_view)>& object) {
    if(directive=="offered") {
        const auto blank=rest.find(' ');if(blank==rest.npos)return std::nullopt;
        session::Notification offer;offer.kind=session::Notification::Kind::inventory_offer;offer.message=std::string(rest.substr(blank+1));
        offer_answered(offer,rest.substr(0,blank)=="yes");return "";
    }
    if(directive!="may")return std::nullopt;
    const auto word=[&] {const auto end=rest.find(' ');const auto out=rest.substr(0,end);rest=end==rest.npos ? std::string_view() : rest.substr(end+1);return out;};
    const bool wear=word()=="wear";
    session::InventoryItem item;std::uint8_t point=0;
    if(wear) {
        const auto kind=word();const auto layer=clothing_layer(kind);
        item.type=!layer ? "object" : *layer<4 ? "bodypart" : "clothing";item.flags=layer.value_or(0);
        if(const auto at=rest.find(" = ");at!=rest.npos) {point=attachment_point(rest.substr(at+3)).value_or(0);rest=rest.substr(0,at);}
    }
    item.name=std::string(rest);item.id=session::inventory_uuid(object(rest));
    look(true);
    if(!wear) {const auto* worn=outfit_.find(item.id);if(!worn)return "not worn";item.type=worn->kind==ItemKind::object ? "object" : worn->kind==ItemKind::clothing ? "clothing" : "bodypart";item.flags=worn->place;}
    return (wear ? may_wear(item,point,{.plain=true}) : may_take_off(item,Asker{})) ? "yes" : "no";
}
}
