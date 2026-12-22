#include "rlv_shared.h"
#include <algorithm>
#include <set>
#include <tuple>
#include <utility>

namespace prism::rlv {
namespace {
using Action=WearCommand::Action;
using Of=WearCommand::Of;
constexpr WearCommand commands[]={
    {"attach",Action::replace,false,Of::path},{"attachoverorreplace",Action::replace,false,Of::path},{"addoutfit",Action::replace,false,Of::path},
    {"attachall",Action::replace,true,Of::path},{"attachalloverorreplace",Action::replace,true,Of::path},{"addoutfitall",Action::replace,true,Of::path},
    {"attachover",Action::add,false,Of::path},{"addoutfitover",Action::add,false,Of::path},
    {"attachallover",Action::add,true,Of::path},{"addoutfitallover",Action::add,true,Of::path},
    {"attachthis",Action::replace,false,Of::worn},{"attachthisoverorreplace",Action::replace,false,Of::worn},{"addoutfitthis",Action::replace,false,Of::worn},
    {"attachallthis",Action::replace,true,Of::worn},{"attachallthisoverorreplace",Action::replace,true,Of::worn},{"addoutfitallthis",Action::replace,true,Of::worn},
    {"attachthisover",Action::add,false,Of::worn},{"addoutfitthisover",Action::add,false,Of::worn},
    {"attachallthisover",Action::add,true,Of::worn},{"addoutfitallthisover",Action::add,true,Of::worn},
    {"detach",Action::remove,false,Of::any},{"remattach",Action::remove,false,Of::any},{"detachall",Action::remove,true,Of::path},
    {"detachthis",Action::remove,false,Of::worn},{"detachallthis",Action::remove,true,Of::worn}};
constexpr std::string_view nostrip_folder=".(nostrip)";
constexpr std::size_t max_found=1024;

bool letter(char c) {return (c>='a' && c<='z') || (c>='0' && c<='9') || static_cast<unsigned char>(c)>=0x80;}
bool has_nostrip(std::string_view lowered) {return lowered.find("nostrip")!=lowered.npos;}
bool folds(std::string_view lowered) {
    return lowered==nostrip_folder || (lowered.size()>3 && lowered.starts_with(".(") && lowered.ends_with(')') && attachment_point(lowered.substr(2,lowered.size()-3)));
}
// What "nothing (the object itself), a layer, a point or an attachment's id" means now, as item ids. failed: the object is
// not known to be worn.
Result worn_items(const Uuid& object,bool has_option,std::string_view option,const Outfit& outfit,std::vector<std::string>& out) {
    const auto of=[&](const Uuid& id) {auto item=outfit.item_of ? outfit.item_of(id) : std::string();if(item.empty())return false;out.push_back(std::move(item));return true;};
    if(!has_option)return of(object) ? Result::ok : Result::failed;
    if(const auto layer=clothing_layer(option)) {
        for(const auto& w:outfit.all())if((w.kind==ItemKind::clothing || w.kind==ItemKind::body_part) && w.place==*layer)out.push_back(w.item);
        return Result::ok;
    }
    if(const auto point=attachment_point(option)) {
        for(const auto& w:outfit.all())if(w.kind==ItemKind::object && w.place==*point)out.push_back(w.item);
        return Result::ok;
    }
    if(const auto id=session::parse_uuid(option)) {of(*id);return Result::ok;}
    return Result::option;
}
}

void Outfit::add(Worn worn) {if(places_.emplace(worn.item,worn_.size()).second)worn_.push_back(std::move(worn));}
const Worn* Outfit::find(std::string_view item) const {const auto it=places_.find(item);return it==places_.end() ? nullptr : &worn_[it->second];}

std::uint8_t point_in_name(std::string_view name) {
    const auto text=lower(name);
    for(auto open=text.rfind('(');open!=text.npos;open=open ? text.rfind('(',open-1) : text.npos) {
        const auto close=text.find(')',open);
        if(close==text.npos)continue;
        const auto inside=std::string_view(text).substr(open+1,close-open-1);
        std::size_t best_end=0,best_size=0;std::uint8_t best=0;
        for(std::uint8_t point=1;!attachment_point_name(point).empty();++point) {
            const auto wanted=attachment_point_name(point);
            for(auto at=inside.rfind(wanted);at!=inside.npos;at=at ? inside.rfind(wanted,at-1) : inside.npos) {
                const auto end=at+wanted.size();
                if((at && letter(inside[at-1])) || (end<inside.size() && letter(inside[end])))continue;
                if(end>best_end || (end==best_end && wanted.size()>best_size)) {best_end=end;best_size=wanted.size();best=point;}
                break;
            }
        }
        if(best)return best;
    }
    return 0;
}
std::uint8_t point_for(std::string_view item,bool no_modify,std::string_view folder) {
    const auto first=point_in_name(no_modify ? folder : item);
    return first ? first : point_in_name(no_modify ? item : folder);
}
bool nostrip(std::string_view item,std::string_view folder) {return has_nostrip(lower(item)) || has_nostrip(lower(folder));}
std::span<const WearCommand> wear_commands() {return commands;}

// ---- The tree

SharedTree::SharedTree(const SharedSource& source) {
    if(source.root.empty())return;
    // Siblings by name, so that "first" is the same in every session.
    struct Below { std::vector<std::pair<std::string,const SharedSource::Folder*>> folders; std::vector<std::pair<std::string,const SharedSource::FolderLink*>> links; std::vector<const SharedSource::Item*> items; };
    std::map<std::string_view,Below> in;
    for(const auto& folder:source.folders)if(folder.id!=source.root)in[folder.parent].folders.emplace_back(lower(folder.name),&folder);
    for(const auto& link:source.links)in[link.folder].links.emplace_back(lower(link.name),&link);
    for(const auto& item:source.items)in[item.folder].items.push_back(&item);
    for(auto& [id,below]:in) {
        std::ranges::sort(below.folders,[](const auto& a,const auto& b) {return std::tie(a.first,a.second->id)<std::tie(b.first,b.second->id);});
        std::ranges::sort(below.links,[](const auto& a,const auto& b) {return std::tie(a.first,a.second->target)<std::tie(b.first,b.second->target);});
    }
    std::size_t real=0,linked=0;
    const auto add=[&](Index parent,const std::string& id,const std::string& name,std::string lowered,bool link) {
        auto& count=link ? linked : real;
        if(nodes_[parent].depth>=max_shared_depth || count>=(link ? max_shared_linked : max_shared_folders))return;
        ++count;
        Node node{.id=id,.name=name,.lower=std::move(lowered),.parent=parent,.depth=std::uint8_t(nodes_[parent].depth+1),.linked=link};
        node.hidden=node.lower.starts_with('.');node.given=node.lower.starts_with('~');
        node.adding=nodes_[parent].adding || node.lower.starts_with('+');
        node.folded=!nodes_[parent].folded && folds(node.lower);
        node.unusable=node.lower.empty() || node.lower.find('/')!=node.lower.npos;
        nodes_[parent].children.push_back(Index(nodes_.size()));nodes_.push_back(std::move(node));
    };
    nodes_.push_back({.id=source.root,.name="#RLV",.lower="#rlv"});
    // Level by level: nodes_ grows as it is read.
    for(Index i=0;i<nodes_.size();++i) {
        const auto it=in.find(nodes_[i].id);if(it==in.end())continue;
        const bool link=nodes_[i].linked;
        for(auto& [lowered,folder]:it->second.folders)add(i,folder->id,folder->name,lowered,link);
        for(auto& [lowered,target]:it->second.links) {
            bool round=false; // it points at a folder it is in
            for(Index up=i;up!=none && !round;up=nodes_[up].parent)round=nodes_[up].id==target->target;
            if(!round && !target->target.empty())add(i,target->target,target->name,lowered,true);
        }
    }
    for(const bool link:{false,true})for(Index i=0;i<nodes_.size();++i) {
        auto& node=nodes_[i];if(node.linked!=link)continue;
        const auto it=in.find(node.id);if(it==in.end())continue;
        for(const auto* item:it->second.items) {
            if(things_.size()>=max_shared_items)break;
            Thing thing{.id=item->id,.lower=lower(item->name),.kind=item->kind,.place=item->layer,.link=item->link || link,.node=i};
            if(item->kind==ItemKind::object)thing.place=point_for(item->name,item->no_modify,i ? std::string_view(node.name) : std::string_view());
            thing.nostrip=has_nostrip(thing.lower) || has_nostrip(node.lower) || (node.folded && has_nostrip(nodes_[node.parent].lower));
            things_.push_back(std::move(thing));
        }
    }
    std::ranges::sort(things_,[](const Thing& a,const Thing& b) {return std::tie(a.node,a.lower,a.id)<std::tie(b.node,b.lower,b.id);});
    for(Index t=0;t<things_.size();++t) {nodes_[things_[t].node].items.push_back(t);places_[things_[t].id].push_back(t);}
    // The item itself before its links, and so its own folder before theirs.
    for(auto& [id,places]:places_)std::ranges::stable_partition(places,[&](Index t) {return !things_[t].link;});
}
SharedTree::Index SharedTree::find(std::string_view path) const {
    if(nodes_.empty())return none;
    const auto wanted=lower(path);
    if(const auto it=found_.find(wanted);it!=found_.end())return it->second;
    Index at=0;
    for(const auto part:split(wanted,'/')) {
        if(part.empty())continue;
        Index whole=none,within=none;
        for(const auto c:nodes_[at].children) {
            const auto& n=nodes_[c];
            if(n.linked || n.unusable)continue;
            if(n.lower==part) {whole=c;break;}
            if(within==none && !n.hidden && !n.given && n.lower.find(part)!=n.lower.npos)within=c;
        }
        at=whole!=none ? whole : within;
        if(at==none)break;
    }
    if(found_.size()<max_found)found_.emplace(wanted,at);
    return at;
}
std::optional<std::string> SharedTree::folder(std::string_view path) const {
    const auto at=find(path);return at==none ? std::nullopt : std::optional(nodes_[at].id);
}
std::string SharedTree::path(Index node) const {
    std::string out;
    for(;node!=none && node;node=nodes_[node].parent)out=out.empty() ? nodes_[node].name : nodes_[node].name+"/"+out;
    return out;
}
bool SharedTree::tellable(Index node) const {
    if(node==none || !node)return false;
    for(;node;node=nodes_[node].parent)if(nodes_[node].hidden || nodes_[node].unusable || nodes_[node].linked)return false;
    return true;
}
SharedTree::Index SharedTree::home(Index node) const {
    if(nodes_[node].folded)node=nodes_[node].parent;
    return node ? node : none;
}
std::vector<SharedTree::Index> SharedTree::homes(std::string_view item) const {
    std::vector<Index> out;
    if(const auto it=places_.find(item);it!=places_.end())for(const auto t:it->second)
        if(const auto at=home(things_[t].node);at!=none && std::ranges::find(out,at)==out.end())out.push_back(at);
    return out;
}
bool SharedTree::nostrip(std::string_view item) const {
    const auto it=places_.find(item);
    return it!=places_.end() && std::ranges::any_of(it->second,[&](Index t) {return things_[t].nostrip;});
}

// ---- What scripts ask

struct SharedTree::Digits {
    bool any=false,some=false,all=true;
    void add(bool worn) {any=true;some|=worn;all&=worn;}
    void add(const Digits& other) {if(other.any) {any=true;some|=other.some;all&=other.all;}}
    char text() const {return !any ? '0' : !some ? '1' : all ? '3' : '2';}
};
void SharedTree::own(Digits& digits,Index node,const Outfit& outfit) const {
    if(!node)return;
    const auto count=[&](Index i) {for(const auto t:nodes_[i].items)if(things_[t].kind!=ItemKind::gesture)digits.add(outfit.find(things_[t].id)!=nullptr);};
    count(node);
    for(const auto c:nodes_[node].children)if(nodes_[c].folded && !nodes_[c].linked)count(c);
}
SharedTree::Digits SharedTree::below(Index node,const Outfit& outfit) const {
    Digits out;
    for(const auto c:nodes_[node].children)if(const auto& n=nodes_[c];!n.hidden && !n.unusable && !n.linked) {own(out,c,outfit);out.add(below(c,outfit));}
    return out;
}
std::optional<std::string> SharedTree::answer(const Call& call,const Outfit& outfit) const {
    if(nodes_.empty())return {};
    const auto& option=call.option;
    std::string out;
    const auto list=[&](std::string_view separator,std::string_view text) {if(!out.empty())out+=separator;out+=text;return out.size()<=reply_bytes;};
    if(call.name=="getinv") {
        const auto at=find(option);if(at==none)return {};
        for(const auto c:nodes_[at].children)if(const auto& n=nodes_[c];!n.hidden && !n.unusable && !n.linked && !list(",",n.name))break;
        return out;
    }
    if(call.name=="getinvworn") {
        const auto at=find(option);if(at==none)return {};
        Digits own_items,all_below;std::string children;
        own(own_items,at,outfit);
        for(const auto c:nodes_[at].children)if(const auto& n=nodes_[c];!n.hidden && !n.unusable && !n.linked) {
            Digits mine;own(mine,c,outfit);const auto rest=below(c,outfit);
            all_below.add(mine);all_below.add(rest);
            if(children.size()<=reply_bytes)children+=","+n.name+"|"+mine.text()+rest.text();
        }
        return std::string("|")+own_items.text()+all_below.text()+children;
    }
    const bool every=call.name=="findfolders";
    if(every || call.name=="findfolder") {
        std::string_view text=option,separator=",";
        if(const auto at=text.find(';');every && at!=text.npos) {if(at+1<text.size())separator=text.substr(at+1);text=text.substr(0,at);}
        std::vector<std::string_view> terms;
        for(;;) {
            const auto at=text.find("&&");
            if(const auto term=text.substr(0,at);!term.empty())terms.push_back(term);
            if(at==text.npos)break;
            text.remove_prefix(at+2);
        }
        if(terms.empty())return {};
        Index deepest=none;
        const auto look=[&](const auto& self,Index node) -> bool { // false when the reply is full
            for(const auto c:nodes_[node].children) {
                const auto& n=nodes_[c];if(n.unusable || n.linked)continue;
                if(!n.hidden && !n.given && std::ranges::all_of(terms,[&](std::string_view term) {return n.lower.find(term)!=n.lower.npos;})) {
                    if(every) {if(!list(separator,path(c)))return false;}
                    else if(deepest==none || n.depth>nodes_[deepest].depth)deepest=c;
                }
                if(!self(self,c))return false;
            }
            return true;
        };
        look(look,0);
        if(!every && deepest!=none)out=path(deepest);
        return out.empty() ? std::nullopt : std::optional(out);
    }
    const bool paths=call.name=="getpathnew";
    if(paths || call.name=="getpath") {
        std::vector<std::string> items;
        if(worn_items(call.object,call.has_option,option,outfit,items)!=Result::ok)return {};
        for(const auto& item:items)for(const auto at:homes(item))if(tellable(at) && (!list(",",path(at)) || !paths))return out;
        return out.empty() ? std::nullopt : std::optional(out);
    }
    return {};
}
Result SharedTree::check(const Entry& entry) const {
    if(!entry.has_option)return Result::ok;
    if(entry.restricts() && (clothing_layer(entry.option) || attachment_point(entry.option)))return Result::ok;
    return find(entry.option)==none ? Result::option : Result::ok;
}

// ---- Forced wearing and removal

void SharedTree::take_off(const Worn& worn,Picked& out) const {
    if(worn.kind==ItemKind::body_part || worn.kind==ItemKind::gesture || worn.nostrip || nostrip(worn.item))return;
    if(std::ranges::find(out.take_off,worn.item)==out.take_off.end())out.take_off.push_back(worn.item);
}
void SharedTree::pick_items(Index node,const WearCommand& command,const Outfit& outfit,Picked& out) const {
    for(const auto t:nodes_[node].items) {
        const auto& thing=things_[t];
        const auto* worn=outfit.find(thing.id);
        if(thing.kind==ItemKind::gesture) {
            if(out.gestures.size()<max_selected && std::ranges::find(out.gestures,thing.id)==out.gestures.end())out.gestures.push_back(thing.id);
        } else if(command.action==Action::remove) {if(worn)take_off(*worn,out);}
        else if(out.wear.size()<max_selected && std::ranges::find(out.wear,thing.id,&Picked::Wear::item)==out.wear.end()) {
            Picked::Wear wear{.item=thing.id,.kind=thing.kind,.place=worn ? worn->place : thing.place,.worn=worn!=nullptr};
            // One without a point is added: what it would push off is not known, and could be locked. One that is on
            // elsewhere stays there and makes no room.
            wear.replace=thing.kind==ItemKind::body_part || (command.action==Action::replace && !nodes_[node].adding &&
                wear.place==thing.place && (thing.kind!=ItemKind::object || thing.place));
            out.wear.push_back(std::move(wear));
        }
    }
}
void SharedTree::pick(Index node,const WearCommand& command,const Outfit& outfit,Picked& out,std::vector<bool>& seen) const {
    if(seen[node])return;
    seen[node]=true;pick_items(node,command,outfit,out);
    for(const auto c:nodes_[node].children) {
        const auto& n=nodes_[c];
        if(n.folded) {
            // A folder made for one point holds one object; with more it is not known which is meant. All of them come off.
            const auto objects=std::ranges::count(n.items,ItemKind::object,[&](Index t) {return things_[t].kind;});
            if(command.action==Action::remove || n.lower==nostrip_folder || objects==1)pick_items(c,command,outfit,out);
        } else if(command.below && !n.hidden && !n.unusable)pick(c,command,outfit,out,seen);
    }
}
Result SharedTree::select(const WearCommand& command,const Call& call,const Outfit& outfit,Picked& out) const {
    const std::string_view option=call.option;
    std::vector<bool> seen(nodes_.size());
    const auto on_points=[&](std::span<const std::uint8_t> points) {
        for(const auto& w:outfit.all())if(w.kind==ItemKind::object && std::ranges::find(points,w.place)!=points.end())take_off(w,out);
        return Result::ok;
    };
    if(command.of==Of::worn) {
        std::vector<std::string> items;
        if(const auto read=worn_items(call.object,call.has_option,option,outfit,items);read!=Result::ok)return read;
        for(const auto& item:items)for(const auto at:homes(item))pick(at,command,outfit,out,seen);
        return Result::ok;
    }
    if(!call.has_option && command.of==Of::any) {for(const auto& w:outfit.all())if(w.kind==ItemKind::object)take_off(w,out);return Result::ok;}
    if(!call.has_option || option.empty() || clothing_layer(option))return Result::option;
    const auto point=attachment_point(option);
    const auto id=session::parse_uuid(option);
    if(command.of==Of::path && (point || id))return Result::option;
    if(point)return on_points({&*point,1});
    if(id) {
        const auto* worn=outfit.find(outfit.item_of ? outfit.item_of(*id) : std::string());
        if(worn && worn->kind==ItemKind::object)take_off(*worn,out);
        return Result::ok;
    }
    if(const auto at=find(option);at!=none && at) {pick(at,command,outfit,out,seen);return Result::ok;}
    if(const auto group=attachment_group(option);command.of==Of::any && !group.empty())return on_points(group);
    return Result::option;
}
std::vector<std::string> displaced(std::span<const Picked::Wear> wear,const SharedTree& tree,const Outfit& outfit,const std::function<bool(const Worn&)>& may_go) {
    std::set<std::string_view> kept;std::set<std::pair<ItemKind,std::uint8_t>> room;
    for(const auto& w:wear) {kept.insert(w.item);if(w.replace && w.kind!=ItemKind::body_part)room.emplace(w.kind,w.place);}
    std::vector<std::string> out;
    for(const auto& w:outfit.all())if(room.contains({w.kind,w.place}) && !kept.contains(w.item) && !w.nostrip && !tree.nostrip(w.item) && (!may_go || may_go(w)))out.push_back(w.item);
    return out;
}

// ---- Folder locks

FolderLocks::FolderLocks(std::shared_ptr<const SharedTree> tree,const Outfit& outfit,std::span<const Entry> entries):tree_(std::move(tree)) {
    if(!tree_ || !tree_->exists())return;
    // For each way, attaching in the low byte and detaching in the high one. A lock that found its folder by what is worn
    // is weaker than one that names it: an exception for the same folder lifts it.
    enum : unsigned { lock=1,lock_all=2,free=4,free_all=8,worn_lock=16,worn_lock_all=32,ways=8 };
    std::map<Uuid,std::vector<const Entry*>> objects;
    for(const auto& e:entries)if(e.behaviour>=Behaviour::attachthis && e.behaviour<=Behaviour::detachallthis_except)objects[e.object].push_back(&e);
    const auto& nodes=tree_->nodes_;
    std::vector<std::uint16_t> marks;
    std::vector<std::uint8_t> here(nodes.size()),above(nodes.size());
    for(const auto& [object,held]:objects) {
        marks.assign(nodes.size(),0);
        bool locks=false;
        for(const auto* e:held) {
            unsigned mark=0;
            switch(e->behaviour) {
                case Behaviour::attachthis: mark=lock;break;case Behaviour::attachallthis: mark=lock_all;break;
                case Behaviour::detachthis: mark=lock<<ways;break;case Behaviour::detachallthis: mark=lock_all<<ways;break;
                case Behaviour::attachthis_except: mark=free;break;case Behaviour::attachallthis_except: mark=free_all;break;
                case Behaviour::detachthis_except: mark=free<<ways;break;case Behaviour::detachallthis_except: mark=free_all<<ways;break;
                default: continue;
            }
            std::vector<std::string> items;
            const auto worn=e->restricts() ? worn_items(object,e->has_option,e->option,outfit,items) : Result::option;
            if(worn==Result::option) {
                // A path: also one that is gone since, which then locks nothing.
                if(const auto at=tree_->find(e->option);at!=SharedTree::none) {marks[at]|=std::uint16_t(mark);locks|=e->restricts();}
            } else for(const auto& item:items)for(const auto at:tree_->homes(item)) {marks[at]|=std::uint16_t(mark*worn_lock);locks=true;}
        }
        if(!locks)continue;
        if(nodes_.empty())nodes_.assign(nodes.size(),0);
        for(std::size_t i=0;i<nodes.size();++i) { // parents come first
            const auto parent=nodes[i].parent;
            here[i]=above[i]=0;
            for(const unsigned way:{0u,1u}) {
                const unsigned mark=marks[i]>>(way*ways)&255,bit=1u<<way;
                const unsigned from_above=parent==SharedTree::none ? 0 : above[parent]&bit;
                const unsigned nearer=nodes[i].folded ? here[parent]&bit : from_above; // it counts as its parent's own
                above[i]|=std::uint8_t(mark&lock_all ? bit : mark&free_all ? 0 : mark&worn_lock_all ? bit : from_above);
                here[i]|=std::uint8_t(mark&(lock|lock_all) ? bit : mark&(free|free_all) ? 0 : mark&(worn_lock|worn_lock_all) ? bit : nearer);
            }
            nodes_[i]|=here[i];
        }
    }
    if(std::ranges::none_of(nodes_,[](std::uint8_t held) {return held!=0;}))nodes_.clear();
}
bool FolderLocks::locked(std::string_view item,std::uint8_t way) const {
    if(nodes_.empty())return false;
    const auto it=tree_->places_.find(item);
    return it!=tree_->places_.end() && std::ranges::any_of(it->second,[&](std::uint32_t t) {return (nodes_[tree_->things_[t].node]&way)!=0;});
}
std::map<std::string,FolderLocks::Hold,std::less<>> FolderLocks::folders() const {
    std::map<std::string,Hold,std::less<>> out;
    for(std::size_t i=0;i<nodes_.size();++i)if(nodes_[i]) {
        const auto& nodes=tree_->nodes_;
        out[nodes[i].id]=Hold::locked;
        for(auto up=nodes[i].parent;up!=SharedTree::none;up=nodes[up].parent)out.emplace(nodes[up].id,Hold::above);
    }
    return out;
}
}
