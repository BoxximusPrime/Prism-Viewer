// Edits made in the Inventory and Outfits windows: shown at once, sent to the server one at a time, undone when it
// refuses them (inventory.h, "Edits made in the Inventory and Outfits windows").
//
// Each edit (Op) is a list of steps (Change) applied to the model the moment it is made. The folders an edit touches are
// held while it is pending: what the server sends for them is set aside (held_batch_locked), so an answer fetched before
// the server had the edit cannot undo it on screen. Edits go out strictly in the order made, one at a time, each only
// after the one before has been confirmed or undone; so the server always sees them in the user's order, and an edit
// never goes out on top of one that failed.
//
// Once the server has taken an edit its folders are fetched again. A move or a copy is only confirmed when the fetched
// folders show it (the region answers a move before it has always made it); an AIS request answers for itself. What the
// fetch brings then replaces what was shown, so where the server stored something differently (a name it cleaned up),
// its version is what stays.
//
// An edit that fails is undone step by step, newest first, each step only where the entry still shows it; its folders
// are fetched again. Edits made after it that act on a folder it was making, and permanent deletions resting on it
// (Op::watch), are undone and dropped with it.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "inventory.h"
#include "rlv_shared.h"
#include "ao_notecard.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <random>

namespace prism::session {
namespace {
bool is_link(const InventoryItem& item) {return item.type=="link" || item.type=="24";}
bool is_folder_link(const InventoryItem& item) {return item.type=="link_f" || item.type=="25";}
const std::string& link_target(const InventoryItem& item) {return item.linked.empty()?item.asset:item.linked;}
bool is_object(const InventoryItem& item) {return item.type=="object" || item.type=="6";}
bool is_clothing(const InventoryItem& item) {return item.type=="clothing" || item.type=="5";}
bool is_bodypart(const InventoryItem& item) {return item.type=="bodypart" || item.type=="13";}
bool wearable(const InventoryItem& item) {return is_object(item) || is_clothing(item) || is_bodypart(item);}
std::int64_t seconds_now() {return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
bool same_terms(const InventoryItem& a,const InventoryItem& b) {
    return a.group_mask==b.group_mask && a.everyone_mask==b.everyone_mask && a.next_owner_mask==b.next_owner_mask && a.sale_type==b.sale_type && a.sale_price==b.sale_price;
}
void copy_terms(const InventoryItem& from,InventoryItem& to) {
    to.group_mask=from.group_mask; to.everyone_mask=from.everyone_mask; to.next_owner_mask=from.next_owner_mask; to.sale_type=from.sale_type; to.sale_price=from.sale_price;
}
template<class Set> void swap_id(Set& set,const std::string& from,const std::string& to) {if (set.erase(from)) set.insert(to);}
void swap_id(std::string& value,const std::string& from,const std::string& to) {if (value==from) value=to;}
// Outfit names as the server takes them: no line breaks, at most 254 bytes, trimmed.
std::optional<std::string> outfit_name(const std::string& name) {
    const auto first=name.find_first_not_of(" \t\r\n"),last=name.find_last_not_of(" \t\r\n");
    if (first==name.npos || name.size()>254 || name.find_first_of("\r\n")!=name.npos || name.find('\0')!=name.npos) return {};
    return name.substr(first,last-first+1);
}
// Collection category and set names: at most 63 bytes, no slashes or line breaks, trimmed.
std::optional<std::string> collection_name(const std::string& name) {
    const auto first=name.find_first_not_of(" \t\r\n"),last=name.find_last_not_of(" \t\r\n");
    if (first==name.npos || name.size()>63 || name.find_first_of("/\r\n")!=name.npos || name.find('\0')!=name.npos) return {};
    return name.substr(first,last-first+1);
}
std::string ascii_lower(std::string text) {for (auto& c:text) c=char(std::tolower(static_cast<unsigned char>(c)));return text;}
}

std::string Inventory::make_id() const {
    Uuid id{};
    if (BCryptGenRandom(nullptr,id.data(),ULONG(id.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0) {
        std::random_device random; for (auto& byte:id) byte=std::uint8_t(random());
    }
    id[6]=std::uint8_t((id[6]&0x0f)|0x40); id[8]=std::uint8_t((id[8]&0x3f)|0x80);
    return inventory_uuid(id);
}
bool Inventory::held_locked(std::string_view folder) const {
    const std::string key(folder);
    return std::any_of(ops_.begin(),ops_.end(),[&](const Op& op){return op.folders.contains(key);});
}
std::optional<std::string> Inventory::take_notice() {
    std::lock_guard lock(mutex_);
    if (notices_.empty()) return {};
    auto notice=std::move(notices_.front()); notices_.pop_front(); return notice;
}
std::string Inventory::resolve(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto found=resolved_.find(id);
    return found==resolved_.end()?std::string(id):found->second;
}
bool Inventory::placeholder(std::string_view id) const { std::lock_guard lock(mutex_); return placeholders_.contains(id); }

// --- The model, one step at a time ---------------------------------------------------------------------------------

void Inventory::place_item_locked(const std::string& id,const std::string& parent) {
    const auto item=items_.find(id);
    if (item==items_.end() || item->second.parent==parent || !folders_.contains(parent)) return;
    if (auto siblings=child_items_.find(item->second.parent);siblings!=child_items_.end()) std::erase(siblings->second,id);
    invalidate_folder_date_locked(item->second.parent);
    item->second.parent=parent; child_items_[parent].push_back(id); invalidate_folder_date_locked(parent);
}
void Inventory::place_folder_locked(const std::string& id,const std::string& parent) {
    const auto folder=folders_.find(id);
    if (folder==folders_.end() || folder->second.parent==parent || !folders_.contains(parent)) return;
    // Never below itself: undoing a move after a later one put its old parent inside it would make a loop.
    std::string_view above=parent;
    for (unsigned depth=0;depth<=128 && !above.empty();++depth) {
        if (above==id) return;
        const auto next=folders_.find(above); if (next==folders_.end()) break; above=next->second.parent;
    }
    if (auto siblings=child_folders_.find(folder->second.parent);siblings!=child_folders_.end()) std::erase(siblings->second,id);
    invalidate_folder_date_locked(folder->second.parent);
    folder->second.parent=parent; child_folders_[parent].push_back(id); invalidate_folder_date_locked(parent);
}
void Inventory::erase_item_locked(const std::string& id) {
    const auto item=items_.find(id); if (item==items_.end()) return;
    if (auto siblings=child_items_.find(item->second.parent);siblings!=child_items_.end()) std::erase(siblings->second,id);
    invalidate_folder_date_locked(item->second.parent);
    favorite_ids_.erase(id); placeholders_.erase(id); items_.erase(item);
}
void Inventory::erase_folder_locked(const std::string& id) {
    const auto folder=folders_.find(id);
    if (folder==folders_.end() || id==root_ || id==library_root_) return;
    const auto parent=folder->second.parent;
    // Whatever is still inside goes with it (steps remove contents first; this only catches what they did not know).
    if (auto children=child_folders_.find(id);children!=child_folders_.end()) {const auto nested=children->second;for (const auto& child:nested) erase_folder_locked(child);}
    if (auto items=child_items_.find(id);items!=child_items_.end()) {const auto nested=items->second;for (const auto& item:nested) erase_item_locked(item);}
    if (auto siblings=child_folders_.find(parent);siblings!=child_folders_.end()) std::erase(siblings->second,id);
    child_folders_.erase(id); child_items_.erase(id);
    queued_.erase(id); std::erase(queue_,id); forced_.erase(id); deferred_.erase(id); invalidated_.erase(id);
    expanded_.erase(id); expanded_pins_.erase(id); search_collapsed_.erase(id);
    if (selected_==id) selected_=folders_.contains(parent)?parent:root_;
    for (auto& tree:filtered_trees_) {tree.collapsed.erase(id);if (tree.selected==id) tree.selected.clear();}
    invalidate_folder_date_locked(parent); folder_dates_.erase(id);
    favorite_ids_.erase(id); placeholders_.erase(id);
    folders_.erase(id);
}
void Inventory::apply_change_locked(const Change& c) {
    switch (c.kind) {
    case Change::parent: if (c.folder) place_folder_locked(c.id,c.after); else place_item_locked(c.id,c.after); break;
    case Change::name:
        if (c.folder) {if (auto f=folders_.find(c.id);f!=folders_.end()) {f->second.name=c.after;f->second.sort_key=inventory_folded(c.after);}}
        else if (auto i=items_.find(c.id);i!=items_.end()) {i->second.name=c.after;i->second.sort_key=inventory_folded(c.after);}
        break;
    case Change::description: if (auto i=items_.find(c.id);i!=items_.end()) i->second.description=c.after; break;
    case Change::thumbnail: if (auto f=folders_.find(c.id);f!=folders_.end()) f->second.thumbnail=c.after; break;
    case Change::favorite:
        if (c.folder) {if (auto f=folders_.find(c.id);f!=folders_.end()) {f->second.favorite=c.now;index_favorite_locked(c.id,c.now);}}
        else if (auto i=items_.find(c.id);i!=items_.end()) {i->second.favorite=c.now;index_favorite_locked(c.id,c.now);}
        break;
    case Change::terms: if (auto i=items_.find(c.id);i!=items_.end()) copy_terms(c.terms_after,i->second); break;
    case Change::remove_item: erase_item_locked(c.id); break;
    case Change::remove_folder: erase_folder_locked(c.id); break;
    case Change::add_item:
        if (!items_.contains(c.id) && folders_.contains(c.item.parent)) {
            items_.emplace(c.id,c.item); child_items_[c.item.parent].push_back(c.id); placeholders_.insert(c.id); invalidate_folder_date_locked(c.item.parent);
        }
        break;
    case Change::add_folder:
        if (!folders_.contains(c.id) && folders_.contains(c.record.parent)) {
            folders_.emplace(c.id,c.record); child_folders_[c.record.parent].push_back(c.id); placeholders_.insert(c.id); invalidate_folder_date_locked(c.record.parent);
        }
        break;
    }
}
// Each step is put back only where the entry still shows it: a later edit of the same entry stays.
void Inventory::undo_change_locked(const Change& c) {
    switch (c.kind) {
    case Change::parent:
        if (c.folder) {if (auto f=folders_.find(c.id);f!=folders_.end() && f->second.parent==c.after) place_folder_locked(c.id,c.before);}
        else if (auto i=items_.find(c.id);i!=items_.end() && i->second.parent==c.after) place_item_locked(c.id,c.before);
        break;
    case Change::name:
        if (c.folder) {if (auto f=folders_.find(c.id);f!=folders_.end() && f->second.name==c.after) {f->second.name=c.before;f->second.sort_key=inventory_folded(c.before);}}
        else if (auto i=items_.find(c.id);i!=items_.end() && i->second.name==c.after) {i->second.name=c.before;i->second.sort_key=inventory_folded(c.before);}
        break;
    case Change::description: if (auto i=items_.find(c.id);i!=items_.end() && i->second.description==c.after) i->second.description=c.before; break;
    case Change::thumbnail: if (auto f=folders_.find(c.id);f!=folders_.end() && f->second.thumbnail==c.after) f->second.thumbnail=c.before; break;
    case Change::favorite:
        if (c.folder) {if (auto f=folders_.find(c.id);f!=folders_.end() && f->second.favorite==c.now) {f->second.favorite=c.was;index_favorite_locked(c.id,c.was);}}
        else if (auto i=items_.find(c.id);i!=items_.end() && i->second.favorite==c.now) {i->second.favorite=c.was;index_favorite_locked(c.id,c.was);}
        break;
    case Change::terms:
        if (auto i=items_.find(c.id);i!=items_.end()) {
            if (same_terms(i->second,c.terms_after)) copy_terms(c.item,i->second);
            // The agent's own rights, which only a masks edit changes.
            if (i->second.base_mask==c.terms_after.base_mask && i->second.owner_mask==c.terms_after.owner_mask) {i->second.base_mask=c.item.base_mask;i->second.owner_mask=c.item.owner_mask;}
        }
        break;
    case Change::remove_item:
        if (!items_.contains(c.id) && folders_.contains(c.item.parent)) {
            items_.emplace(c.id,c.item); child_items_[c.item.parent].push_back(c.id); invalidate_folder_date_locked(c.item.parent);
            if (c.item.favorite) index_favorite_locked(c.id,true);
        }
        break;
    case Change::remove_folder:
        if (!folders_.contains(c.id) && folders_.contains(c.record.parent)) {
            folders_.emplace(c.id,c.record); child_folders_[c.record.parent].push_back(c.id); invalidate_folder_date_locked(c.record.parent);
            if (c.record.favorite && c.record.owner==agent_) index_favorite_locked(c.id,true);
        }
        break;
    case Change::add_item: if (placeholders_.contains(c.id)) erase_item_locked(c.id); break;
    case Change::add_folder: if (placeholders_.contains(c.id)) erase_folder_locked(c.id); break;
    }
}
// A folder's contents as steps that delete them, deepest first, so undoing (newest first) puts each folder back before
// what was in it. Applied as it goes.
void Inventory::remove_subtree_locked(Op& op,const std::string& folder,bool include_self) {
    const auto walk=[&](auto&& self,const std::string& id,unsigned depth)->void {
        if (depth>128) return;
        if (auto children=child_folders_.find(id);children!=child_folders_.end()) {const auto nested=children->second;for (const auto& child:nested) self(self,child,depth+1);}
        if (auto items=child_items_.find(id);items!=child_items_.end()) {
            const auto nested=items->second;
            for (const auto& key:nested) if (const auto item=items_.find(key);item!=items_.end()) {
                Change change; change.kind=Change::remove_item; change.id=key; change.item=item->second;
                op.changes.push_back(std::move(change)); apply_change_locked(op.changes.back());
            }
        }
        if (id==folder && !include_self) return;
        if (const auto record=folders_.find(id);record!=folders_.end()) {
            Change change; change.kind=Change::remove_folder; change.id=id; change.folder=true; change.record=record->second;
            op.changes.push_back(std::move(change)); apply_change_locked(op.changes.back());
        }
    };
    walk(walk,folder,0);
}
// The folders from `folder` up to Trash, Trash itself left out; empty when it is not in Trash.
std::vector<std::string> Inventory::trash_chain_locked(std::string_view folder) const {
    std::vector<std::string> chain;
    for (unsigned depth=0;depth<=128 && !folder.empty();++depth) {
        const auto found=folders_.find(folder);
        if (found==folders_.end() || found->second.owner!=agent_) return {};
        if (found->second.preferred_type==14) return chain;
        chain.push_back(found->first); folder=found->second.parent;
    }
    return {};
}
std::vector<std::string> Inventory::descendants_locked(std::string_view folder) const {
    std::vector<std::string> out; std::vector<std::string> pending{std::string(folder)}; std::set<std::string> seen;
    while (!pending.empty()) {
        auto key=std::move(pending.back()); pending.pop_back();
        if (!seen.insert(key).second) continue;
        if (auto children=child_folders_.find(key);children!=child_folders_.end()) for (const auto& child:children->second) {out.push_back(child);pending.push_back(child);}
    }
    return out;
}

// --- The queue ---------------------------------------------------------------------------------------------------

std::uint64_t Inventory::queue_op_locked(Op op) {
    if (ops_.size()>=256) {
        // Planning may already have shown some of it (a deletion takes things out as it plans).
        for (auto change=op.changes.rbegin();change!=op.changes.rend();++change) undo_change_locked(*change);
        rebuild_locked(); return 0;
    }
    op.ticket=next_ticket_++;
    for (const auto& change:op.changes) apply_change_locked(change);
    ops_.push_back(std::move(op));
    ++op_epoch_; operation_error_.clear();
    rebuild_locked(); changed_.notify_all();
    return ops_.back().ticket;
}
// The oldest edit, ready to go: false when there is none. One acting on a folder made here that the server never made
// cannot go (dropping it with that folder's edit normally sees to this first).
bool Inventory::prepare_head_locked() {
    while (!ops_.empty()) {
        auto& head=ops_.front();
        if (head.phase!=Op::Phase::queued) return true;
        // An edit the circuit sends waits for a region; one that cannot be sent for a minute is given up.
        if (head.deadline==std::chrono::steady_clock::time_point{}) head.deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
        if (std::any_of(head.uses.begin(),head.uses.end(),[&](const std::string& id){return placeholders_.contains(id) && folders_.contains(id);})) {
            fail_head_locked("what it acts on was not made"); rebuild_locked(); continue;
        }
        return true;
    }
    return false;
}
// The server has the oldest edit: fetch its folders again (even ones fully loaded) to see it there.
void Inventory::enter_verify_locked(Op& op,std::set<std::string> folders,std::chrono::seconds wait) {
    op.phase=Op::Phase::verifying; op.verify_after=fetch_started_; op.deadline=std::chrono::steady_clock::now()+wait;
    op.misses.clear(); op.verify.clear();
    for (const auto& id:folders) {
        if (!folders_.contains(id) || placeholders_.contains(id)) continue;
        op.folders.insert(id); op.verify.insert(id); forced_.insert(id);
        if (queued_.contains(id)) std::erase(queue_,id); else queued_.insert(id);
        queue_.push_front(id);
    }
    if (op.verify.empty()) {finish_head_locked();return;}
    changed_.notify_all();
}
void Inventory::finish_head_locked() {
    if (ops_.empty()) return;
    // A move answers here, once the folders show it; the inventory service answers for itself.
    if (const auto& done=ops_.front();done.outfit && done.kind==Op::Kind::move) outfit_results_.push_back({done.ticket,done.edit.kind,true,{},{}});
    const auto folders=std::move(ops_.front().folders);
    ops_.pop_front();
    release_locked(folders);
    ++revision_; changed_.notify_all();
}
// Folders nothing holds any more are fetched if an answer for them was set aside meanwhile.
void Inventory::release_locked(const std::set<std::string>& folders) {
    for (const auto& id:folders) if (!held_locked(id) && deferred_.erase(id)) refresh_locked(id);
}
void Inventory::fail_head_locked(std::string reason) {
    if (ops_.empty()) return;
    // What cannot stand without it: an edit acting on a folder it (or one dropped with it) was making, and a permanent
    // deletion resting on a move it made (what it deletes, or a folder between that and Trash, moved in or out).
    std::vector<std::size_t> dropped{0};
    std::set<std::string> gone,moved;
    const auto note=[&](const Op& op) {
        if (!op.created.empty()) gone.insert(op.created);
        for (const auto& change:op.changes) {
            if (change.kind==Change::add_item) gone.insert(change.id);
            if (change.kind==Change::parent) {moved.insert(change.id);moved.insert(change.before);}
            else if (change.kind>=Change::remove_item) moved.insert(change.id);
        }
    };
    note(ops_.front());
    for (std::size_t n=1;n<ops_.size();++n) {
        const auto& op=ops_[n];
        const bool depends=std::any_of(op.uses.begin(),op.uses.end(),[&](const std::string& id){return gone.contains(id);});
        const bool unsafe=op.destructive && std::any_of(op.watch.begin(),op.watch.end(),[&](const std::string& id){return moved.contains(id);});
        if (depends || unsafe || (op.follows && dropped.back()==n-1)) {dropped.push_back(n);note(op);}
    }
    // Newest first, so each step finds the entries as it left them.
    std::set<std::string> folders;
    for (auto n=dropped.rbegin();n!=dropped.rend();++n) {
        const auto& op=ops_[*n];
        for (auto change=op.changes.rbegin();change!=op.changes.rend();++change) undo_change_locked(*change);
        folders.insert(op.folders.begin(),op.folders.end());
    }
    // One message says why: the failed edit's own. Outfits window edits dropped with it are answered without one.
    const auto& head=ops_.front();
    std::string message=head.failure;
    if (head.outfit && head.kind==Op::Kind::edit && !reason.empty()) message=reason; // the outfit service says what went wrong in full
    else if (!reason.empty()) message+=": "+reason;
    std::size_t later=0;
    for (const auto n:dropped) if (n!=0 && !ops_[n].outfit && !ops_[n].follows) ++later;
    if (later) message+=later==1?" (a later change was undone with it)":" ("+std::to_string(later)+" later changes were undone with it)";
    for (const auto n:dropped) if (ops_[n].outfit) outfit_results_.push_back({ops_[n].ticket,ops_[n].edit.kind,false,n==0?message:std::string{},{}});
    if (head.ao) {ao::EditResult result;result.message=std::move(message);ao_result_=std::move(result);}
    else if (!head.outfit || later) notices_.push_back(std::move(message));
    for (auto n=dropped.rbegin();n!=dropped.rend();++n) ops_.erase(ops_.begin()+std::ptrdiff_t(*n));
    while (notices_.size()>8) notices_.pop_front();
    while (outfit_results_.size()>64) outfit_results_.pop_front();
    // Then what the server has, for everything it touched.
    deferred_.insert(folders.begin(),folders.end());
    release_locked(folders);
    ++op_epoch_; ++revision_; changed_.notify_all();
}
// The server named a folder made here: from now on everything uses its id, the edits still waiting included.
// By value: the caller's ids live in an edit this rewrites (the made-up id is that edit's own `created`); held by
// reference, they would change part way through, and the edits after it would keep the made-up id.
void Inventory::rekey_locked(std::string from,std::string to) {
    if (from==to) return;
    resolved_[from]=to;
    for (auto& [made,real]:resolved_) if (real==from) real=to;
    placeholders_.erase(from);
    if (auto node=folders_.extract(from)) {
        const auto parent=node.mapped().parent;
        if (auto siblings=child_folders_.find(parent);siblings!=child_folders_.end()) {
            std::erase(siblings->second,from);
            if (!folders_.contains(to)) siblings->second.push_back(to);
        }
        if (!folders_.contains(to)) {node.key()=to;node.mapped().id=to;node.mapped().version=-1;folders_.insert(std::move(node));}
        invalidate_folder_date_locked(parent);
    }
    if (auto node=child_folders_.extract(from)) {
        auto& into=child_folders_[to];
        for (const auto& id:node.mapped()) {if (auto f=folders_.find(id);f!=folders_.end()) f->second.parent=to;if (std::find(into.begin(),into.end(),id)==into.end()) into.push_back(id);}
    }
    if (auto node=child_items_.extract(from)) {
        auto& into=child_items_[to];
        for (const auto& id:node.mapped()) {if (auto i=items_.find(id);i!=items_.end()) i->second.parent=to;if (std::find(into.begin(),into.end(),id)==into.end()) into.push_back(id);}
    }
    for (auto* set:{&expanded_,&queued_,&deferred_,&forced_,&invalidated_}) swap_id(*set,from,to);
    swap_id(expanded_pins_,from,to); swap_id(search_collapsed_,from,to); swap_id(favorite_ids_,from,to); swap_id(recent_folders_,from,to);
    swap_id(selected_,from,to);
    for (auto& tree:filtered_trees_) {swap_id(tree.selected,from,to);swap_id(tree.collapsed,from,to);}
    for (const auto& id:placeholders_) if (auto i=items_.find(id);i!=items_.end()) swap_id(i->second.linked,from,to);
    folder_dates_.erase(from);
    for (auto& op:ops_) {
        for (auto* set:{&op.folders,&op.uses,&op.watch,&op.verify}) swap_id(*set,from,to);
        if (auto miss=op.misses.extract(from)) {miss.key()=to;op.misses.insert(std::move(miss));}
        swap_id(op.destination,from,to); swap_id(op.created,from,to);
        for (auto& id:op.items) swap_id(id,from,to);
        swap_id(op.edit.set,from,to); swap_id(op.edit.item,from,to); swap_id(op.edit.group,from,to);
        for (auto& id:op.edit.items) swap_id(id,from,to);
        for (auto& id:op.edit.folders) swap_id(id,from,to);
        for (auto& favorite:op.favorites) swap_id(favorite.id,from,to);
        for (auto& change:op.changes) {
            swap_id(change.id,from,to); swap_id(change.before,from,to); swap_id(change.after,from,to);
            swap_id(change.item.parent,from,to); swap_id(change.item.linked,from,to);
            swap_id(change.record.id,from,to); swap_id(change.record.parent,from,to);
        }
    }
    ++op_epoch_; ++revision_;
}
// Every pending edit shown again, oldest first, after a fetch was written while the model was let go. An edit the
// server has taken does not bring back what it showed in a folder already fetched since.
void Inventory::reapply_ops_locked() {
    for (const auto& op:ops_) for (const auto& change:op.changes) {
        if (op.phase==Op::Phase::verifying && (change.kind==Change::add_item || change.kind==Change::add_folder) &&
            !op.verify.contains(change.kind==Change::add_item?change.item.parent:change.record.parent)) continue;
        apply_change_locked(change);
    }
}
void Inventory::expire_ops_locked(std::chrono::steady_clock::time_point now) {
    if (ops_.empty()) return;
    auto& head=ops_.front();
    if (head.deadline==std::chrono::steady_clock::time_point{} || now<head.deadline) return;
    const bool udp=head.kind==Op::Kind::move || head.kind==Op::Kind::copy || head.kind==Op::Kind::create_item;
    if (head.phase==Op::Phase::verifying && head.kind!=Op::Kind::move) {
        // The server has it; folders that could not be fetched to check come in once nothing holds them.
        deferred_.insert(head.verify.begin(),head.verify.end());
        finish_head_locked(); rebuild_locked(); return;
    }
    std::string reason=head.phase==Op::Phase::queued ? "it could not be sent" : head.phase==Op::Phase::verifying ? "the region did not make it" : "the region did not answer";
    if (udp && head.kind!=Op::Kind::move && head.phase==Op::Phase::sent && !head.arrived.empty())
        reason="only "+std::to_string(head.arrived.size())+" of "+std::to_string(head.expected)+" arrived";
    fail_head_locked(reason); rebuild_locked();
}
void Inventory::count_arrival_locked(const std::string& item,const std::string& parent,std::uint32_t callback,bool known) {
    if (ops_.empty()) return;
    auto& head=ops_.front();
    if ((head.kind!=Op::Kind::copy && head.kind!=Op::Kind::create_item) || head.phase!=Op::Phase::sent) return;
    // Its callback, or (when the event carries none) a new item in its folder.
    const bool ours=callback ? callback==head.callback : !known && head.destination==parent && head.arrived.size()<head.expected;
    if (!ours) return;
    head.arrived.insert(item);
    if (head.arrived.size()>=head.expected) enter_verify_locked(head,{head.destination},std::chrono::seconds(30));
}
// An answer for a folder some edit holds: whether it may be written into the model.
Inventory::Held Inventory::held_batch_locked(const std::string& folder,std::uint64_t seq,bool ok,const std::set<std::string>& received) {
    deferred_.insert(folder); // unless written below, the folder is fetched again once nothing holds it
    auto& head=ops_.front();
    if (head.phase!=Op::Phase::verifying || !head.verify.contains(folder) || seq<=head.verify_after) return Held::keep;
    const auto others=[&]{return std::any_of(ops_.begin()+1,ops_.end(),[&](const Op& op){return op.folders.contains(folder);});};
    bool shows=ok;
    // A move is there once its entries are in the folder they went to and gone from the ones they left; a copy or a
    // new item once what the region sent is in its folder. An AIS request answered for itself.
    if (shows && head.kind==Op::Kind::move) for (const auto& change:head.changes) {
        if (change.after==folder && !received.contains(change.id)) shows=false;
        if (change.before==folder && received.contains(change.id)) shows=false;
    }
    if (shows && (head.kind==Op::Kind::copy || head.kind==Op::Kind::create_item))
        for (const auto& id:head.arrived) if (!received.contains(id)) shows=false;
    if (shows) {
        head.verify.erase(folder);
        const bool write=!others();
        if (write) deferred_.erase(folder);
        if (head.verify.empty()) finish_head_locked();
        return write?Held::merge:Held::keep;
    }
    if (++head.misses[folder]<4) {
        forced_.insert(folder);
        if (queued_.contains(folder)) std::erase(queue_,folder); else queued_.insert(folder);
        queue_.push_front(folder);
        return Held::retry;
    }
    if (head.kind==Op::Kind::move || head.kind==Op::Kind::copy || head.kind==Op::Kind::create_item) {
        // Undone, and this folder is written as the server has it when nothing else holds it.
        fail_head_locked(ok?"the region did not make it":"it could not be confirmed");
        if (held_locked(folder)) return Held::keep;
        deferred_.erase(folder); return ok?Held::merge:Held::keep;
    }
    // An AIS request the server took, in a folder that could not be fetched: it comes in later.
    head.verify.erase(folder);
    if (head.verify.empty()) finish_head_locked();
    return Held::keep;
}

// --- Outfits window edits, worked out as ao::edit_inventory will make them ------------------------------------------

std::string Inventory::child_named_locked(std::string_view parent,std::string_view name) const {
    if (auto children=child_folders_.find(parent);children!=child_folders_.end())
        for (const auto& id:children->second) if (const auto f=folders_.find(id);f!=folders_.end() && f->second.owner==agent_ && f->second.name==name) return id;
    return {};
}
const InventoryItem* Inventory::link_end_locked(const InventoryItem& link) const {
    const InventoryItem* item=&link; std::set<std::string> seen;
    while (is_link(*item)) {
        if (!seen.insert(item->id).second || seen.size()>16) return nullptr;
        const auto next=items_.find(link_target(*item)); if (next==items_.end()) return nullptr;
        item=&next->second;
    }
    return item;
}
// A folder and those below it in the order the server walks them (each folder's subfolders by id; folder links followed
// when asked). Nothing when any of them is not fully here: the edit could not be worked out.
std::optional<std::vector<std::string>> Inventory::folder_tree_locked(const std::string& folder,bool follow_links) const {
    std::vector<std::string> tree{folder}; std::set<std::string> visited{folder};
    for (std::size_t n=0;n<tree.size();++n) {
        const auto found=folders_.find(tree[n]);
        if (found==folders_.end() || found->second.owner!=agent_ || found->second.state!=InventoryLoad::complete || tree.size()>1024) return {};
        std::vector<std::string> children;
        if (auto c=child_folders_.find(tree[n]);c!=child_folders_.end()) children=c->second;
        std::sort(children.begin(),children.end());
        for (const auto& child:children) if (visited.insert(child).second) tree.push_back(child);
        if (!follow_links) continue;
        std::vector<std::string> items;
        if (auto c=child_items_.find(tree[n]);c!=child_items_.end()) items=c->second;
        std::sort(items.begin(),items.end());
        for (const auto& id:items) if (const auto& item=items_.at(id);is_folder_link(item) && visited.insert(link_target(item)).second) tree.push_back(link_target(item));
    }
    return tree;
}
Inventory::Change Inventory::link_change_locked(const std::string& parent,const LinkEntry& entry) const {
    InventoryItem link; link.id=make_id(); link.parent=parent; link.type="link"; link.inventory_type=entry.inventory_type; link.linked=entry.target;
    link.name=entry.name; link.sort_key=inventory_folded(entry.name); link.description=entry.description;
    link.owner=link.creator=agent_; link.created_at=seconds_now();
    Change change; change.kind=Change::add_item; change.id=link.id; change.item=std::move(link);
    return change;
}
// The links of an outfit (`outfit`) or collection set rewritten to `desired`: one link kept for each wanted item (its
// description brought up to date), every other link to something wearable deleted, and links added for the rest. In an
// outfit, folder links go too and original items move out to their system folder.
void Inventory::plan_rewrite_locked(Op& op,const std::vector<std::string>& tree,const std::vector<LinkEntry>& desired,bool outfit) const {
    std::map<std::string,const LinkEntry*> wanted; for (const auto& entry:desired) wanted.emplace(entry.target,&entry);
    std::set<std::string> kept;
    const auto system=[&](std::int64_t type) {
        if (auto children=child_folders_.find(root_);children!=child_folders_.end())
            for (const auto& id:children->second) if (const auto f=folders_.find(id);f!=folders_.end() && f->second.owner==agent_ && f->second.preferred_type==type) return id;
        return root_;
    };
    const auto remove=[&](const InventoryItem& item){Change change;change.kind=Change::remove_item;change.id=item.id;change.item=item;op.changes.push_back(std::move(change));};
    for (const auto& folder:tree) {
        op.folders.insert(folder);
        std::vector<std::string> ids; if (auto c=child_items_.find(folder);c!=child_items_.end()) ids=c->second;
        std::sort(ids.begin(),ids.end());
        for (const auto& id:ids) {
            const auto& entry=items_.at(id);
            if (is_folder_link(entry)) {if (outfit) remove(entry);continue;}
            if (!is_link(entry)) {
                if (!outfit || !wearable(entry)) continue;
                Change change; change.kind=Change::parent; change.id=entry.id; change.before=folder;
                change.after=system(is_object(entry)?6:is_clothing(entry)?5:13);
                op.folders.insert(change.after); op.changes.push_back(std::move(change));
                continue;
            }
            const auto* end=link_end_locked(entry);
            if (!end || !wearable(*end)) continue;
            const auto& target=link_target(entry);
            const auto found=wanted.find(target);
            if (found==wanted.end() || !kept.insert(target).second) {remove(entry);continue;}
            if (entry.description!=found->second->description) {
                Change change; change.kind=Change::description; change.id=entry.id; change.before=entry.description; change.after=found->second->description;
                op.changes.push_back(std::move(change));
            }
        }
    }
    for (const auto& entry:desired) if (!kept.contains(entry.target)) op.changes.push_back(link_change_locked(tree.front(),entry));
}
// The steps an Outfits window edit takes, or why it cannot be made.
std::string Inventory::plan_outfit_locked(Op& op,const ao::Edit& edit) {
    const auto system=[&](std::int64_t type) {for (const auto& [id,f]:folders_) if (f.owner==agent_ && f.preferred_type==type) return id;return std::string{};};
    const auto my_outfits=system(48),cof=system(46),trash=system(14);
    const auto owned=[&](const std::string& id)->const InventoryFolder* {const auto f=folders_.find(id);return f!=folders_.end() && f->second.owner==agent_?&f->second:nullptr;};
    const auto is_outfit=[&](const std::string& id) {
        const auto* folder=owned(id); if (!folder || folder->preferred_type!=47 || my_outfits.empty()) return false;
        std::string_view parent=folder->parent;
        for (unsigned depth=0;depth<128 && !parent.empty();++depth) {if (parent==my_outfits) return true;const auto* up=owned(std::string(parent));if (!up) return false;parent=up->parent;}
        return false;
    };
    const auto collections=[&]{const auto prism=child_named_locked(root_,"#Prism");return prism.empty()?std::string{}:child_named_locked(prism,"Collections");}();
    const auto category=[&]{const auto* f=owned(edit.item);return f && !collections.empty() && f->parent==collections;}();
    // No other folder in `parent` with this name, compared as the server does.
    const auto unique=[&](const std::string& parent,const std::string& name,const std::string& except) {
        if (auto children=child_folders_.find(parent);children!=child_folders_.end())
            for (const auto& id:children->second) if (id!=except && ascii_lower(folders_.at(id).name)==ascii_lower(name)) return false;
        return true;
    };
    const auto new_folder=[&](const std::string& parent,const std::string& name,std::int64_t type,const std::string& thumbnail) {
        InventoryFolder folder; folder.id=make_id(); folder.parent=parent; folder.owner=agent_; folder.name=name; folder.sort_key=inventory_folded(name);
        folder.preferred_type=type; folder.state=InventoryLoad::complete; folder.created_at=seconds_now(); folder.thumbnail=thumbnail;
        Change change; change.kind=Change::add_folder; change.id=folder.id; change.folder=true; change.record=std::move(folder);
        op.created=change.id; op.changes.push_back(std::move(change)); op.folders.insert(parent); op.uses.insert(parent);
        return op.created;
    };
    const auto rename=[&](const std::string& id,const std::string& name) {
        const auto& folder=folders_.at(id);
        op.folders.insert(folder.parent); op.uses.insert(id);
        if (folder.name==name) return;
        Change change; change.kind=Change::name; change.id=id; change.folder=true; change.before=folder.name; change.after=name;
        op.changes.push_back(std::move(change));
    };
    const auto to_trash=[&](const std::string& id) {
        const auto& folder=folders_.at(id);
        Change change; change.kind=Change::parent; change.id=id; change.folder=true; change.before=folder.parent; change.after=trash;
        // The circuit moves it: the inventory service does not move folders.
        op.kind=Op::Kind::move; op.destination=trash;
        op.folders.insert({folder.parent,trash,id}); op.uses.insert({id,trash}); op.changes.push_back(std::move(change));
    };
    // The wearables an outfit's folders link to (or hold), as the server collects them for a copy of it.
    const auto entries=[&](const std::vector<std::string>& tree,std::vector<LinkEntry>& out) {
        std::set<std::string> seen;
        for (const auto& folder:tree) for (const bool links:{false,true}) {
            std::vector<std::string> ids; if (auto c=child_items_.find(folder);c!=child_items_.end()) ids=c->second;
            std::sort(ids.begin(),ids.end());
            for (const auto& id:ids) {
                const auto& entry=items_.at(id);
                if (is_link(entry)!=links || is_folder_link(entry)) continue;
                const auto& target=links?link_target(entry):entry.id;
                const auto found=items_.find(target); if (found==items_.end()) return false;
                const auto* item=link_end_locked(found->second); if (!item) return false;
                if (!wearable(*item) || !seen.insert(target).second) continue;
                if (entry.inventory_type.empty()) return false;
                out.push_back({target,entry.inventory_type,item->name,entry.description});
            }
        }
        return true;
    };
    // Items chosen for an outfit or set, checked as the server checks them; the description each link gets comes from
    // `order` (the item's place and layer).
    const auto chosen=[&](const std::vector<std::string>& ids,std::vector<LinkEntry>& out,bool set)->std::string {
        if (ids.size()>256) return set?"Choose one or more items":"Too many outfit items";
        std::set<std::string> seen; std::set<unsigned> bodyparts; std::map<unsigned,unsigned> layers; unsigned total=0;
        for (std::size_t index=0;index<ids.size();++index) {
            const auto found=items_.find(ids[index]); if (found==items_.end()) return "An item is still loading";
            const auto* item=link_end_locked(found->second);
            if (!item || !seen.insert(item->id).second) return set?"A set item is unavailable or duplicated":"An outfit item is unavailable or duplicated";
            if (!wearable(*item)) return set?"Sets support clothing, body parts and attachments":"Choose clothing, body parts or attachments";
            if (item->inventory_type.empty()) return "Item metadata unavailable";
            const auto type=item->flags&255; std::string description;
            if (is_bodypart(*item)) {if (type>3 || !bodyparts.insert(type).second) return set?"A set cannot contain two body parts of the same type":"Choose only one body part of each type";description="@"+std::to_string(type*100);}
            if (is_clothing(*item)) {if (type<4 || type>16 || ++total>60) return set?"A set has too many clothing layers":"Too many clothing layers";description="@"+std::to_string(type*100+layers[type]++);}
            if (set) {description=std::to_string(index);description=std::string(4-std::min<std::size_t>(4,description.size()),'0')+description;}
            out.push_back({item->id,item->inventory_type,item->name,description});
        }
        return {};
    };
    switch (edit.kind) {
    case ao::Edit::outfit_set_base:
        if (!is_outfit(edit.set)) return "Select an outfit under My Outfits";
        op.uses={edit.set}; op.failure="The outfit could not be made the active outfit"; return {};
    case ao::Edit::collection_initialize:
        op.failure="Collections could not be set up"; return {};
    case ao::Edit::outfit_create: {
        const auto name=outfit_name(edit.name); if (!name) return "Enter an outfit name";
        if (my_outfits.empty()) return "Outfit folders are unavailable";
        new_folder(my_outfits,*name,47,{}); op.failure="Could not create the outfit"; return {};
    }
    case ao::Edit::outfit_rename: {
        if (!is_outfit(edit.set)) return "Select an outfit under My Outfits";
        const auto name=outfit_name(edit.name); if (!name) return "Enter an outfit name";
        rename(edit.set,*name); op.failure="Could not rename the outfit"; return {};
    }
    case ao::Edit::outfit_delete:
        if (!is_outfit(edit.set)) return "Select an outfit under My Outfits";
        if (trash.empty()) return "Trash is unavailable";
        to_trash(edit.set); op.failure="Could not move the outfit to Trash"; return {};
    case ao::Edit::outfit_photo: {
        const auto* folder=owned(edit.set); if (!folder) return "Select an outfit or collection set";
        std::string asset;
        if (!edit.asset.empty()) {if (!parse_uuid(edit.asset)) return "Texture asset unavailable";asset=edit.asset;}
        else if (!edit.item.empty()) {
            const auto found=items_.find(edit.item); const auto* texture=found==items_.end()?nullptr:link_end_locked(found->second);
            if (!texture || (texture->type!="texture" && texture->type!="0")) return "Select a texture in Inventory";
            if (!parse_uuid(texture->asset)) return "Texture asset unavailable";
            asset=texture->asset;
        }
        op.folders.insert(folder->parent); op.uses.insert(edit.set); op.failure="Could not change the photo";
        if (folder->thumbnail!=asset) {
            Change change; change.kind=Change::thumbnail; change.id=edit.set; change.folder=true; change.before=folder->thumbnail; change.after=asset;
            op.changes.push_back(std::move(change));
        }
        return {};
    }
    case ao::Edit::outfit_duplicate: case ao::Edit::outfit_save_as: {
        const bool copy=edit.kind==ao::Edit::outfit_duplicate;
        if (copy && !is_outfit(edit.set)) return "Select an outfit under My Outfits";
        const auto name=outfit_name(edit.name); if (!name) return "Enter an outfit name";
        if (my_outfits.empty()) return "Outfit folders are unavailable";
        if (!copy && cof.empty()) return "Current outfit is unavailable";
        const auto tree=folder_tree_locked(copy?edit.set:cof,copy);
        std::vector<LinkEntry> links;
        if (!tree || !entries(*tree,links)) return copy?"Outfit is still loading":"Current outfit is still loading";
        if (!copy && links.empty()) return "Current outfit is empty or still loading";
        const auto folder=new_folder(my_outfits,*name,47,copy?folders_.at(edit.set).thumbnail:std::string{});
        for (const auto& link:links) op.changes.push_back(link_change_locked(folder,link));
        if (copy) op.uses.insert(edit.set);
        op.failure=copy?"Could not duplicate the outfit":"Could not save the outfit";
        return {};
    }
    case ao::Edit::outfit_save_changes: case ao::Edit::outfit_edit: {
        if (!is_outfit(edit.set)) return "Select an outfit under My Outfits";
        std::vector<LinkEntry> links;
        if (edit.kind==ao::Edit::outfit_edit) {if (auto why=chosen(edit.items,links,false);!why.empty()) return why;}
        else {
            const auto worn=cof.empty()?std::nullopt:folder_tree_locked(cof,false);
            if (!worn || !entries(*worn,links)) return "Current outfit is still loading";
            if (links.empty()) return "Current outfit is empty or still loading";
        }
        const auto tree=folder_tree_locked(edit.set,false);
        if (!tree) return "Outfit is still loading";
        // Every link in it must lead somewhere known, or what the server keeps could not be told.
        for (const auto& folder:*tree) if (auto c=child_items_.find(folder);c!=child_items_.end())
            for (const auto& id:c->second) if (is_link(items_.at(id)) && !link_end_locked(items_.at(id))) return "Outfit is still loading";
        plan_rewrite_locked(op,*tree,links,true);
        op.folders.insert(folders_.at(edit.set).parent); op.uses.insert(edit.set); op.failure="Could not save the outfit";
        return {};
    }
    case ao::Edit::collection_create_category: {
        if (collections.empty()) return "Collections are still being set up";
        const auto name=collection_name(edit.name); if (!name) return "Enter a short name without slashes";
        if (!unique(collections,*name,{})) return "A folder with this name already exists";
        new_folder(collections,*name,-1,{}); op.failure="Could not create the category"; return {};
    }
    case ao::Edit::collection_rename_category: {
        if (!category) return "Select a collection category";
        const auto name=collection_name(edit.name); if (!name) return "Enter a short name without slashes";
        if (!unique(collections,*name,edit.item)) return "A folder with this name already exists";
        rename(edit.item,*name); op.failure="Could not rename the category"; return {};
    }
    case ao::Edit::collection_delete_category: case ao::Edit::collection_delete_set: {
        if (!category) return "Select a collection category";
        const bool set=edit.kind==ao::Edit::collection_delete_set;
        if (set) {const auto* f=owned(edit.set);if (!f || f->parent!=edit.item) return "Select a collection set";}
        if (trash.empty()) return "Trash is unavailable";
        to_trash(set?edit.set:edit.item); op.uses.insert(edit.item);
        op.failure=set?"Could not move the set to Trash":"Could not move the category to Trash"; return {};
    }
    case ao::Edit::collection_save_set: {
        if (!category) return "Select a collection category";
        const auto name=collection_name(edit.name); if (!name) return "Enter a short name without slashes";
        if (!unique(edit.item,*name,edit.set)) return "A folder with this name already exists";
        if (edit.items.empty()) return "Choose one or more items";
        std::vector<LinkEntry> links;
        if (auto why=chosen(edit.items,links,true);!why.empty()) return why;
        op.uses.insert(edit.item); op.failure="Could not save the set";
        if (edit.set.empty()) {
            const auto folder=new_folder(edit.item,*name,-1,{});
            for (const auto& link:links) op.changes.push_back(link_change_locked(folder,link));
            return {};
        }
        const auto* set=owned(edit.set);
        if (!set || set->parent!=edit.item) return "Set was moved";
        if (set->state!=InventoryLoad::complete) return "Set is still loading";
        if (auto c=child_folders_.find(edit.set);c!=child_folders_.end() && !c->second.empty()) return "Set contains items or subfolders that cannot be edited";
        if (auto c=child_items_.find(edit.set);c!=child_items_.end()) for (const auto& id:c->second) {
            const auto& entry=items_.at(id);
            if (!is_link(entry)) return "Set contains items or subfolders that cannot be edited";
            if (!link_end_locked(entry)) return "Set is still loading";
        }
        plan_rewrite_locked(op,{edit.set},links,false);
        op.folders.insert(edit.item); rename(edit.set,*name);
        return {};
    }
    default: return "This change is not available here";
    }
}

// --- For RLV (rlv_wardrobe.h) ----------------------------------------------------------------------------------------

bool Inventory::shared_folder(rlv::SharedSource& out) {
    std::lock_guard lock(mutex_);
    out={};out.root=child_named_locked(root_,"#RLV");
    if (out.root.empty()) return true;
    bool complete=true;
    std::set<std::string,std::less<>> seen{out.root};std::vector<std::pair<std::string,unsigned>> tree{{out.root,0}};std::vector<std::string> wanted;
    for (std::size_t n=0;n<tree.size();++n) {
        const auto [id,depth]=tree[n];
        const auto folder=folders_.find(id); if (folder==folders_.end() || folder->second.owner!=agent_) continue;
        // Past what the tree keeps nothing is waited for.
        if (depth>=rlv::max_shared_depth || tree.size()>rlv::max_shared_folders+rlv::max_shared_linked) break;
        if (folder->second.state!=InventoryLoad::complete && folder->second.state!=InventoryLoad::failed) {
            complete=false;if (folder->second.state!=InventoryLoad::loading && shared_asked_.insert(id).second) wanted.push_back(id);
        }
        const auto add=[&,depth=depth](const std::string& child,const std::string& parent) {
            const auto f=folders_.find(child);
            if (f!=folders_.end() && f->second.owner==agent_ && seen.insert(child).second) {out.folders.push_back({child,parent,f->second.name});tree.emplace_back(child,depth+1);}
        };
        if (auto children=child_folders_.find(id);children!=child_folders_.end()) for (const auto& child:children->second) add(child,id);
        if (auto children=child_items_.find(id);children!=child_items_.end()) for (const auto& key:children->second) {
            const auto found=items_.find(key); if (found==items_.end() || out.items.size()>=rlv::max_shared_items) continue;
            const auto& entry=found->second;
            if (is_folder_link(entry)) {
                const auto target=folders_.find(link_target(entry)); if (target==folders_.end() || target->second.preferred_type==46) continue;
                out.links.push_back({id,target->first,entry.name});add(target->first,target->second.parent);continue;
            }
            const auto* item=link_end_locked(entry); if (!item || is_folder_link(*item)) continue;
            rlv::SharedSource::Item copy;
            if (is_object(*item)) copy.kind=rlv::ItemKind::object;
            else if (is_clothing(*item)) copy.kind=rlv::ItemKind::clothing;
            else if (is_bodypart(*item)) copy.kind=rlv::ItemKind::body_part;
            else if (item->type=="gesture" || item->type=="21") copy.kind=rlv::ItemKind::gesture;
            else continue;
            copy.id=item->id;copy.folder=id;copy.name=item->name;copy.layer=std::uint8_t(is_object(*item) ? 0 : item->flags&255);
            copy.no_modify=!(item->owner_mask&0x4000u);copy.link=item!=&entry;
            out.items.push_back(std::move(copy));
        }
    }
    // The last asked for is fetched first: the folders nearest #RLV.
    if (!wanted.empty()) {
        const std::set<std::string,std::less<>> first(wanted.begin(),wanted.end());
        std::erase_if(queue_,[&](const std::string& id){return first.contains(id);});
        for (auto id=wanted.rbegin();id!=wanted.rend();++id) {queued_.insert(*id);queue_.push_front(*id);}
        changed_.notify_all();
    }
    return complete;
}
Inventory::WornRecords Inventory::worn_records(const std::set<std::string>& also) const {
    std::lock_guard lock(mutex_);
    WornRecords out;std::set<std::string> added;
    const auto add=[&](const InventoryItem& item,bool linked) {
        if (!wearable(item) || !added.insert(item.id).second) return;
        const auto folder=folders_.find(item.parent);
        out.items.push_back({item,folder==folders_.end() ? std::string() : folder->second.name,linked});
    };
    for (const auto& [key,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46) {
        out.outfit=folder.state==InventoryLoad::complete;
        if (auto children=child_items_.find(key);out.outfit && children!=child_items_.end()) for (const auto& id:children->second) {
            const auto link=items_.find(id); if (link==items_.end() || !is_link(link->second)) continue;
            out.links.insert(link_target(link->second));
            if (const auto* item=link_end_locked(link->second)) {out.links.insert(item->id);add(*item,true);}
        }
        break;
    }
    for (const auto& id:also) if (const auto item=items_.find(id);item!=items_.end()) add(item->second,false);
    return out;
}
void Inventory::set_held(std::map<std::string,bool,std::less<>> folders,bool fence) {
    std::lock_guard lock(mutex_);
    // The folders a linked one is really in, too: with them in the Trash it would be gone.
    std::vector<std::string> above;
    for (const auto& [id,inside]:folders) {
        auto at=folders_.find(id);
        for (unsigned depth=0;depth<128 && at!=folders_.end() && at->first!=root_;++depth) {at=folders_.find(at->second.parent);if (at!=folders_.end() && at->first!=root_) above.push_back(at->first);}
    }
    for (auto& id:above) folders.emplace(std::move(id),false);
    held_folders_=std::move(folders);fenced_=fence;
}
bool Inventory::item_held(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto item=items_.find(id);return item!=items_.end() && held_inside_locked(item->second.parent);
}
bool Inventory::free_locked(std::string_view id) const {
    if (held_folders_.empty() && !fenced_) return true;
    if (held_folders_.contains(id) || (fenced_ && id==child_named_locked(root_,"#RLV"))) return false;
    if (const auto item=items_.find(id);item!=items_.end()) return !held_inside_locked(item->second.parent);
    const auto folder=folders_.find(id);return folder==folders_.end() || !held_inside_locked(folder->second.parent);
}
bool Inventory::changes_free_locked(const Op& op) const {
    if (held_folders_.empty()) return true;
    return std::none_of(op.changes.begin(),op.changes.end(),[&](const Change& c) {
        switch (c.kind) {
        case Change::parent: { // as plan_move_locked
            const bool into=held_inside_locked(c.after);
            return held_inside_locked(c.before)!=into || (c.folder && !into && held_folders_.contains(c.id));
        }
        case Change::name: case Change::description: return !free_locked(c.id);
        case Change::add_item: case Change::remove_item: return held_inside_locked(c.item.parent);
        case Change::add_folder: return held_inside_locked(c.record.parent);
        case Change::remove_folder: return !free_locked(c.id);
        default: return false; // a photo or a star
        }
    });
}
bool Inventory::folder_loaded(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto folder=folders_.find(id);return folder!=folders_.end() && folder->second.state==InventoryLoad::complete;
}
bool Inventory::shared_locked(std::string_view folder) const {
    const auto shared=child_named_locked(root_,"#RLV");
    for (unsigned depth=0;depth<=128 && !shared.empty();++depth) {
        if (folder==shared) return true;
        const auto at=folders_.find(folder); if (at==folders_.end() || at->first==root_) break;
        folder=at->second.parent;
    }
    return false;
}
std::string Inventory::child_folder(std::string_view parent,std::string_view name,const std::set<std::string>& except) const {
    std::lock_guard lock(mutex_);
    if (auto children=child_folders_.find(parent);children!=child_folders_.end()) for (const auto& id:children->second)
        if (const auto f=folders_.find(id);f!=folders_.end() && f->second.owner==agent_ && f->second.name==name && !except.contains(id)) return id;
    return {};
}
bool Inventory::edit_pending(std::string_view id) const {
    std::lock_guard lock(mutex_);
    return std::any_of(ops_.begin(),ops_.end(),[&](const Op& op){return op.uses.contains(std::string(id));});
}

// --- AO window edits, worked out as ao::edit_inventory will make them ---------------------------------------------------

std::string Inventory::ao_folder_locked() const {
    auto prism=child_named_locked(root_,"#Prism"); if (prism.empty()) prism=child_named_locked(root_,"#Boxxy");
    return prism.empty()?std::string{}:child_named_locked(prism,"#AO");
}
std::string Inventory::plan_ao_locked(Op& op,Op& trash,ao::Edit& edit) {
    // Ids shown before the server named what they stand for.
    const auto real=[&](std::string& id){if (const auto found=resolved_.find(id);found!=resolved_.end()) id=found->second;};
    for (auto* id:{&edit.set,&edit.group,&edit.item}) real(*id);
    for (auto& id:edit.items) real(id);
    const auto parts=[](const std::string& name) {
        std::vector<std::string> out; std::size_t first=0;
        for (;;) {const auto end=name.find(':',first);out.push_back(name.substr(first,end-first));if (end==name.npos) return out;first=end+1;}
    };
    const auto place=[](const std::string& text){try {std::size_t used=0;const int n=std::stoi(text,&used);return used==text.size() && n>=0?n:INT_MAX;} catch (const std::exception&) {return INT_MAX;}};
    const auto subfolders=[&](const std::string& id){const auto found=child_folders_.find(id);return found==child_folders_.end()?std::vector<std::string>{}:found->second;};
    // Only called once nothing can refuse the edit any more: each step is shown as it is worked out.
    const auto apply=[&](Change change){op.changes.push_back(std::move(change));apply_change_locked(op.changes.back());};
    const auto rename=[&](const std::string& id,const std::string& name) {
        const auto& folder=folders_.at(id); if (folder.name==name) return;
        Change change; change.kind=Change::name; change.id=id; change.folder=true; change.before=folder.name; change.after=name; apply(std::move(change));
    };
    const auto create=[&](const std::string& parent,const std::string& name) {
        InventoryFolder folder; folder.id=make_id(); folder.parent=parent; folder.owner=agent_; folder.name=name; folder.sort_key=inventory_folded(name);
        folder.preferred_type=-1; folder.state=InventoryLoad::complete; folder.created_at=seconds_now();
        op.created=folder.id; op.folders.insert(parent); op.uses.insert(parent);
        Change change; change.kind=Change::add_folder; change.id=folder.id; change.folder=true; change.record=std::move(folder); apply(std::move(change));
        return op.created;
    };
    const auto bin=system_folder_locked(14);
    const auto discard=[&](const std::string& id) {
        Change change; change.kind=Change::parent; change.id=id; change.folder=true; change.before=folders_.at(id).parent; change.after=bin;
        trash.destination=bin; trash.folders.insert({change.before,bin,id}); trash.uses.insert({id,bin}); trash.changes.push_back(std::move(change));
    };
    const std::string changed="That has changed since; try again";
    if (edit.kind==ao::Edit::create_set) {
        const auto name=collection_name(edit.name); if (!name || name->find(':')!=name->npos) return "Enter a short name without colons or slashes";
        const auto ao=ao_folder_locked(); if (ao.empty()) return "The AO folder is still being set up";
        for (const auto& id:subfolders(ao)) if (parts(folders_.at(id).name)[0]==*name) return "A set with this name already exists";
        edit.name=*name; op.failure="Could not create the set"; create(ao,*name); return {};
    }
    const auto set=folders_.find(edit.set); if (set==folders_.end() || set->second.parent!=ao_folder_locked()) return "Select a set";
    if (edit.kind==ao::Edit::remove_set) {
        if (bin==root_) return "Trash is unavailable";
        trash.failure="Could not remove the set"; discard(edit.set); return {};
    }
    if (edit.kind==ao::Edit::set_options) {
        op.failure="Could not change the set"; op.folders.insert(set->second.parent); op.uses.insert(edit.set);
        rename(edit.set,parts(set->second.name)[0]+(edit.sits?":SO":"")); return {};
    }
    const int index=ao::notecard::stateIndex(edit.state); if (index<0) return "Select an animation state";
    const std::string state_name=ao::notecard::STATE_NAMES[index]; std::string state;
    for (const auto& id:subfolders(edit.set)) if (parts(folders_.at(id).name)[0]==state_name) {state=id;break;}
    // The folder the edit is in: the state's own, or a group or track inside it.
    if (!edit.group.empty()) {const auto group=folders_.find(edit.group);if (state.empty() || group==folders_.end() || group->second.parent!=state) return changed;}
    auto holder=edit.group.empty()?state:edit.group;
    const auto is_track=[&](const std::string& id){const auto options=parts(folders_.at(id).name);return std::find(options.begin()+1,options.end(),"TR")!=options.end();};
    struct Entry { std::string id,target,name; int order=INT_MAX; bool group=false; };
    const auto entries=[&](const std::string& folder) {
        std::vector<Entry> out;
        if (const auto found=child_items_.find(folder);found!=child_items_.end()) for (const auto& id:found->second) {
            const auto& item=items_.at(id);
            if (is_link(item)?item.inventory_type=="animation" || item.inventory_type=="19":item.type=="animatn" || item.type=="20")
                out.push_back({id,is_link(item)?link_target(item):id,item.name,place(item.description),false});
        }
        for (const auto& id:subfolders(folder)) if (!is_track(id)) {
            const auto options=parts(folders_.at(id).name); Entry entry{id,{},options[0],INT_MAX,true};
            for (std::size_t n=1;n<options.size();++n) if (options[n].starts_with("OR")) entry.order=place(options[n].substr(2));
            out.push_back(std::move(entry));
        }
        std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.order!=b.order?a.order<b.order:a.name<b.name;}); return out;
    };
    const auto arrange=[&](const std::vector<Entry>& list,int first) {
        for (const auto& entry:list) {
            const int at=first++; if (entry.order==at) continue;
            if (entry.group) {rename(entry.id,entry.name+":OR"+std::to_string(at));continue;}
            Change change; change.kind=Change::description; change.id=entry.id; change.before=items_.at(entry.id).description; change.after=std::to_string(at); apply(std::move(change));
        }
    };
    const auto link=[&](const std::string& folder,const std::string& target,const std::string& name,std::size_t at){apply(link_change_locked(folder,{target,"animation",name,std::to_string(at)}));};
    const auto remove=[&](const std::string& id){Change change;change.kind=Change::remove_item;change.id=id;change.item=items_.at(id);apply(std::move(change));};
    // Names a link the edit acts on, for the server to find it by where its id was made here.
    const auto name_link=[&](const Entry& entry){if (!entry.group) {edit.links.push_back({entry.id,entry.target,entry.name});op.uses.insert(entry.id);}};
    const auto at=[](std::vector<Entry>& list,const std::string& id){return std::find_if(list.begin(),list.end(),[&](const Entry& entry){return entry.id==id;});};
    op.uses.insert(edit.set); if (!holder.empty()) {op.uses.insert({state,holder});op.folders.insert({state,holder});}
    switch (edit.kind) {
    case ao::Edit::state_options: {
        if (!std::isfinite(edit.seconds) || edit.seconds<1 || edit.seconds>3600) return "Cycle time must be 1-3600 seconds";
        const bool track=!edit.group.empty() && is_track(holder);
        if (!edit.group.empty() && !track) return "A group has no cycle of its own";
        op.failure="Could not change the options";
        if (holder.empty()) {create(edit.set,ao::options_name(state_name,false,edit));return {};}
        op.folders.insert(folders_.at(holder).parent);
        rename(holder,ao::options_name(track?parts(folders_.at(holder).name)[0]:state_name,track,edit)); return {};
    }
    case ao::Edit::add_animation: {
        auto list=holder.empty()?std::vector<Entry>{}:entries(holder); std::set<std::string> held; std::size_t next=0;
        for (const auto& entry:list) {if (!entry.group) held.insert(entry.target);next=entry.order==INT_MAX?next+1:std::size_t(entry.order)+1;}
        if (!edit.item.empty()) edit.items.insert(edit.items.begin(),edit.item);
        edit.item.clear(); edit.links.clear(); bool animations=false;
        for (const auto& id:edit.items) {
            const auto found=items_.find(id); const auto* item=found==items_.end()?nullptr:link_end_locked(found->second);
            if (!item || (item->type!="animatn" && item->type!="20")) continue;
            animations=true; if (held.insert(item->id).second) edit.links.push_back({{},item->id,item->name});
        }
        if (!animations) return "Select animations in Inventory";
        if (edit.links.empty()) return "Already in this list";
        op.failure="Could not add the animation";
        if (holder.empty()) holder=create(edit.set,state_name+":CT30.00");
        for (const auto& add:edit.links) link(holder,add.target,add.name,next++);
        return {};
    }
    case ao::Edit::remove_animation: {
        op.failure=trash.failure="Could not remove it";
        if (const auto folder=folders_.find(edit.item);folder!=folders_.end()) { // a group or track
            if (folder->second.parent!=state || bin==root_) return changed;
            discard(edit.item); return {};
        }
        if (holder.empty()) return changed;
        auto list=entries(holder); const auto found=at(list,edit.item);
        if (found==list.end() || !is_link(items_.at(found->id))) return changed;
        if (holder!=state && (list.size()==1 || (list.size()==2 && !is_track(holder)))) {
            // An empty group or track goes; a group of one is that animation, back in the group's place.
            if (bin==root_) return "Trash is unavailable";
            const auto group=holder;
            if (list.size()==2) {
                const auto left=list[found==list.begin()?1:0]; auto top=entries(state); const auto spot=at(top,group);
                edit.kind=ao::Edit::ungroup_animations; edit.item=group; edit.group.clear(); edit.items={left.id}; name_link(left);
                if (spot!=top.end() && std::none_of(top.begin(),top.end(),[&](const Entry& entry){return entry.target==left.target;})) {
                    const auto n=std::size_t(spot-top.begin()); arrange({top.begin(),spot},0); arrange({spot+1,top.end()},int(n+1)); link(state,left.target,left.name,n);
                }
            }
            discard(group); return {};
        }
        name_link(*found); remove(found->id); return {};
    }
    case ao::Edit::move_animation: {
        if (holder.empty()) return changed;
        auto list=entries(holder); const auto found=at(list,edit.item); if (found==list.end()) return changed;
        const auto from=found-list.begin(),to=from+(edit.direction<0?-1:1); if (to<0 || to>=std::ptrdiff_t(list.size())) return {};
        op.failure="Could not move it"; name_link(*found); if (found->group) op.uses.insert(found->id);
        std::swap(list[std::size_t(from)],list[std::size_t(to)]); arrange(list,0); return {};
    }
    case ao::Edit::group_animations: {
        if (state.empty() || holder!=state) return changed;
        auto list=entries(state); std::vector<Entry> chosen; std::set<std::string> targets; std::size_t groups=0;
        for (const auto& entry:list) if (std::find(edit.items.begin(),edit.items.end(),entry.id)!=edit.items.end()) {
            if (!entry.group && !is_link(items_.at(entry.id))) return "Select AO animation links";
            if (entry.group) ++groups; else targets.insert(entry.target);
            chosen.push_back(entry);
        }
        if (chosen.size()<2 || targets.size()+groups<2) return "Select two or more animations";
        if (groups>1 && bin==root_) return "Trash is unavailable";
        op.failure="Could not group them"; edit.links.clear();
        const auto existing=std::find_if(chosen.begin(),chosen.end(),[](const Entry& entry){return entry.group;});
        std::string group; std::set<std::string> held; std::size_t next=0;
        if (existing!=chosen.end()) {group=existing->id;for (const auto& entry:entries(group)) {held.insert(entry.target);next=entry.order==INT_MAX?next+1:std::size_t(entry.order)+1;}}
        else {
            std::set<std::string> names; for (const auto& id:subfolders(state)) names.insert(parts(folders_.at(id).name)[0]);
            unsigned n=1; while (names.contains("Group "+std::to_string(n))) ++n;
            const auto spot=at(list,chosen[0].id)-list.begin(); arrange(list,0);
            group=create(state,"Group "+std::to_string(n)+":OR"+std::to_string(spot));
        }
        op.folders.insert(group); if (existing!=chosen.end()) op.uses.insert(group);
        for (const auto& entry:chosen) {
            if (entry.id==group) continue;
            name_link(entry); if (entry.group) op.uses.insert(entry.id);
            for (const auto& member:entry.group?entries(entry.id):std::vector<Entry>{entry}) if (held.insert(member.target).second) link(group,member.target,member.name,next++);
            if (entry.group) discard(entry.id); else remove(entry.id);
        }
        return {};
    }
    case ao::Edit::ungroup_animations: {
        if (state.empty() || holder!=state) return changed;
        auto list=entries(state); const auto found=at(list,edit.item); if (found==list.end() || !found->group) return "Select a group";
        if (bin==root_) return "Trash is unavailable";
        op.failure="Could not ungroup them"; op.uses.insert(edit.item); edit.items.clear();
        std::set<std::string> held; for (const auto& entry:list) if (!entry.group) held.insert(entry.target);
        std::vector<Entry> out; for (const auto& member:entries(edit.item)) if (!member.group && held.insert(member.target).second) out.push_back(member);
        const auto spot=std::size_t(found-list.begin());
        arrange({found+1,list.end()},int(spot+out.size())); arrange({list.begin(),found},0);
        for (std::size_t n=0;n<out.size();++n) link(state,out[n].target,out[n].name,spot+n);
        discard(edit.item); return {};
    }
    default: return "This change is not available here";
    }
}
}
