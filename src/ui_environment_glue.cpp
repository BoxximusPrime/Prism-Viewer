// Ui's side of the Environment window and editor (doc/environment-ui.md): what they are given (EnvironmentServices),
// the World menu's environment entries, the inventory's settings items and the texture picker's environment target.
#include "ui.h"
#include "ui_elements.h"
#include "environment_control.h"
#include "ui_environment.h"
#include "ui_environment_editor.h"
#include "ui_color_picker.h"
#include "user_prefs.h"
#include <fstream>
#include <iterator>

namespace prism {
environment::Control& Ui::environment() {return *environment_control_;}

void Ui::bind_environment(Rml::ElementDocument* document) {
    environment_menu_key_=~0ull;
    day_slider_=-1;day_labels_={}; // a new document's sliders and labels start over
    environment_window_->bind(document);environment_editor_->bind(document);
    EnvironmentServices services;
    services.control=environment_control_.get();services.colors=color_picker_.get();services.owner=window_;
    services.close_texture=[this] {if(texture_picker_.open && texture_picker_.target==picker::Target::environment)close_texture_picker(true);};
    services.pick_texture=[this,close=services.close_texture](std::string title,session::Uuid current,std::function<void(const session::Uuid&)> chosen,std::vector<std::pair<std::string,session::Uuid>> quick) {
        // Another texture of the same window or editor: the picker starts again for this one.
        close();
        environment_texture_={std::move(title),current,std::move(chosen),std::move(quick)};
        open_texture_picker(picker::Target::environment);
    };
    services.land=[this] {return environment_land();};
    services.confirm=[this](const std::string& title,const std::string& message,const std::string& label,std::function<void()> confirm) {confirm_action(title,message,label,std::move(confirm));};
    // In photo mode both are for its pictures only, like its own buttons: nothing is saved, and leaving puts the sky back.
    services.preset=[this](std::optional<lighting::Preset> preset) {
        if(!choose_environment())return;
        if(!photo_document_) {set_time_of_day(preset,true);return;}
        hold_photo_environment();set_day_position(std::nullopt);photo_.shared=false;set_time_of_day(preset,false);show_photo_values();
    };
    services.use_shared=[this] {
        if(!choose_environment())return;
        if(!photo_document_) {environment_control_->clear_local();set_time_of_day(std::nullopt,true);return;}
        hold_photo_environment();environment_control_->clear_local();
        set_day_position(std::nullopt);photo_.shared=true;set_time_of_day(std::nullopt,false);show_photo_values();
    };
    services.real_time=[this] {if(choose_environment())set_day_position(std::nullopt);};
    services.edit_item=[this](const environment::Item& item) {environment_editor_->open_item(item);};
    services.edit_new=[this](environment::Kind kind) {environment_editor_->open_new(kind);};
    services.edit_shared=[this](environment::SharedChange::Target target) {environment_editor_->open_shared(target);};
    services.trash_item=[this](const std::string& item) {
        const auto trash=inventory_model_ ? inventory_model_->trash_folder() : std::nullopt;
        if(trash && !inventory_model_->move({item},*trash))environment_notice("Could not move that to the trash");
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
    };
    environment_window_->set_services(services);environment_editor_->set_services(std::move(services));
    auto& control=*environment_control_;
    // The person's own environment and a preset exclude each other: the newer choice wins, over photo mode's preset and
    // the one it would go back to as well.
    control.set_local_listener([this] {
        // One picked in photo mode is for its pictures: the preset from before stays saved, and comes back on leaving.
        if(photo_document_ && photo_.env_picked) {photo_.shared=false;set_time_of_day(std::nullopt,false);show_photo_values();return;}
        const bool preset=time_of_day_ || (photo_document_ && photo_.time_before);
        photo_.shared=false;photo_.time_before.reset();
        set_time_of_day(std::nullopt,false);show_photo_values();
        if(preset)UserPrefs::Save("environment.time_of_day",std::string("region"));
    });
    // A teleport went back to the shared environment (with that option on): no preset, the real time.
    control.set_shared_listener([this] {photo_.local_before.reset();set_time_of_day(std::nullopt,true);});
    control.set_parcel_rights([this] {return environment_parcel_rights_;});
}

void Ui::update_environment() {
    if(!environment_control_)return;
    auto& control=*environment_control_;
    if(environment_session_!=session_) {environment_session_=session_;control.set_session(session_);}
    control.update();
    // The inventory menu's Apply to Parcel/Region: once made, back to the shared environment to show it (as the old viewer).
    std::erase_if(environment_shared_tickets_,[&](std::uint64_t ticket) {
        const auto result=control.take_result(ticket);
        if(!result)return false;
        if(result->ok) {control.clear_local();set_time_of_day(std::nullopt,true);}
        else environment_notice(result->error.empty() ? "The environment was not changed" : result->error);
        return true;
    });
    // A sky, water or day for me that could not be had: told by the window when it was chosen there, else in the inventory
    // (its Use, World > Midday (Legacy), one kept from the last login).
    if(const auto& failure=control.apply_failure();failure.serial!=environment_failure_) {
        environment_failure_=failure.serial;
        if(!environment_window_->apply_failed(failure.asset,failure.error))
            environment_notice((failure.name.empty() ? std::string("Your environment") : "\""+failure.name+"\"")+" could not be loaded"+(failure.error.empty() ? std::string() : ": "+failure.error));
    }
    // About Land's rule for the parcel the agent stands in; it reads groups and the parcel, so not every frame.
    if(const auto now=std::chrono::steady_clock::now();now>=environment_rights_at_) {
        environment_rights_at_=now+std::chrono::seconds(1);
        environment_parcel_rights_=false;
        if(session_ && session_state_==session::State::online)
            if(const auto land=session_->about_land(false);land.parcel)environment_parcel_rights_=land_rights(*land.parcel).environment;
    }
    if(!document_)return;
    environment_window_->update({time_of_day_,day_position_.has_value()});
    environment_editor_->update();
    // The World menu's marks: the preset, Shared, Midday (Legacy) and Pause Clouds.
    const auto* local=control.local() && !control.local_suppressed() ? &*control.local() : nullptr;
    const bool legacy=local && local->item.empty() && local->name=="Midday (Legacy)";
    const std::uint64_t key=(time_of_day_ ? 1+unsigned(*time_of_day_) : 0)|(local ? 8u : 0u)|(legacy ? 16u : 0u)|(day_position_ ? 32u : 0u)|(control.clouds_paused() ? 64u : 0u);
    if(key==environment_menu_key_)return;
    environment_menu_key_=key;
    const auto mark=[&](const Rml::String& id,bool on){if(auto* item=kept_element(id))item->SetClass("selected",on);};
    mark("menu-region-environment",!time_of_day_ && !local && !day_position_);
    for(const auto p:lighting::presets)mark("menu-"+Rml::String(lighting::preset_name(p)),p==time_of_day_ && !local && !day_position_);
    mark("menu-midday-legacy",legacy);
    mark("menu-pause-clouds",control.clouds_paused());
}

void Ui::open_environment(std::optional<int> tab) {
    if(environment_control_ && environment_control_->locked()) {refuse_rlv("Environment");return;}
    time_visible_=true;apply_settings();
    environment_window_->open(tab ? std::optional(EnvironmentWindow::Tab(*tab)) : std::nullopt);
}

bool Ui::is_environment_item(const std::string& inventory_id) {
    return environment_control_ && environment_control_->item(inventory_id);
}

bool Ui::open_environment_item(const std::string& inventory_id) {
    if(!environment_control_)return false;
    const auto* item=environment_control_->item(inventory_id);
    if(!item)return false;
    if(environment_control_->locked())refuse_rlv("Environment");
    else environment_editor_->open_item(*item);
    return true;
}

EnvironmentLand Ui::environment_land() const {
    if(!session_ || session_state_!=session::State::online)return {};
    return {agent_region_handle_,session_->agent_parcel()};
}

void Ui::environment_notice(std::string message) {
    inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

void Ui::environment_item_action(const std::string& action,const std::string& inventory_id) {
    if(!environment_control_ || !inventory_model_)return;
    if(environment_control_->locked()) {refuse_rlv("Environment");return;}
    const auto resolved=inventory_model_->resolve_item(inventory_id);
    const auto* item=resolved ? environment_control_->item(resolved->id) : nullptr;
    if(!item) {
        const bool trashed=inventory_model_->in_trash(inventory_id) || (resolved && inventory_model_->in_trash(resolved->id));
        environment_notice(trashed ? "Items in the Trash can't be used" : "That environment setting isn't loaded yet");return;
    }
    if(action=="inventory-menu-env-use") {if(!environment_control_->apply_local(*item))environment_notice("That environment setting can't be shown now");return;}
    const bool region=action=="inventory-menu-env-apply-region";
    const auto copy=*item;
    confirm_action(region ? "Apply to Region" : "Apply to Parcel",
        "Show \""+item->name+"\" to everyone on this "+(region ? "region" : "parcel")+"?",region ? "Apply to Region" : "Apply to Parcel",
        [this,copy,region,land=environment_land()] {
            if(environment_control_->locked()) {refuse_rlv("Environment");return;} // since the question was asked
            if(!land.holds(region,environment_land())) {environment_notice(region ? "You left the region" : "You left the parcel");return;}
            // No track: a sky or water becomes the whole environment, as in the old viewer.
            environment::SharedChange change;change.target=region ? environment::SharedChange::Target::region : environment::SharedChange::Target::parcel;
            change.item=copy;if(!region)change.parcel=land.parcel;
            if(const auto ticket=environment_control_->change_shared(std::move(change)))environment_shared_tickets_.push_back(ticket);
            else environment_notice("The environment can't be changed right now");
        });
}

// The texture picker for a sky's or water's texture: each pick shows at once, Revert puts back what was there. `chosen`
// may close the picker (close_texture), so it runs from a copy.
picker::Reply Ui::environment_texture_picker(picker::Request::Action action,const session::Uuid& texture) {
    auto& e=environment_texture_;const auto chosen=e.chosen;const auto was=e.was;
    if(!chosen)return {"There is nothing to texture."};
    picker::Reply reply;
    switch(action) {
    case picker::Request::Action::open: reply.current=e.was;reply.subject=e.title;break;
    case picker::Request::Action::apply: chosen(texture);break;
    case picker::Request::Action::revert: chosen(was);break;
    case picker::Request::Action::close: e={};break;
    }
    return reply;
}

bool Ui::edit_environment_file(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);
    if(!file)return false;
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file),{}};
    const auto value=environment::decode_llsd(bytes);
    if(!value)return false;
    const auto name=path.stem().string();
    if(environment_editor_->open_value(*value,name))return true;
    // A WindLight sky or water file of the old format.
    if(const auto sky=environment::read_legacy_sky(*value))return environment_editor_->open_value(environment::write_sky(*sky,name),name);
    if(const auto water=environment::read_legacy_water(*value))return environment_editor_->open_value(environment::write_water(*water,name),name);
    return false;
}
}
