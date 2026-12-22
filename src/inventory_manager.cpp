#include "inventory_manager.h"
#include "session.h"
#include <algorithm>

namespace prism {
namespace {
using session::InventoryItem;
bool is_object(const InventoryItem& item) {return item.type=="object" || item.type=="6";}
bool is_bodypart(const InventoryItem& item) {return item.type=="bodypart" || item.type=="13";}
bool is_clothing(const InventoryItem& item) {return item.type=="clothing" || item.type=="5";}
// The attach request for an item (RezMultipleAttachmentsFromInv), or the detach (DetachAttachmentIntoInv: the id alone).
std::optional<session::AttachmentItem> attachment_item(const InventoryItem& item) {
    const auto id=session::parse_uuid(item.id),owner=session::parse_uuid(item.owner);
    if(!id || !owner || item.name.size()>254 || item.description.size()>254 || item.name.find('\0')!=item.name.npos || item.description.find('\0')!=item.description.npos)return std::nullopt;
    session::AttachmentItem out{*id,*owner,item.flags,item.group_mask,item.everyone_mask,item.next_owner_mask,item.name,item.description};
    out.inventory_type=is_object(item) ? std::uint8_t(item.inventory_type=="attach" || item.inventory_type=="17" ? 17 : 6) : std::uint8_t(18);
    return out;
}
constexpr auto attach_wait=std::chrono::seconds(30),attach_retry=std::chrono::seconds(8),wearable_wait=std::chrono::seconds(20),folder_wait=std::chrono::seconds(20);
}

bool InventoryManager::apply(Change change) {
    if(change.wear.empty() && change.take_off.empty() && change.outfit.empty())return false;
    if(queue_.size()>=32)return false;
    queue_.push_back(std::move(change));++revision_;return true;
}

bool InventoryManager::wear_folder(const std::string& folder,bool add) {
    if(!inventory_)return false;
    const auto snapshot=inventory_->outfit_wear_snapshot(folder,true);if(!snapshot)return false;
    Change change;
    for(const auto& item:snapshot->desired)change.wear.push_back(item.id);
    if(!add) {
        // The whole outfit: what is worn and not in the folder comes off (body parts stay; the folder's replace them).
        std::set<std::string> wanted;for(const auto& item:snapshot->desired)wanted.insert(item.id);
        for(const auto& item:snapshot->current)if(!is_bodypart(item) && !wanted.contains(item.id))change.take_off.push_back(item.id);
        for(const auto& id:attached_)if(!wanted.contains(id) && std::find(change.take_off.begin(),change.take_off.end(),id)==change.take_off.end())change.take_off.push_back(id);
        const auto outfits=inventory_->outfits({},false).outfits;
        if(std::any_of(outfits.begin(),outfits.end(),[&](const auto& f){return f.id==folder;}))change.outfit=folder;
    }
    return apply(std::move(change));
}

bool InventoryManager::take_off_folder(const std::string& folder) {
    if(!inventory_)return false;
    const auto snapshot=inventory_->outfit_wear_snapshot(folder,true);if(!snapshot)return false;
    Change change;for(const auto& item:snapshot->desired)if(!is_bodypart(item))change.take_off.push_back(item.id);
    return apply(std::move(change));
}

bool InventoryManager::pending(const std::string& item) const {
    if(waiting_.contains(item))return true;
    if(!inventory_)return false;
    auto resolved=inventory_->clothing(item);if(!resolved)resolved=inventory_->attachment(item);
    return resolved && waiting_.contains(resolved->id);
}

// Works a change out against what is worn now and sends its folder change; false when there was nothing to send.
bool InventoryManager::start(const Change& change,Clock::time_point now) {
    const auto targets=inventory_->outfit_link_targets();
    if(!targets){notice_="Your outfit is still loading; try again in a moment.";return false;}
    const auto resolve=[&](const std::string& id){auto item=inventory_->clothing(id);if(!item)item=inventory_->attachment(id);return item;};
    // What is worn is what the Current Outfit folder links to. Something worn whose own folder has not loaded yet (a
    // large inventory takes minutes to come in) is known by its id alone, and that is enough to put something else on
    // or take it off: the reference viewer attaches without looking at the folder at all. Only a body part needs
    // more, the one it replaces.
    std::set<std::string> linked=*targets;std::map<unsigned,std::string> bodyparts;bool unknown=false;
    for(const auto& id:*targets) {
        const auto item=resolve(id);if(!item){unknown=true;continue;}
        linked.insert(item->id);if(is_bodypart(*item))bodyparts[item->flags&255]=item->id;
    }
    if(unknown)for(const auto& id:change.wear)if(const auto item=resolve(id);item && is_bodypart(*item) && !bodyparts.contains(unsigned(item->flags&255)))
        {notice_="Your outfit is still loading; try again in a moment.";return false;}
    Active active;session::OutfitLinkEdit edit;std::set<std::string> wearing;
    active.asker=change.asker;
    WearGate* gate=gate_ && gate_->holds() ? gate_ : nullptr;
    // Only the person is told: a script asks for what it can get.
    const auto refused=[&] {if(!change.asker.before && !change.asker.returning)notice_=session::gate_refusal;};
    for(const auto& id:change.wear)if(const auto item=resolve(id))wearing.insert(item->id);
    for(const auto& id:change.take_off) {
        const auto item=resolve(id);if(!item || is_bodypart(*item) || wearing.contains(item->id))continue;
        const auto uuid=session::parse_uuid(item->id);if(!uuid)continue;
        if(gate && !gate->may_take_off(*item,change.asker)) {refused();continue;}
        if(linked.contains(item->id))edit.remove.push_back(*uuid);
        if(is_clothing(*item)){if(linked.contains(item->id))active.wearables[item->id]=false;continue;}
        if(attached_.contains(item->id))if(auto request=attachment_item(*item))active.detach.push_back({std::move(*request),false});
    }
    std::set<std::string> added;
    for(const auto& id:change.wear) {
        const auto item=resolve(id);if(!item || !added.insert(item->id).second)continue;
        const auto uuid=session::parse_uuid(item->id);if(!uuid)continue;
        const unsigned wearable=unsigned(item->flags&255);
        const auto chosen=change.points.find(id);const auto point=chosen==change.points.end() ? std::uint8_t(0) : chosen->second;
        // One that is on already is only in the list to stay on.
        if(gate && (is_object(*item) ? !attached_.contains(item->id) : !linked.contains(item->id)) && !gate->may_wear(*item,point,change.asker)) {refused();continue;}
        if(!linked.contains(item->id)) {
            session::OutfitLink link;link.item=*uuid;link.name=item->name;
            if(is_object(*item))link.inventory_type=std::uint8_t(item->inventory_type=="attach" || item->inventory_type=="17" ? 17 : 6);
            else {link.inventory_type=18;link.wearable=wearable;}
            edit.add.push_back(std::move(link));
            if(!is_object(*item))active.wearables[item->id]=true;
        }
        // A body part replaces the one of its type.
        if(is_bodypart(*item))if(const auto old=bodyparts.find(wearable);old!=bodyparts.end() && old->second!=item->id) {
            if(const auto previous=session::parse_uuid(old->second))edit.remove.push_back(*previous);
            active.wearables[old->second]=false;
        }
        if(is_object(*item) && !attached_.contains(item->id))if(auto request=attachment_item(*item)) {
            if(point)request->point=point;
            active.attach.push_back({std::move(*request),true});
        }
    }
    if(!change.outfit.empty())if(const auto folder=session::parse_uuid(change.outfit)) {
        edit.outfit=*folder;
        for(const auto& outfit:inventory_->outfits({},false).outfits)if(outfit.id==change.outfit)edit.outfit_name=outfit.name;
    }
    if(edit.add.size()+edit.remove.size()>256){notice_="That is too many items to change at once.";return false;}
    active.since=now;
    for(const auto& [id,on]:active.wearables) {
        auto& waiting=waiting_[id];waiting.on=on;waiting.object=false;waiting.since=now;waiting.deadline=now+attach_wait+wearable_wait;
    }
    for(const auto* list:{&active.attach,&active.detach})for(const auto& action:*list) {
        auto& waiting=waiting_[session::inventory_uuid(action.item.id)];
        waiting.on=action.attach;waiting.object=true;waiting.sent=false;waiting.retried=false;waiting.item=action.item;waiting.name=action.item.name;waiting.asker=change.asker;
        waiting.since=now;waiting.deadline=now+attach_wait+attach_wait;
    }
    wearables_.insert(active.wearables.begin(),active.wearables.end());
    if(edit.add.empty() && edit.remove.empty() && !edit.outfit) {
        if(active.attach.empty() && active.detach.empty())return false;
        send_attachments(active,now);return false; // nothing to wait for in the folder
    }
    edit.ticket=active.ticket=next_ticket_++;
    if(!session_->outfit_links(std::move(edit))) {
        notice_="Your outfit can't be changed right now.";
        for(const auto& [id,on]:active.wearables){waiting_.erase(id);wearables_.erase(id);}
        for(const auto* list:{&active.attach,&active.detach})for(const auto& action:*list)waiting_.erase(session::inventory_uuid(action.item.id));
        return false;
    }
    active_=std::move(active);
    return true;
}

// The folder has the change: detach what came off, attach what went on (the circuit batches the attaches).
void InventoryManager::send_attachments(Active& active,Clock::time_point now) {
    std::vector<session::AttachmentAction> actions;
    for(const auto* list:{&active.detach,&active.attach})for(const auto& action:*list)if(still_allowed(action,active.asker))actions.push_back(action);
    if(actions.empty())return;
    const bool sent=session_->attachment_actions(actions);
    for(const auto& action:actions)if(auto found=waiting_.find(session::inventory_uuid(action.item.id));found!=waiting_.end()) {
        found->second.sent=sent;found->second.since=now;found->second.deadline=now+attach_wait;
        if(sent && gate_ && gate_->holds())gate_->sent(found->first,action.attach,action.item.point,active.asker);
    }
    ++revision_;
}

bool InventoryManager::still_allowed(const session::AttachmentAction& action,const WearGate::Asker& asker) {
    if(!gate_ || !gate_->holds())return true;
    const auto id=session::inventory_uuid(action.item.id);
    const auto item=inventory_->attachment(id);
    if(!item || (action.attach ? gate_->may_wear(*item,action.item.point,asker) : gate_->may_take_off(*item,asker)))return true;
    if(!asker.before)notice_=session::gate_refusal;
    waiting_.erase(id);++revision_;
    // The outfit folder has changed already. One that stays on is linked again by link_worn.
    if(action.attach) {session::OutfitLinkEdit edit;edit.remove.push_back(action.item.id);session_->outfit_links(std::move(edit));}
    else {link_check_=true;link_looks_=0;}
    return false;
}

void InventoryManager::update(session::Session* session,std::shared_ptr<session::Inventory> inventory,const std::set<std::string>& attached,bool attachments_ready,Clock::time_point now) {
    if(session!=session_ || inventory!=inventory_){reset();session_=session;inventory_=std::move(inventory);}
    if(attached!=attached_) {
        attached_=attached;attached_changed_=now;link_check_=true;link_looks_=0;
        std::erase_if(link_asked_,[&](const auto& entry){return !attached_.contains(entry.first);});
    }
    attachments_ready_=attachments_ready;
    if(!session_ || !inventory_)return;
    for(auto& [ticket,error]:session_->poll_outfit_links()) {
        if(!active_ || ticket!=active_->ticket)continue;
        if(!error.empty()) {
            notice_="Your outfit could not be changed: "+error+".";
            for(const auto& [id,on]:active_->wearables){waiting_.erase(id);wearables_.erase(id);}
            for(const auto* list:{&active_->attach,&active_->detach})for(const auto& action:*list)waiting_.erase(session::inventory_uuid(action.item.id));
        } else send_attachments(*active_,now);
        active_.reset();++revision_;
    }
    // A folder change that never answers lets the next one go.
    if(active_ && now-active_->since>std::chrono::seconds(60)){notice_="Your outfit change did not finish; check what you are wearing.";active_.reset();++revision_;}
    // What is on its way: done when the avatar (attachments) or the folder (clothing) shows it.
    // Only asked for while something is on its way: it reads the whole outfit folder under the inventory's lock,
    // a third of a millisecond of every frame.
    const auto worn=waiting_.empty() ? std::optional<std::set<std::string>>{} : inventory_->worn_clothing();
    for(auto it=waiting_.begin();it!=waiting_.end();) {
        auto& [id,w]=*it;
        const bool done=w.object ? attachments_ready_ && attached_.contains(id)==w.on : worn && worn->contains(id)==w.on;
        if(done){wearables_.erase(id);it=waiting_.erase(it);++revision_;continue;}
        if(w.object && w.sent && w.on && !w.retried && now-w.since>=attach_retry) {
            // One more ask, as the reference viewer may ask again after five seconds.
            const session::AttachmentAction again{w.item,true};const auto asker=w.asker;++it;
            if(!still_allowed(again,asker))continue; // it is out of waiting_
            --it;if(session_->attachment_actions({again})){w.retried=true;}
        } else if(w.object && !w.sent && !active_) {
            const session::AttachmentAction late{w.item,w.on};const auto asker=w.asker;++it;
            if(!still_allowed(late,asker))continue;
            --it;if(session_->attachment_actions({late})) {
                w.sent=true;w.since=now;w.deadline=now+attach_wait;
                if(gate_ && gate_->holds())gate_->sent(id,late.attach,late.item.point,asker);
            }
        }
        if(now>=w.deadline) {
            if(w.object)notice_=(w.name.empty() ? std::string("An attachment") : w.name)+(w.on ? " did not attach." : " did not detach.");
            wearables_.erase(id);it=waiting_.erase(it);++revision_;continue;
        }
        ++it;
    }
    // The outfit folder is fetched again after every change to it: a change asked for meanwhile waits for it.
    if(active_ || queue_.empty())queue_wait_={};
    else if(queue_wait_==Clock::time_point{})queue_wait_=now;
    if(!active_ && !queue_.empty() && (now-queue_wait_>=folder_wait || inventory_->outfit_link_targets())) {
        queue_wait_={};
        while(!queue_.empty()) {
            const auto change=std::move(queue_.front());queue_.pop_front();++revision_;
            if(start(change,now))break;
        }
    }
    if(link_check_ && attachments_ready_ && !active_ && queue_.empty() && waiting_.empty() && now-attached_changed_>=std::chrono::seconds(5) && now>=link_due_)link_worn(now);
}

void InventoryManager::link_worn(Clock::time_point now) {
    link_due_=now+std::chrono::seconds(15);
    if(++link_looks_>40){link_check_=false;return;}
    const auto linked=inventory_->outfit_link_targets();if(!linked)return; // the folder is being fetched: looked at again
    session::OutfitLinkEdit edit;std::vector<std::string> asking;bool unknown=false;
    for(const auto& id:attached_) {
        if(linked->contains(id))continue;
        // Not in the inventory: a temporary attachment, or an item whose folder has not loaded yet.
        const auto item=inventory_->attachment(id);const auto uuid=session::parse_uuid(id);
        if(!item || item->id!=id || !uuid){unknown=true;continue;}
        if(const auto asked=link_asked_.find(id);asked!=link_asked_.end() && asked->second>=2)continue;
        session::OutfitLink link;link.item=*uuid;link.name=item->name;
        link.inventory_type=std::uint8_t(item->inventory_type=="attach" || item->inventory_type=="17" ? 17 : 6);
        edit.add.push_back(std::move(link));asking.push_back(id);
    }
    // Looked at again after asking (the link may not have gone in) and while an item is not in the inventory yet.
    if(!asking.empty() && session_->outfit_links(std::move(edit)))for(const auto& id:asking)++link_asked_[id];
    link_check_=!asking.empty() || unknown;
}

void InventoryManager::reset() {
    queue_.clear();active_.reset();waiting_.clear();wearables_.clear();attached_.clear();link_asked_.clear();link_check_=false;queue_wait_={};++revision_;
}
}
