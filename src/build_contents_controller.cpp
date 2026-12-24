#include "build_contents.h"
#include "world_protocol.h"
#include "session.h"
#include "rlv.h"
#include "ui.h"
#include "ui_script_editor.h"
#include "ui_notecard_editor.h"
#include "notecard_text.h"
#include <ctime>

namespace prism::build {
namespace {
std::string load_failure(std::int32_t status) {
    if(status==session::transfer_unknown_source)return "The script is missing from the asset database.";
    if(status==session::transfer_no_permission)return "You do not have permission to view this script.";
    return "The script could not be loaded. Please try again.";
}
std::string note_failure(std::int32_t status) {
    if(status==session::transfer_unknown_source)return "The notecard is missing from the asset database.";
    if(status==session::transfer_no_permission)return "You do not have permission to view this notecard.";
    return "The notecard could not be loaded. Please try again.";
}
}

ContentsController::~ContentsController() {
    // The save thread finishes (or is cancelled) before anything it uses goes.
    if(save_thread_.joinable()){save_thread_.request_stop();save_thread_.join();}
    if(note_thread_.joinable()){note_thread_.request_stop();note_thread_.join();}
    if(ui_){ui_->set_build_contents_handler({});ui_->set_inventory_script_handler({});ui_->script_editor().set_handlers({});ui_->set_inventory_notecard_handler({});ui_->notecard_editor().set_handlers({});}
}

void ContentsController::bind(Ui& ui) {
    if(ui_==&ui)return;
    ui_=&ui;
    ui.set_build_contents_handler([this](const ContentsAction& request){action(request);});
    ui.set_inventory_script_handler([this](const session::InventoryItem& item){open_inventory_script(item);});
    ScriptEditor::Handlers handlers;
    handlers.save=[this](const ScriptDocument& document,const std::string& text,bool running,const std::string& target) {
        if(!session_ || !script_ || script_->item.id!=document.item || script_->object.id!=document.object) {
            session::ScriptSave failed;failed.failure="Not connected to the region the object is in.";
            ui_->script_editor().saved(failed);return;
        }
        if(!session_->may_change(document.object)) {
            session::ScriptSave failed;failed.failure=session::gate_refusal;ui_->script_editor().saved(failed);return;
        }
        if(save_thread_.joinable())save_thread_.join(); // the editor sends one save at a time
        save_thread_=std::jthread([this,session=session_,object=document.object,item=document.item,text,running,target](std::stop_token stop) {
            auto result=session->save_task_script(object,item,text,running,target,stop);
            std::lock_guard lock(save_mutex_);
            save_result_.emplace(item,std::move(result));
        });
    };
    handlers.set_running=[this](const ScriptDocument& document,bool running) {
        if(!session_ || !script_ || script_->item.id!=document.item)return;
        session::TaskRequest request;request.kind=session::TaskRequest::Kind::set_running;request.object=script_->object;
        request.asset.item=document.item;request.running=running;
        if(!session_->task_request(request)){ui_->script_editor().status("Not connected; the script was not changed.",-1);return;}
        // The simulator says what it did.
        request.kind=session::TaskRequest::Kind::running;session_->task_request(request);
    };
    handlers.reset=[this](const ScriptDocument& document) {
        if(!session_ || !script_ || script_->item.id!=document.item)return;
        session::TaskRequest request;request.kind=session::TaskRequest::Kind::reset;request.object=script_->object;request.asset.item=document.item;
        if(!session_->task_request(request))ui_->script_editor().status("Not connected; the script was not reset.",-1);
    };
    ui.script_editor().set_handlers(std::move(handlers));
    ui.set_inventory_notecard_handler([this](const session::InventoryItem& item){open_inventory_notecard(item);});
    NotecardEditor::Handlers notes;
    notes.save=[this](const NotecardDocument& document,const std::string& text) {
        if(!session_ || !note_ || note_->item.id!=document.item || note_->object.id!=document.object) {
            session::ScriptSave failed;failed.failure="Not connected to the region the notecard is in.";
            ui_->notecard_editor().saved(failed);return;
        }
        if(!session_->may_change(document.object)) {
            session::ScriptSave failed;failed.failure=session::gate_refusal;ui_->notecard_editor().saved(failed);return;
        }
        notecard::Notecard card;card.text=text;card.embedded=note_->embedded;
        if(note_thread_.joinable())note_thread_.join(); // the window sends one save at a time
        note_thread_=std::jthread([this,session=session_,object=document.object,item=document.item,asset=notecard::serialize(card)](std::stop_token stop) {
            auto result=session->save_notecard(object,item,asset,stop);
            std::lock_guard lock(save_mutex_);
            note_result_.emplace(item,std::move(result));
        });
    };
    ui.notecard_editor().set_handlers(std::move(notes));
    ui.notecard_editor().set_confirm([&ui](const std::string& message,std::function<void()> confirm) {
        ui.confirm_action("Unsaved changes",message,"Discard",std::move(confirm));
    });
    ui.script_editor().set_confirm([&ui](const std::string& message,std::function<void()> confirm) {
        ui.confirm_action("Unsaved changes",message,"Discard",std::move(confirm));
    });
}

void ContentsController::ask_contents() {
    if(!session_ || !target_)return;
    session::TaskRequest request;request.kind=session::TaskRequest::Kind::contents;request.object=target_->root;
    asked_=Clock::now();
    // Not connected yet (or the queue is full): asked again shortly.
    if(!session_->task_request(request))refresh_at_=asked_+std::chrono::seconds(1);
    else if(!inventory_){state_=ContentsModel::State::loading;dirty_=true;}
}

void ContentsController::open_script(const session::TaskItem& item) {
    if(!ui_ || !session_ || !target_)return;
    auto& editor=ui_->script_editor();
    const auto object=target_->root;
    if(ui_->rlv_held(rlv::Behaviour::viewscript)){ui_->refuse_rlv("Script");return;}
    const auto show=[this,object,item] {
        if(ui_->rlv_held(rlv::Behaviour::viewscript))return; // forbidden while it was being confirmed
        auto& editor=ui_->script_editor();
        ScriptDocument document;document.object=object.id;document.item=item.id;document.name=item.name;document.editable=true;
        editor.open(document);
        script_=Script{object,item};
        if(!session_){editor.load_failed("Not connected.");return;}
        // The simulator finds the text from the prim and item: a prim's inventory usually lists a script's asset as null,
        // and the reference viewer asks with whatever it has.
        session::TaskRequest request;request.kind=session::TaskRequest::Kind::script_text;request.object=object;
        request.asset={object.id,item.id,item.owner,item.asset,session::asset_lsl_text};
        if(!session_->task_request(request)){editor.load_failed("Not connected; the script could not be loaded.");return;}
        session::TaskRequest running;running.kind=session::TaskRequest::Kind::running;running.object=object;running.asset.item=item.id;
        session_->task_request(running);
    };
    if(editor.showing(object.id,item.id))return show();
    if(editor.modified()) {
        ui_->confirm_action("Unsaved changes","Open "+item.name+" and discard your changes to "+editor.document().name+"?","Discard",show);
        return;
    }
    show();
}

void ContentsController::show(const std::string& notice) {
    if(notice_!=notice){notice_=notice;dirty_=true;}
}

void ContentsController::open_inventory_script(const session::InventoryItem& in) {
    if(!ui_)return;
    auto& editor=ui_->script_editor();
    const auto item=task_item(in);
    if(!item)return;
    if(ui_->rlv_held(rlv::Behaviour::viewscript)){ui_->refuse_rlv("Script");return;}
    const bool owned=item->owner==agent_ || item->owner==session::Uuid{};
    const auto show_script=[this,item=*item,owned] {
        if(ui_->rlv_held(rlv::Behaviour::viewscript))return;
        auto& editor=ui_->script_editor();
        ScriptDocument document;document.item=item.id;document.name=item.name;document.in_object=false;
        // As the reference viewer: copy is needed to see a script, modify to change it.
        document.editable=owned && (item.owner_mask&session::permission_modify);
        editor.open(document);
        script_=Script{session::CommerceObject{},item};
        if(!owned || !(item.owner_mask&session::permission_copy)){editor.load_failed("You can't view this script: it is no copy, or not yours.");return;}
        if(!session_){editor.load_failed("Not connected.");return;}
        session::TaskRequest request;request.kind=session::TaskRequest::Kind::script_text;
        request.asset={session::Uuid{},item.id,item.owner==session::Uuid{} ? agent_ : item.owner,item.asset,session::asset_lsl_text};
        if(!session_->task_request(request))editor.load_failed("Not connected; the script could not be loaded.");
    };
    if(editor.showing({},item->id))return show_script();
    if(editor.modified()) {
        ui_->confirm_action("Unsaved changes","Open "+item->name+" and discard your changes to "+editor.document().name+"?","Discard",show_script);
        return;
    }
    show_script();
}

// A notecard opened from a prim (`object` set) or the agent's inventory. A notecard with no asset yet is empty.
void ContentsController::show_notecard(const session::CommerceObject& object,const session::TaskItem& item,bool editable,const std::string& refusal) {
    if(!ui_)return;
    if(ui_->rlv_held(rlv::Behaviour::viewnote)){ui_->refuse_rlv("Notecard");return;}
    const auto go=[this,object,item,editable,refusal] {
        if(ui_->rlv_held(rlv::Behaviour::viewnote))return;
        auto& editor=ui_->notecard_editor();
        NotecardDocument document;document.object=object.id;document.item=item.id;document.name=item.name;document.editable=editable;
        editor.open(document);
        note_=Note{object,item,{}};
        if(!refusal.empty()){editor.load_failed(refusal);return;}
        if(item.asset==session::Uuid{}){editor.loaded({});return;}
        if(!session_){editor.load_failed("Not connected.");return;}
        session::TaskRequest request;request.kind=session::TaskRequest::Kind::script_text;request.object=object;
        request.asset={object.id,item.id,item.owner==session::Uuid{} ? agent_ : item.owner,item.asset,session::asset_notecard};
        if(!session_->task_request(request))editor.load_failed("Not connected; the notecard could not be loaded.");
    };
    auto& editor=ui_->notecard_editor();
    if(editor.showing(object.id,item.id))return go();
    if(editor.modified()) {
        ui_->confirm_action("Unsaved changes","Open "+item.name+" and discard your changes to "+editor.document().name+"?","Discard",go);
        return;
    }
    go();
}

void ContentsController::open_notecard(const session::TaskItem& item) {
    if(!ui_ || !session_ || !target_)return;
    const auto rights=item_rights(item,agent_);
    const bool editable=(target_->flags&world::object_modify_flag) && (rights&session::permission_modify);
    show_notecard(target_->root,item,editable,(rights&session::permission_copy) ? std::string() : "You can't view this notecard: it is no copy.");
}

void ContentsController::open_inventory_notecard(const session::InventoryItem& in) {
    const auto item=task_item(in);
    if(!item)return;
    const bool owned=item->owner==agent_ || item->owner==session::Uuid{};
    // As the reference viewer: copy is needed to see a notecard, modify to change it.
    const bool viewable=owned && (item->owner_mask&session::permission_copy);
    show_notecard({},*item,owned && (item->owner_mask&session::permission_modify),viewable ? std::string() : "You can't view this notecard: it is no copy, or not yours.");
}

const session::TaskItem* ContentsController::find(const session::Uuid& id) const {
    if(inventory_)for(const auto& item:inventory_->items)if(item.id==id)return &item;
    return nullptr;
}

void ContentsController::send(session::TaskRequest request,std::string leaves) {
    if(outbox_.size()<4096)outbox_.push_back({std::move(request),std::move(leaves)});
}

void ContentsController::pump(Clock::time_point now) {
    if(!session_){outbox_.clear();bulk_.reset();return;}
    if(outbox_.empty() || now<next_send_)return;
    for(unsigned i=0;i<4 && !outbox_.empty();++i) {
        auto& out=outbox_.front();
        if(!session_->task_request(out.request)) {
            // The session's queue is full, or it is between regions.
            if(blocked_since_==Clock::time_point{})blocked_since_=now;
            if(now-blocked_since_>std::chrono::seconds(10)) {
                show("Not connected; "+std::to_string(outbox_.size())+(outbox_.size()==1 ? " change was" : " changes were")+" not made.");
                outbox_.clear();blocked_since_={};bulk_.reset();
            }
            break;
        }
        blocked_since_={};
        if(target_ && out.request.object==target_->root && out.request.kind!=session::TaskRequest::Kind::contents)outbox_target_=true;
        // A no-copy item is in the object now, not in the inventory.
        if(!out.leaves.empty())if(const auto inventory=session_->inventory())inventory->item_left(out.leaves);
        outbox_.pop_front();
    }
    next_send_=now+std::chrono::milliseconds(100);
    if(outbox_.empty()) {
        if(std::exchange(outbox_target_,false))refresh_at_=now+std::chrono::seconds(1);
        if(folder_refresh_)folder_refresh_->first=now+std::chrono::milliseconds(1500);
    }
}

bool ContentsController::drop(const Target& target,const std::vector<std::string>& entries,bool running) {
    if(!session_ || !ui_)return false;
    const auto inventory=session_->inventory();
    if(!inventory)return false;
    const bool shown=target_ && target_->root==target.root;
    if(!session_->may_change(target.root.id)){if(shown)show(std::string(session::gate_refusal));return false;}
    const auto plan=plan_drop(*inventory,entries,target.flags,target.attachment,agent_,[this](const session::InventoryItem& item){return ui_->kept_item(item);});
    if(!plan.ok()){if(shown)show(plan.refused);return false;}
    for(const auto& entry:plan.items) {
        session::TaskRequest add;add.kind=session::TaskRequest::Kind::add_item;add.object=target.root;add.item=entry.item;
        add.item.created=std::int64_t(std::time(nullptr));add.running=running;
        send(std::move(add),(entry.item.owner_mask&session::permission_copy) ? std::string() : entry.id);
    }
    if(shown)show(plan.items.size()==1 ? "Added "+plan.items.front().item.name+"." : "Added "+std::to_string(plan.items.size())+" items.");
    return true;
}

// Items dragged to an inventory folder: copied where the agent may copy them, otherwise moved out of the object.
void ContentsController::take(const ContentsAction& request) {
    const auto inventory=session_->inventory();const auto folder=session::parse_uuid(request.text);
    if(!inventory || !folder || !ui_ || !session_->may_change(target_->root.id))return;
    const auto model=describe_contents({inventory_ ? &*inventory_ : nullptr,state_,target_->flags,agent_,target_->attachment,false});
    std::vector<session::TaskItem> items;bool moves=false;
    for(const auto& id:request.items) {
        const auto* item=find(id);
        const auto row=std::find_if(model.rows.begin(),model.rows.end(),[&](const ContentsRow& r){return r.item==id;});
        if(!item || row==model.rows.end())continue;
        if(!row->can_take){show("You can't take "+row->name+" from this object.");return;}
        if(!inventory->can_receive(request.text,item->type)){show("That folder can't hold "+row->name+".");return;}
        moves=moves || !(item_rights(*item,agent_)&session::permission_copy);
        items.push_back(*item);
    }
    if(items.empty())return;
    const auto go=[this,items,object=target_->root,folder=*folder,name=request.text] {
        for(const auto& item:items) {
            session::TaskRequest move;move.kind=session::TaskRequest::Kind::move;move.object=object;move.asset.item=item.id;move.folder=folder;
            send(std::move(move));
            if(!(item_rights(item,agent_)&session::permission_copy) && inventory_ && target_ && target_->root==object) {
                std::erase_if(inventory_->items,[&](const session::TaskItem& held){return held.id==item.id;});dirty_=true;
            }
        }
        folder_refresh_.emplace(Clock::time_point::max(),name);
    };
    if(!moves)return go();
    ui_->confirm_action("Move to inventory",std::string(items.size()==1 ? items.front().name+" can't be copied, so it will be moved out of this object." :
                                                                     "Items that can't be copied will be moved out of this object.")+
                        ((target_->flags&world::object_scripted_flag) ? " Its scripts may stop working." : ""),"Move",go);
}

void ContentsController::remove(const std::vector<session::TaskItem>& items) {
    if(items.empty() || !ui_)return;
    const auto what=items.size()==1 ? (items.front().name.empty() ? std::string("this item") : items.front().name) : std::to_string(items.size())+" items";
    ui_->confirm_action(items.size()==1 ? "Delete item" : "Delete items","Delete "+what+" from this object? "+(items.size()==1 ? "It does" : "They do")+" not go to your Trash.","Delete",
                        [this,items,object=target_->root] {
        if(!session_ || !ui_)return;
        for(const auto& item:items) {
            // Its open editor has nothing left to save to.
            if(ui_->script_editor().showing(object.id,item.id))ui_->script_editor().close();
            if(ui_->notecard_editor().showing(object.id,item.id))ui_->notecard_editor().close();
            session::TaskRequest remove;remove.kind=session::TaskRequest::Kind::remove;remove.object=object;remove.asset.item=item.id;
            send(std::move(remove));
        }
    });
}

void ContentsController::rename(const session::TaskItem& item,std::string name) {
    // As the simulator keeps names: one line, no field separators, 63 bytes at most.
    std::erase_if(name,[](char c){return static_cast<unsigned char>(c)<32 || c=='|' || c==127;});
    while(!name.empty() && name.front()==' ')name.erase(name.begin());
    if(name.size()>63){std::size_t end=63;while(end && (static_cast<unsigned char>(name[end])&0xc0)==0x80)--end;name.resize(end);}
    while(!name.empty() && name.back()==' ')name.pop_back();
    dirty_=true; // the row shows its name again either way
    if(name.empty() || name==item.name)return;
    session::TaskRequest update;update.kind=session::TaskRequest::Kind::update_item;update.object=target_->root;update.item=item;update.item.name=name;
    send(std::move(update));
    for(auto& held:inventory_->items)if(held.id==item.id)held.name=name;
}

void ContentsController::start_permissions(const ContentsPermissions& set) {
    if(!prims_ || bulk_ || !set.types)return;
    Bulk bulk;bulk.set=set;
    for(auto& [object,flags]:prims_())if((flags&world::object_modify_flag) && session_->may_change(object.id))bulk.todo.push_back(object);
    if(bulk.todo.empty()){show("You can't modify this object.");return;}
    bulk_=std::move(bulk);show("Setting permissions...");
}

void ContentsController::permissions_reply(const session::TaskReply& reply) {
    if(!bulk_)return;
    const auto waiting=bulk_->waiting.find(reply.object);
    if(waiting==bulk_->waiting.end())return;
    if(!reply.ok || !reply.inventory)++bulk_->failed;
    else for(const auto& item:reply.inventory->items) {
        if(item.type<0 || item.type>=64 || !(bulk_->set.types>>item.type&1))continue;
        auto changed=with_permissions(item,bulk_->set);
        if(changed==item)continue;
        session::TaskRequest update;update.kind=session::TaskRequest::Kind::update_item;update.object=waiting->second;update.item=std::move(changed);
        send(std::move(update));++bulk_->items;
    }
    bulk_->waiting.erase(waiting);
}

std::pair<session::Uuid,std::vector<session::TaskItem>> ContentsController::rezzable(const std::vector<session::Uuid>& ids) const {
    std::pair<session::Uuid,std::vector<session::TaskItem>> out;
    if(!target_ || !inventory_)return out;
    out.first=target_->root.id;
    for(const auto& id:ids)if(const auto* item=find(id);item && item->type==session::asset_object && (item_rights(*item,agent_)&session::permission_copy) &&
                                                        (item->base_mask&session::permission_transfer))out.second.push_back(*item);
    return out;
}

void ContentsController::action(const ContentsAction& request) {
    if(!target_ || !session_)return;
    using Kind=ContentsAction::Kind;
    const bool modify=(target_->flags&world::object_modify_flag)!=0;
    if(request.kind==Kind::refresh){ask_contents();return;}
    if(request.kind==Kind::drop){drop(*target_,request.inventory,request.running);return;}
    if(request.kind==Kind::take){take(request);return;}
    if(request.kind==Kind::create_script || request.kind==Kind::create_notecard) {
        const bool script=request.kind==Kind::create_script;
        if(!modify){show("You can't modify this object.");return;}
        // The reference viewer's description: the local time and the item's kind.
        const auto now=std::time(nullptr);std::tm local{};localtime_s(&local,&now);
        char stamp[32]{};std::strftime(stamp,sizeof stamp,"%Y-%m-%d %H:%M:%S ",&local);
        if(!script) {
            notecard_query_=session_->create_task_notecard(target_->root.id,std::string(stamp)+"note card");
            if(!notecard_query_)show("Not connected; no notecard was made.");
            return;
        }
        session::TaskRequest create;create.kind=session::TaskRequest::Kind::create_script;create.object=target_->root;create.running=true;
        create.item=session::new_script_item(agent_,target_->root.id,std::int64_t(now),std::string(stamp)+"lsl2 script");
        if(!session_->task_request(create)){show("Not connected; no script was made.");return;}
        show("New script added.");
        refresh_at_=Clock::now()+std::chrono::seconds(1);
        return;
    }
    if(request.kind==Kind::permissions){start_permissions(request.permissions);return;}
    if(!inventory_ || request.items.empty())return;
    if(request.kind==Kind::remove) {
        std::vector<session::TaskItem> items;
        if(modify)for(const auto& id:request.items)if(const auto* item=find(id))items.push_back(*item);
        remove(items);return;
    }
    const auto* found=find(request.items.front());
    if(!found)return;
    const auto model=describe_contents({&*inventory_,state_,target_->flags,agent_,target_->attachment,false});
    const auto row=std::find_if(model.rows.begin(),model.rows.end(),[&](const ContentsRow& r){return r.item==found->id;});
    if(row==model.rows.end())return;
    if(request.kind==Kind::rename){if(row->can_rename)rename(*found,request.text);return;}
    if(request.kind!=Kind::open || !row->can_open || !ui_)return;
    if(row->script)open_script(*found);
    else if(row->notecard)open_notecard(*found);
    else ui_->open_contents_item(*found);
}

void ContentsController::update(session::Session* session,const std::optional<Target>& target,const session::Uuid& agent,Ui& ui) {
    bind(ui);
    const auto now=Clock::now();
    session_=session;
    if(agent!=agent_){agent_=agent;dirty_=true;}
    const bool changed=target.has_value()!=target_.has_value() || (target && target_ && !(target->root==target_->root));
    if(changed) {
        target_=target;inventory_.reset();refresh_at_.reset();notice_.clear();notecard_query_=0;outbox_target_=false;dirty_=true;
        state_=target_ ? ContentsModel::State::loading : ContentsModel::State::none;
        ask_contents();
    } else if(target && target_ && (target->flags!=target_->flags || target->attachment!=target_->attachment)){target_=target;dirty_=true;}
    if(bulk_ && session_) {
        while(bulk_->waiting.size()<4 && !bulk_->todo.empty() && outbox_.size()<64) {
            session::TaskRequest ask;ask.kind=session::TaskRequest::Kind::contents;ask.object=bulk_->todo.front();
            bulk_->waiting.emplace(ask.object.id,ask.object);bulk_->todo.pop_front();send(std::move(ask));
        }
    }
    pump(now);
    if(bulk_ && bulk_->todo.empty() && bulk_->waiting.empty() && outbox_.empty()) {
        show(bulk_->failed ? "Some contents could not be read; permissions set on "+std::to_string(bulk_->items)+(bulk_->items==1 ? " item." : " items.") :
             bulk_->items ? "Permissions set on "+std::to_string(bulk_->items)+(bulk_->items==1 ? " item." : " items.") : std::string("No permissions needed changing."));
        bulk_.reset();
    }
    if(notecard_query_ && session_)if(const auto made=session_->task_item_made();made.done && made.query>=notecard_query_) {
        notecard_query_=0;show(made.error.empty() ? "New notecard added." : made.error);
        if(made.error.empty())refresh_at_=now;
    }
    if(folder_refresh_ && now>=folder_refresh_->first) {
        if(session_)if(const auto inventory=session_->inventory())inventory->refresh(folder_refresh_->second);
        folder_refresh_.reset();
    }
    if(refresh_at_ && now>=*refresh_at_){refresh_at_.reset();ask_contents();}
    auto& editor=ui.script_editor();
    const auto opened=ui_ ? ui_->object_contents_object() : session::Uuid{};
    if(session_)for(auto& reply:session_->take_task_replies([&](const session::TaskReply& r){return opened==session::Uuid{} || r.object!=opened || (bulk_ && bulk_->waiting.contains(r.object));})) {
        using Kind=session::TaskReply::Kind;
        if(reply.kind==Kind::contents) {
            permissions_reply(reply);
            if(!target_ || reply.object!=target_->root.id)continue;
            // A failed refresh keeps the list already shown.
            if(reply.ok && reply.inventory){inventory_=std::move(reply.inventory);state_=ContentsModel::State::ready;}
            else if(!inventory_)state_=ContentsModel::State::failed;
            dirty_=true;
            // The open script's item may have changed (a new asset after a save elsewhere).
            if(script_ && inventory_ && script_->object.id==target_->root.id)
                for(const auto& item:inventory_->items)if(item.id==script_->item.id)script_->item=item;
        } else if(reply.kind==Kind::script_text) {
            auto& notes=ui.notecard_editor();
            if(note_ && reply.object==note_->object.id && reply.item==note_->item.id && notes.showing(reply.object,reply.item)) {
                if(!reply.ok){notes.load_failed(note_failure(reply.status));continue;}
                auto card=notecard::parse(reply.text);
                if(!card){notes.load_failed("This notecard could not be read.");continue;}
                note_->embedded=std::move(card->embedded);
                notes.loaded(std::move(card->text),card->items);
                continue;
            }
            if(!script_ || reply.object!=script_->object.id || reply.item!=script_->item.id || !editor.showing(reply.object,reply.item))continue;
            if(reply.ok)editor.loaded(std::move(reply.text));else editor.load_failed(load_failure(reply.status));
        } else if(reply.kind==Kind::running) {
            if(script_ && editor.showing(reply.object,reply.item))editor.running_state(reply.running);
        }
    }
    std::optional<std::pair<session::Uuid,session::ScriptSave>> saved;
    {std::lock_guard lock(save_mutex_);saved.swap(save_result_);}
    if(saved && script_ && saved->first==script_->item.id && editor.showing(script_->object.id,script_->item.id)) {
        editor.saved(saved->second);
        if(saved->second.saved && script_->object.id==session::Uuid{}) {
            // A script in the agent's inventory: its item now has the new asset (the inventory hears it from the simulator).
            if(saved->second.asset!=session::Uuid{})script_->item.asset=saved->second.asset;
        } else if(saved->second.saved) {
            if(saved->second.asset!=session::Uuid{})script_->item.asset=saved->second.asset;
            // The item has a new asset, and the script may have started or stopped.
            if(target_ && target_->root==script_->object)refresh_at_=now+std::chrono::milliseconds(500);
            if(session_) {
                session::TaskRequest running;running.kind=session::TaskRequest::Kind::running;running.object=script_->object;running.asset.item=script_->item.id;
                session_->task_request(running);
            }
        }
    }
    std::optional<std::pair<session::Uuid,session::ScriptSave>> note_saved;
    {std::lock_guard lock(save_mutex_);note_saved.swap(note_result_);}
    if(note_saved && note_ && note_saved->first==note_->item.id && ui.notecard_editor().showing(note_->object.id,note_->item.id)) {
        ui.notecard_editor().saved(note_saved->second);
        if(note_saved->second.saved) {
            if(note_saved->second.asset!=session::Uuid{})note_->item.asset=note_saved->second.asset;
            if(note_->object.id!=session::Uuid{} && target_ && target_->root==note_->object)refresh_at_=now+std::chrono::milliseconds(500);
        }
    }
    if(dirty_) {
        dirty_=false;
        auto model=describe_contents({inventory_ ? &*inventory_ : nullptr,state_,target_ ? target_->flags : 0u,agent_,target_ && target_->attachment,
                                      session_ && session_->can_create_task_notecard()});
        model.notice=notice_;
        ui.set_build_contents(model);
    }
}

}
