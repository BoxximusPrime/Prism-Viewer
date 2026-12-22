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

void ContentsController::drop(const ContentsAction& request) {
    if(!session_ || !target_)return;
    auto inventory=session_->inventory();
    if(!inventory)return;
    unsigned sent=0;std::string refused;
    for(const auto& id:request.inventory) {
        const auto found=inventory->resolve_item(id);
        const auto item=found ? task_item(*found) : std::nullopt;
        if(!item){if(refused.empty())refused="That can't go into an object.";continue;}
        if(auto why=drop_refusal(*item,target_->flags,agent_);!why.empty()){if(refused.empty())refused=std::move(why);continue;}
        session::TaskRequest add;add.kind=session::TaskRequest::Kind::add_item;add.object=target_->root;add.item=*item;
        add.item.created=std::int64_t(std::time(nullptr));add.running=request.running;
        if(session_->task_request(add))++sent;
        if(sent>=32)break;
    }
    if(sent) {
        show(sent==1 ? "Added 1 item." : "Added "+std::to_string(sent)+" items.");
        refresh_at_=Clock::now()+std::chrono::seconds(1);
    }
    if(!refused.empty())show(sent ? notice_+" "+refused : refused);
}

void ContentsController::action(const ContentsAction& request) {
    if(!target_ || !session_)return;
    if(request.kind==ContentsAction::Kind::refresh){ask_contents();return;}
    if(request.kind==ContentsAction::Kind::drop){drop(request);return;}
    if(request.kind==ContentsAction::Kind::create_script) {
        if(!(target_->flags&world::object_modify_flag)){show("You can't modify this object.");return;}
        // The reference viewer's description: the local time and the script's kind.
        const auto now=std::time(nullptr);std::tm local{};localtime_s(&local,&now);
        char stamp[32]{};std::strftime(stamp,sizeof stamp,"%Y-%m-%d %H:%M:%S ",&local);
        session::TaskRequest create;create.kind=session::TaskRequest::Kind::create_script;create.object=target_->root;create.running=true;
        create.item=session::new_script_item(agent_,target_->root.id,std::int64_t(now),std::string(stamp)+"lsl2 script");
        if(!session_->task_request(create)){show("Not connected; no script was made.");return;}
        show("New script added.");
        refresh_at_=Clock::now()+std::chrono::seconds(1);
        return;
    }
    if(!inventory_)return;
    const auto found=std::find_if(inventory_->items.begin(),inventory_->items.end(),[&](const session::TaskItem& item){return item.id==request.item;});
    if(found==inventory_->items.end())return;
    const auto model=describe_contents({&*inventory_,state_,target_->flags,agent_});
    const auto row=std::find_if(model.rows.begin(),model.rows.end(),[&](const ContentsRow& r){return r.item==request.item;});
    if(row==model.rows.end())return;
    if(request.kind==ContentsAction::Kind::open) {
        if(row->script && row->can_open)open_script(*found);
        else if(row->notecard && row->can_open)open_notecard(*found);
        return;
    }
    if(request.kind==ContentsAction::Kind::remove && row->can_delete && ui_) {
        const auto object=target_->root;const auto item=found->id;
        ui_->confirm_action("Delete item","Delete "+row->name+" from this object? It does not go to your Trash.","Delete",[this,object,item] {
            if(!session_)return;
            session::TaskRequest remove;remove.kind=session::TaskRequest::Kind::remove;remove.object=object;remove.asset.item=item;
            if(session_->task_request(remove) && target_ && target_->root==object)refresh_at_=Clock::now()+std::chrono::milliseconds(600);
        });
    }
}

void ContentsController::update(session::Session* session,const std::optional<Target>& target,const session::Uuid& agent,Ui& ui) {
    bind(ui);
    const auto now=Clock::now();
    session_=session;
    if(agent!=agent_){agent_=agent;dirty_=true;}
    const bool changed=target.has_value()!=target_.has_value() || (target && target_ && !(target->root==target_->root));
    if(changed) {
        target_=target;inventory_.reset();refresh_at_.reset();notice_.clear();dirty_=true;
        state_=target_ ? ContentsModel::State::loading : ContentsModel::State::none;
        ask_contents();
    } else if(target && target_ && target->flags!=target_->flags){target_->flags=target->flags;dirty_=true;}
    if(refresh_at_ && now>=*refresh_at_){refresh_at_.reset();ask_contents();}
    auto& editor=ui.script_editor();
    const auto opened=ui_ ? ui_->object_contents_object() : session::Uuid{};
    if(session_)for(auto& reply:session_->take_task_replies([&](const session::TaskReply& r){return opened==session::Uuid{} || r.object!=opened;})) {
        using Kind=session::TaskReply::Kind;
        if(reply.kind==Kind::contents) {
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
        auto model=describe_contents({inventory_ ? &*inventory_ : nullptr,state_,target_ ? target_->flags : 0u,agent_});
        model.notice=notice_;
        ui.set_build_contents(model);
    }
}

}
