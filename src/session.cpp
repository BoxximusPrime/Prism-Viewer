#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "session.h"
#include "io_counters.h"
#include "rlv.h"
#include "rlv_chat.h"
#include "session_gate.h"
#include "user_prefs.h"
#include <limits>
#include "outfit_sync.h"
#include "session_capabilities.h"
#include "session_environment.h"
#include "llsd_binary.h"
#include <windows.h>
#include <shlobj.h>
#include <share.h>

#include <algorithm>
#include <cctype>
#include <format>
#include <cmath>
#include <sstream>
#include <charconv>
#include <cstdio>
#include <ctime>
#include <random>

namespace prism::session {
namespace {
using namespace std::chrono_literals;
constexpr std::wstring_view login_url = L"https://login.agni.lindenlab.com/cgi-bin/login.cgi";
void wipe(std::string& value) { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); value.clear(); }
struct Wipe { std::string& value; ~Wipe() { wipe(value); } };
const char* state_name(State state)
{
    switch (state) {
        case State::authenticating: return "authenticating"; case State::mfa: return "mfa";
        case State::tos: return "tos"; case State::critical: return "critical"; case State::connecting: return "connecting";
        case State::online: return "online"; case State::logging_out: return "logging_out";
        case State::offline: return "offline"; case State::failed: return "failed";
    }
    return "failed";
}
const char* failure_name(Failure failure)
{
    switch (failure) {
        case Failure::none: return "none"; case Failure::invalid_input: return "invalid_input"; case Failure::rejected: return "rejected";
        case Failure::secure_connection: return "secure_connection"; case Failure::network: return "network";
        case Failure::timeout: return "timeout"; case Failure::protocol: return "protocol";
        case Failure::disconnected: return "disconnected"; case Failure::capability: return "capability";
        case Failure::world_overflow: return "world_overflow";
    }
    return "protocol";
}
Failure http_failure(HttpError error)
{
    if (error == HttpError::tls) return Failure::secure_connection;
    if (error == HttpError::timeout) return Failure::timeout;
    if (error == HttpError::invalid_url || error == HttpError::redirect || error == HttpError::too_large) return Failure::protocol;
    return Failure::network;
}
std::span<const std::uint8_t> bytes(std::string_view text)
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()),text.size()};
}
std::string_view body(const HttpResult& result)
{
    return {reinterpret_cast<const char*>(result.body.data()),result.body.size()};
}
std::filesystem::path inventory_cache_path(const Uuid& agent) {
    PWSTR path=nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&path))) return {};
    auto result=std::filesystem::path(path)/L"Prism"/L"inventory"/L"secondlife-v1"/(inventory_uuid(agent)+".json");
    CoTaskMemFree(path); return result;
}

}

Session::Session(const std::filesystem::path& evidence, HttpTransport transport, std::function<bool(LoginInput&)> device_identifiers)
    : transport_(std::move(transport)), device_identifiers_(std::move(device_identifiers)), started_(std::chrono::steady_clock::now())
{
    if (!evidence.empty()) {
        // The last session's evidence is kept as session-evidence.previous.jsonl: after a crash, the relaunch the crash
        // notice asks for would otherwise wipe it. Where another viewer still writes the file, this one writes its own.
        auto path=evidence;std::error_code error;
        if (std::filesystem::file_size(evidence,error)>0 && !error) {
            auto previous=evidence;previous.replace_extension(L".previous.jsonl");
            std::filesystem::rename(evidence,previous,error);
            if (error) path.replace_filename(evidence.stem().wstring()+L"-"+std::to_wstring(GetCurrentProcessId())+L".jsonl");
        }
        evidence_.open(path,std::ios::binary | std::ios::trunc,_SH_DENYWR); // kept from other writers
        if (!evidence_.is_open()) {
            evidence_.clear();path.replace_filename(evidence.stem().wstring()+L"-"+std::to_wstring(GetCurrentProcessId())+L".jsonl");
            evidence_.open(path,std::ios::binary | std::ios::trunc);
        }
        disconnect_log_=evidence.parent_path()/"disconnects.log";
    }
}
Session::~Session()
{
    save_hover_height();
    {
        std::unique_lock lock(mutex_);
        if (circuit_active_) {
            logout_ = true;
            changed_.notify_all();
            changed_.wait_for(lock,6s,[&] { return !circuit_active_; });
        }
    }
    object_job_thread_.request_stop();
    if (object_job_thread_.joinable()) object_job_thread_.join();
    cancel();
    if (worker_.joinable()) worker_.join();
    wipe(answer_token_);
}
void Session::logout_now(std::chrono::milliseconds wait)
{
    save_hover_height();
    std::unique_lock lock(mutex_);
    if (!circuit_active_) return;
    logout_ = true;
    changed_.notify_all();
    changed_.wait_for(lock,wait,[&] { return !circuit_active_; });
}
void Session::load_hover_height() {
    hover_.reset();hover_saved_.reset();
    const auto account=inventory_uuid(session_agent_);
    const auto height=UserPrefs::GetForAccount(account,"hover-height",std::numeric_limits<float>::quiet_NaN());
    if(std::isfinite(height) && height>=-3.f && height<=3.f){hover_=Vec3{0,0,height};hover_saved_=height;++hover_revision_;}
}
Session::HoverHeight Session::hover_height() {
    std::lock_guard lock(mutex_);
    return {session_agent_,hover_?std::optional<float>((*hover_)[2]):std::nullopt,chat_ready_ && !logout_ && hover_capable_,hover_save_error_.empty()?hover_error_:hover_save_error_};
}
bool Session::set_hover_height(float height,bool later) {
    if(!std::isfinite(height) || height < -3.f || height > 3.f)return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_ || !hover_capable_ || session_agent_==Uuid{})return false;
    if(later) {
        if(hover_saved_==height)hover_save_.reset(); // back to what is saved
        else if(!hover_save_ || hover_save_->height!=height)hover_save_=HoverSave{inventory_uuid(session_agent_),height,std::chrono::steady_clock::now()+std::chrono::seconds(3)};
    } else {
        const bool saved=UserPrefs::SaveForAccount(inventory_uuid(session_agent_),"hover-height",height);
        hover_save_error_=saved?"":"Hover height could not be saved locally";if(saved)hover_saved_=height;
        hover_save_.reset();
    }
    if(hover_ && (*hover_)[2]==height && hover_error_.empty())return true;
    hover_=Vec3{0,0,height};hover_error_.clear();++hover_revision_;hover_changed_=std::chrono::steady_clock::now();changed_.notify_all();return true;
}
void Session::save_hover_height() {
    if(!hover_save_)return;
    const auto save=*std::exchange(hover_save_,std::nullopt);
    const bool saved=UserPrefs::SaveForAccount(save.account,"hover-height",save.height);
    std::lock_guard lock(mutex_);
    hover_save_error_=saved?"":"Hover height could not be saved locally";if(saved)hover_saved_=save.height;
}
void Session::set_object_cache(std::shared_ptr<world::ObjectCache> cache)
{
    std::lock_guard lock(mutex_); object_cache_=std::move(cache);
}
bool Session::start(LoginInput input)
{
    cancel();
    if (worker_.joinable()) worker_.join();
    save_hover_height();away_=false;
    std::uint64_t generation;
    {
        std::lock_guard lock(mutex_);
        generation = ++generation_; ++login_serial_; dropped_ = 0; events_.clear(); world_events_.clear(); awaiting_ = answered_ = false;
        typing_in_.clear(); typing_out_.clear();hover_.reset();hover_capable_=false;hover_revision_=0;hover_changed_={};hover_error_.clear();hover_save_error_.clear();hover_saved_.reset();
        friend_presence_out_.clear();friend_rights_out_.clear();unfriend_out_.clear();avatar_search_out_.reset();avatar_search_={};reset_directory();
        {const auto revision=blocks_.revision+1;blocks_={};blocks_.revision=revision;} block_out_.assign(1,BlockEdit{}); block_early_.clear(); block_requests_=1;
        parcel_music_.reset(); parcel_requests_out_.clear(); hovered_parcel_.reset(); parcel_actions_out_.clear(); parcel_highlight_wanted_=false; parcel_highlight_.objects.clear(); ++parcel_highlight_.revision; selection_.reset(); selection_wanted_=false; parcel_overlays_.clear(); ban_lines_.reset(); {const auto revision=about_land_.revision+1;about_land_={};about_land_.revision=revision;} about_land_parcel_=0;
        groups_.clear(); agent_data_={}; group_names_.clear(); group_names_asked_.clear(); group_names_out_.clear();
        chat_ready_=false; hold_detached_=false; detached_in_.clear(); chat_out_.clear(); dm_out_.clear(); dm_in_.clear(); notifications_in_.clear(); notifications_out_.clear(); notification_http_out_.clear(); notification_accept_cap_=false; notification_decline_cap_=false; friendship_accept_cap_=false; friendship_decline_cap_=false;experience_cap_=false; notification_results_.clear(); region_flags_.clear(); voice_regions_.clear(); ++voice_revision_; profiles_out_.clear(); groups_out_.clear(); group_settings_out_.clear(); group_requests_out_.clear(); group_replies_in_.clear(); group_members_endpoint_.reset(); clear_group_chat(); groups_in_.clear(); picks_out_.clear(); picks_in_.clear(); profiles_in_.clear(); friends_={}; landmark_out_.reset(); landmark_result_.reset(); landmark_busy_=false; landmark_info_out_.clear(); place_names_out_.clear(); place_pending_.clear(); place_handles_.clear(); parcel_info_out_.clear(); parcel_lookups_.clear(); landmark_info_in_.clear(); session_name_=input.first+" "+input.last; animations_out_.clear(); animations_start_out_.clear(); stop_all_out_=false; controls_taken_={}; controls_passed_={}; control_release_out_=false; follow_cams_in_.clear(); follow_cams_in_.push_back(FollowCamChange{.clear=true}); sit_responses_in_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); attachments_out_.clear(); outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false; session_agent_={}; chat_in_.clear(); script_commands_in_.clear(); script_replies_out_.clear(); inventory_.reset(); avatar_names_.reset(); teleporting_=false; teleport_out_.reset();
        wipe(answer_token_); camera_.reset(); input_.reset(); money_balance_.reset(); money_transactions_.clear(); last_packet_ticks_=0; appearance_service_flags_=0; mesh_endpoint_.reset(); texture_endpoint_.reset(); legacy_material_endpoint_.reset(); legacy_material_regions_.clear(); appearance_endpoint_.reset();
        asset_stop_=std::stop_source{}; mesh_capability_flags_ = 0; legacy_material_capability_flags_=0; logout_ = false;
        tasks_out_.clear(); tasks_in_.clear(); update_script_endpoint_.reset(); update_agent_script_endpoint_.reset(); update_notecard_task_endpoint_.reset(); update_notecard_agent_endpoint_.reset();
        update_settings_task_endpoint_.reset(); update_settings_agent_endpoint_.reset(); region_rights_.reset(); environment_results_.clear();
        modify_material_endpoint_.reset(); object_media_endpoint_.reset(); parcel_properties_endpoint_.reset(); experience_info_endpoint_.reset(); find_experience_endpoint_.reset(); environment_endpoints_.reset(); remote_parcel_endpoint_.reset(); land_resources_endpoint_.reset(); object_cost_endpoint_.reset(); create_task_item_endpoint_.reset(); simulator_features_endpoint_.reset(); script_definitions_endpoint_.reset();
        wearable_save_out_.reset(); wearable_save_result_.reset(); wearable_save_busy_=false; asset_upload_out_.reset(); asset_upload_in_.reset();
        wearable_create_out_.reset(); wearable_create_pending_=0; wearable_created_.reset();
        wearable_new_out_.reset(); wearable_new_result_.reset(); wearable_new_busy_=false;
    }
    try {
        worker_ = std::jthread([this,input=std::move(input),generation](std::stop_token stop) mutable {counters::name_thread("Session");
            try { run(stop,std::move(input),generation); }
            catch (...) {
                // The failed state alone does not say what was thrown; the evidence keeps the text.
                std::string detail="unknown exception";
                try { throw; } catch (const std::exception& error) { detail=error.what(); } catch (...) {}
                std::uint64_t current; { std::lock_guard lock(mutex_); current=generation_; }
                Event failed{current,State::failed,Failure::protocol}; failed.failure_detail=std::move(detail);
                emit(std::move(failed));
            }
        });
        return true;
    } catch (...) { emit(Event{generation,State::failed,Failure::protocol}); return false; }
}
void Session::answer(bool accept, std::string token)
{
    std::lock_guard lock(mutex_);
    if (!awaiting_ || answered_ || token.size() > 128) { wipe(token); return; }
    accepted_ = accept; wipe(answer_token_); answer_token_ = std::move(token); answered_ = true; changed_.notify_all();
}
void Session::logout() { save_hover_height(); logout_ = true; std::lock_guard lock(mutex_); reset_directory(); landmark_info_out_.clear(); place_names_out_.clear(); place_pending_.clear(); place_handles_.clear(); parcel_info_out_.clear(); parcel_lookups_.clear(); typing_in_.clear(); typing_out_.clear(); chat_ready_=false; chat_out_.clear(); script_commands_in_.clear(); script_replies_out_.clear(); dm_out_.clear(); profiles_out_.clear(); groups_out_.clear(); group_settings_out_.clear(); group_requests_out_.clear(); group_replies_in_.clear(); group_members_endpoint_.reset(); clear_group_chat(); groups_in_.clear(); picks_out_.clear(); picks_in_.clear(); animations_out_.clear(); animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); attachments_out_.clear(); outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false; inventory_.reset(); avatar_names_.reset(); teleport_out_.reset(); asset_stop_.request_stop(); changed_.notify_all(); }
std::string Session::ask_teleport(const TeleportDestination& destination,TeleportLimits& limits)
{
    return gate_ && !gate_->teleport(destination,limits) ? std::string(gate_refusal) : std::string{};
}
void Session::set_teleport_limits(const TeleportLimits& limits)
{
    std::lock_guard lock(mutex_); if (teleporting_) teleport_limits_=limits;
}
// Taken out, asked about without the mutex, and put back in front: this thread alone adds to them. What the circuit
// has taken by then is on its way.
void Session::recheck_actions()
{
    if (!gate_) return;
    std::optional<SeatCommand> seat; std::deque<Touch> touches; std::deque<ObjectEdit> edits; std::deque<TaskRequest> tasks;
    std::deque<CommerceCommand> commerce; std::deque<ParcelAction> parcels;
    {
        std::lock_guard lock(mutex_); if (teleporting_ || logout_) return;
        seat.swap(seat_out_); touches.swap(touches_out_); edits.swap(edits_out_); tasks.swap(tasks_out_); commerce.swap(commerce_out_); parcels.swap(parcel_actions_out_);
    }
    if (seat && !seat->forced && !gate_->seat(*seat)) {if (seat->ground && !seat->stand) ground_sitting_=false; seat.reset();}
    // An end always goes, or the touch stays held; without its beginning the circuit passes it over.
    std::erase_if(touches,[&](const Touch& touch) {return touch.phase!=Touch::Phase::end && !gate_->touch(touch);});
    std::erase_if(edits,[&](const ObjectEdit& edit) {return !gate_->edit(edit);});
    std::erase_if(tasks,[&](const TaskRequest& task) {return !gate_->task(task);});
    std::erase_if(commerce,[&](const CommerceCommand& command) {return !gate_->commerce(command);});
    std::erase_if(parcels,[&](const ParcelAction& action) {return !gate_->parcel(action);});
    std::lock_guard lock(mutex_); if (teleporting_ || logout_) return;
    if (seat) seat_out_=seat;
    const auto back=[](auto& queue,auto& kept) {queue.insert(queue.begin(),std::make_move_iterator(kept.begin()),std::make_move_iterator(kept.end()));};
    back(touches_out_,touches); back(edits_out_,edits); back(tasks_out_,tasks); back(commerce_out_,commerce); back(parcel_actions_out_,parcels);
}
std::string Session::teleport(std::string_view slurl,bool preset)
{
    auto destination=parse_slurl(slurl);
    if (!destination) return "Enter a valid Second Life SLURL.";
    destination->preset=preset;
    return teleport(std::move(*destination));
}
std::string Session::teleport(TeleportDestination destination)
{
    TeleportLimits limits;
    if (auto refused=ask_teleport(destination,limits); !refused.empty()) return refused;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_) return "You must be connected to teleport.";
    if (teleporting_) return "A teleport is already in progress.";
    if (landmark_busy_) return "Wait for the landmark to finish saving before teleporting.";
    teleport_label_=destination.region; teleport_limits_=limits; teleport_out_=std::move(destination); teleporting_=true;
    typing_in_.clear(); typing_out_.clear();
    if (input_) input_->controls=0;
    animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); attachments_out_.clear(); outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false;
    return {};
}
std::string Session::teleport_landmark(const Uuid& asset)
{
    if (asset==Uuid{}) return "This landmark is unavailable.";
    return teleport_landmark_destination(asset);
}
std::string Session::teleport_home() { return teleport_landmark_destination({}); }
std::string Session::teleport_landmark_destination(const Uuid& asset)
{
    // SL uses a null landmark asset to request the agent's home location.
    TeleportDestination destination; destination.landmark=asset;
    TeleportLimits limits;
    if (auto refused=ask_teleport(destination,limits); !refused.empty()) return refused;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_) return "You must be connected to teleport.";
    if (teleporting_) return "A teleport is already in progress.";
    if (landmark_busy_) return "Wait for the landmark to finish saving before teleporting.";
    teleport_label_=asset==Uuid{} ? "home" : ""; teleport_limits_=limits; teleport_out_=std::move(destination); teleporting_=true; typing_in_.clear(); typing_out_.clear();
    if (input_) input_->controls=0; animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); attachments_out_.clear(); outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false; return {};
}
std::string Session::teleport_lure(const Uuid& peer,const Uuid& invitation)
{
    if(rlv_ && !rlv_->allowed(rlv::Behaviour::tplure,peer))return std::string(gate_refusal);
    if(invitation==Uuid{})return "This teleport offer is unavailable.";
    TeleportDestination destination;destination.lure=invitation;
    TeleportLimits limits;
    if(auto refused=ask_teleport(destination,limits);!refused.empty())return refused;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_)return "You must be connected to teleport.";
    if(teleporting_)return "A teleport is already in progress.";
    if(landmark_busy_)return "Wait for the landmark to finish saving before teleporting.";
    teleport_label_.clear();teleport_limits_=limits;teleport_out_=std::move(destination);teleporting_=true;typing_in_.clear();typing_out_.clear();
    if(input_)input_->controls=0;
    animations_start_out_.clear();touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear();attachments_out_.clear();outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false;return {};
}
bool Session::send_teleport_offer(const Uuid& peer,bool request)
{
    if(rlv_ && request && !rlv_->allowed(rlv::Behaviour::tprequest,peer))return false;
    // Under @showloc an offer, which tells where the agent is, goes only to those excepted from @tplure and to friends who
    // are online and let the agent see them on the map (RLVa).
    const bool hidden=rlv_ && !request && !rlv::may_offer_place(*rlv_,peer);
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_ || teleporting_ || peer==Uuid{} || peer==session_agent_ || dm_out_.size()>=32)return false;
    if(hidden && std::none_of(friends_.entries.begin(),friends_.entries.end(),[&](const auto& entry){return entry.id==peer && entry.online && (entry.rights_has&2u);}))return false;
    dm_out_.push_back({peer,session_name_,request?"I'd like to teleport to you.":"Join me at my location.",request?DirectMessage::Kind::teleport_request:DirectMessage::Kind::teleport_offer});return true;
}
bool Session::decline_teleport(const Uuid& peer,const Uuid& invitation)
{
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_ || peer==Uuid{} || peer==session_agent_ || dm_out_.size()>=32)return false;
    dm_out_.push_back({peer,session_name_,"Teleport invitation declined.",DirectMessage::Kind::teleport_declined,invitation});return true;
}
std::string Session::create_favorite_landmark(std::string name,std::string description)
{
    if (name.empty() || name.size()>254 || description.size()>254 || name.find('\0')!=name.npos || description.find('\0')!=description.npos)
        return "Enter a landmark name of up to 254 bytes.";
    auto model=inventory(); if (!model) return "Inventory is not ready.";
    const auto favorites=model->favorites(); const auto folder=parse_uuid(favorites.folder);
    if (!folder || *folder==Uuid{}) return "Favorites folder is not available.";
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || inventory_!=model) return "You must be connected to save a landmark.";
    if (teleporting_) return "Wait for the teleport to finish before saving a landmark.";
    if (landmark_busy_) return "A landmark is already being saved.";
    if (++landmark_callback_==0) ++landmark_callback_;
    landmark_out_=LandmarkRequest{*folder,landmark_callback_,std::move(name),std::move(description)};
    landmark_busy_=true; landmark_result_.reset(); changed_.notify_all(); return {};
}
std::optional<Session::LandmarkResult> Session::poll_landmark_result()
{
    std::lock_guard lock(mutex_); auto result=std::move(landmark_result_); landmark_result_.reset(); return result;
}
bool Session::send_local_chat(std::string message,ChatVolume volume)
{
    if (message.empty() || message.size()>1023 || message.find('\0')!=message.npos) return false;
    const auto [channel,text]=chat_channel(message);
    if (text.empty()) return false;
    // What RLV leaves of it: the line, a shorter one, one for each channel it is redirected to, or nothing (rlv_chat.h).
    auto lines=rlv_ ? rlv::said(*rlv_,channel,text,volume) : std::vector<OutgoingChat>{{channel,std::string(text),volume}};
    std::lock_guard lock(mutex_);
    if (lines.empty() || !chat_ready_ || logout_ || chat_out_.size()+lines.size()>32) return false;
    // Nothing comes back for chat on another channel: the line shows from here, marked with its channel. One that was
    // redirected does not show: what wears the agent's voice says what becomes of it.
    if (channel!=0) {
        LocalChat echo; echo.name=session_name_; echo.message=lines.front().text; echo.source=session_agent_; echo.source_type=1; echo.type=std::uint8_t(lines.front().volume); echo.audible=1; echo.channel=channel;
        if (chat_in_.size()>=128) chat_in_.pop_front();
        chat_in_.push_back(std::move(echo));
    }
    for (auto& line:lines) chat_out_.push_back(std::move(line));
    return true;
}
bool Session::send_script_reply(std::int32_t channel,std::string text)
{
    if (channel==0 || text.size()>1023 || text.find('\0')!=text.npos) return false;
    std::lock_guard lock(mutex_);
    // Kept while the circuit is being made or a teleport is under way; there is nothing to answer once logged out.
    if (logout_ || session_agent_==Uuid{} || script_replies_out_.size()>=4096) return false;
    script_replies_out_.push_back({channel,std::move(text),ChatVolume::shout}); script_replies_waiting_=true; return true;
}
std::deque<LocalChat> Session::poll_script_commands()
{
    std::lock_guard lock(mutex_); std::deque<LocalChat> result; result.swap(script_commands_in_); return result;
}
std::deque<world::Sound> Session::poll_sounds()
{
    std::lock_guard lock(mutex_); std::deque<world::Sound> result; result.swap(sound_in_); return result;
}
std::deque<LocalChat> Session::poll_local_chat()
{
    std::lock_guard lock(mutex_); std::deque<LocalChat> result; result.swap(chat_in_); return result;
}
bool Session::set_direct_typing(const Uuid& peer,bool typing)
{
    if (typing && rlv_ && !rlv::may_send_im(*rlv_,peer)) return false;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || peer==Uuid{} || dm_out_.size()>=32) return false;
    dm_out_.push_back({peer,session_name_,"typing",typing?DirectMessage::Kind::typing_start:DirectMessage::Kind::typing_stop});
    return true;
}
bool Session::send_direct_message(const Uuid& peer,std::string message)
{
    if (rlv_ && !rlv::may_send_im(*rlv_,peer)) return false;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || peer==Uuid{} || message.empty() || message.size()>1023 || message.find('\0')!=std::string::npos || dm_out_.size()>=32) return false;
    dm_out_.push_back({peer,session_name_,std::move(message)}); return true;
}
void Session::recheck_talk()
{
    if (!rlv_) return;
    std::deque<OutgoingChat> chat; std::deque<DirectMessage> messages;
    {
        std::lock_guard lock(mutex_); if (logout_) return;
        chat.swap(chat_out_); messages.swap(dm_out_);
    }
    std::deque<OutgoingChat> kept;
    for (auto& line:chat) {
        if (line.channel!=0) {if (rlv::channel_open(*rlv_,line.channel)) kept.push_back(std::move(line)); continue;}
        for (auto& now:rlv::said(*rlv_,0,line.text,line.volume)) if (kept.size()<32) kept.push_back(std::move(now));
    }
    std::erase_if(messages,[&](const DirectMessage& message) {
        using Kind=DirectMessage::Kind;
        if (message.kind==Kind::message && !message.automatic) return !rlv::may_send_im(*rlv_,message.peer);
        if (message.kind==Kind::teleport_request) return !rlv_->allowed(rlv::Behaviour::tprequest,message.peer);
        return message.kind==Kind::inventory_offered && !rlv_->allowed(rlv::Behaviour::share,message.peer);
    });
    std::lock_guard lock(mutex_); if (logout_) return;
    chat_out_.insert(chat_out_.begin(),std::make_move_iterator(kept.begin()),std::make_move_iterator(kept.end()));
    dm_out_.insert(dm_out_.begin(),std::make_move_iterator(messages.begin()),std::make_move_iterator(messages.end()));
}
bool Session::send_automatic_reply(const Uuid& peer,std::string message)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || peer==Uuid{} || peer==session_agent_ || message.empty() || message.size()>1023 || message.find('\0')!=std::string::npos || dm_out_.size()>=32) return false;
    DirectMessage reply{peer,session_name_,std::move(message)}; reply.automatic=true;
    dm_out_.push_back(std::move(reply)); return true;
}
bool Session::give_inventory(const Uuid& peer,const Uuid& item,std::int8_t asset_type,std::string name)
{
    return give_inventory(peer,std::vector<std::pair<std::int8_t,Uuid>>{{asset_type,item}},std::move(name));
}
bool Session::give_inventory(const Uuid& peer,const std::vector<std::pair<std::int8_t,Uuid>>& entries,std::string name)
{
    if (name.size()>254 || name.find('\0')!=std::string::npos || entries.empty() || entries.size()>42 || entries.front().second==Uuid{}) return false;
    if (rlv_ && !rlv_->allowed(rlv::Behaviour::share,peer)) return false;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || peer==Uuid{} || peer==session_agent_ || dm_out_.size()>=32) return false;
    DirectMessage offer{peer,session_name_,name.empty()?std::string("(no name)"):std::move(name),DirectMessage::Kind::inventory_offered};
    std::random_device random;for (auto& byte:offer.invitation) byte=std::uint8_t(random());
    for (const auto& [type,id]:entries) {offer.bucket.push_back(std::uint8_t(type));offer.bucket.insert(offer.bucket.end(),id.begin(),id.end());}
    dm_out_.push_back(std::move(offer)); return true;
}
bool Session::send_friend_request(const Uuid& peer,std::string message)
{
    if (message.size()>1023 || message.find('\0')!=message.npos) return false;
    // The request goes, but not as a way to write to them.
    if (rlv_ && (!rlv::may_send_im(*rlv_,peer) || !rlv::may_start_im(*rlv_,peer))) message.clear();
    auto model=inventory();
    const auto folder=model?model->folder_for_asset(2):std::nullopt;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || inventory_!=model || !folder || *folder==Uuid{} ||
        peer==Uuid{} || peer==session_agent_ || dm_out_.size()>=32 ||
        std::any_of(friends_.entries.begin(),friends_.entries.end(),[&](const auto& entry){return entry.id==peer;})) return false;
    dm_out_.push_back({peer,session_name_,std::move(message),DirectMessage::Kind::friendship_offer,*folder});
    return true;
}
std::optional<std::int32_t> Session::money_balance()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_?money_balance_:std::nullopt;
}
bool Session::request_map_blocks(std::uint16_t min_x,std::uint16_t max_x,std::uint16_t min_y,std::uint16_t max_y)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || map_out_.size()>=48) return false;
    CircuitCallbacks::MapRequest request;request.min_x=min_x;request.max_x=max_x;request.min_y=min_y;request.max_y=max_y;
    map_out_.push_back(request); changed_.notify_all(); return true;
}
bool Session::request_map_items(std::uint32_t type,std::uint64_t handle)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || map_out_.size()>=48) return false;
    CircuitCallbacks::MapRequest request;request.items=true;request.type=type;request.handle=handle;
    map_out_.push_back(request); changed_.notify_all(); return true;
}
bool Session::request_map_name(const std::string& name)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || map_out_.size()>=48 || name.empty() || name.size()>63) return false;
    CircuitCallbacks::MapRequest request;request.name=name;
    map_out_.push_back(request); changed_.notify_all(); return true;
}
std::uint64_t Session::map_revision() { std::lock_guard lock(mutex_); return map_revision_; }
bool Session::find_friend(const Uuid& peer)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || find_out_.size()>=16) return false;
    const auto entry=std::find_if(friends_.entries.begin(),friends_.entries.end(),[&](const auto& buddy){return buddy.id==peer;});
    if (entry==friends_.entries.end() || !(entry->rights_has & 2u)) return false;
    if (std::find(find_out_.begin(),find_out_.end(),peer)==find_out_.end()) find_out_.push_back(peer);
    changed_.notify_all(); return true;
}
std::map<Uuid,Session::FriendLocation> Session::friend_locations() { std::lock_guard lock(mutex_); return friend_locations_; }
std::map<std::uint64_t,MapRegion> Session::map_regions() { std::lock_guard lock(mutex_); return map_regions_; }
std::map<std::uint64_t,std::vector<MapItem>> Session::map_items(std::uint32_t type)
{
    std::lock_guard lock(mutex_); const auto found=map_items_.find(type);
    return found==map_items_.end() ? std::map<std::uint64_t,std::vector<MapItem>>{} : found->second;
}
bool Session::outfit_links(OutfitLinkEdit edit)
{
    std::lock_guard lock(mutex_);
    if (!circuit_active_ || !chat_ready_ || logout_ || link_edits_.size()>=16) return false;
    link_edits_.push_back(std::move(edit)); return true;
}
std::vector<std::pair<std::uint64_t,std::string>> Session::poll_outfit_links()
{
    std::lock_guard lock(mutex_); std::vector<std::pair<std::uint64_t,std::string>> results; results.swap(link_results_); return results;
}
void Session::hold_detached(bool on)
{
    std::lock_guard lock(mutex_);
    hold_detached_=on; if (on || detached_in_.empty()) return;
    OutfitLinkEdit edit;edit.remove.swap(detached_in_);
    if (circuit_active_ && !logout_) link_edits_.push_back(std::move(edit));
}
std::vector<Uuid> Session::take_detached()
{
    std::lock_guard lock(mutex_); std::vector<Uuid> items; items.swap(detached_in_); return items;
}
std::string Session::parcel_name()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && !teleporting_ && parcel_music_ ? parcel_music_->name : std::string{};
}
std::optional<ParcelRules> Session::parcel_rules()
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !parcel_music_ || !parcel_music_->flags) return {};
    const auto& details=parcel_music_->details;
    const bool owner=details && !details->group_owned && session_agent_!=Uuid{} && details->owner==session_agent_;
    return ParcelRules{*parcel_music_->flags,parcel_music_->see_avatars,owner};
}
std::shared_ptr<const ParcelDetails> Session::about_land_parcel(bool selected) const
{
    if (!chat_ready_ || logout_ || teleporting_) return {};
    if (selected) return selection_ ? selection_->parcel : nullptr;
    return parcel_music_ ? parcel_music_->details : nullptr;
}
Session::AboutLand Session::about_land(bool selected)
{
    std::lock_guard lock(mutex_);
    auto result=about_land_;
    result.parcel=about_land_parcel(selected);
    if (!result.parcel || result.parcel->local_id!=about_land_parcel_ || selected!=about_land_selected_) {
        const auto revision=result.revision; result=AboutLand{}; result.revision=revision;
        result.parcel=about_land_parcel(selected);
    }
    return result;
}
bool Session::select_parcel(const Vec3& point)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !std::isfinite(point[0]) || !std::isfinite(point[1])) return false;
    selection_.reset(); selection_wanted_=true; selection_area_.reset();
    std::erase_if(parcel_requests_out_,[](const ParcelRequest& r){return r.kind==ParcelRequest::Kind::select || r.kind==ParcelRequest::Kind::select_area;});
    ParcelRequest request; request.kind=ParcelRequest::Kind::select; request.point=point;
    parcel_requests_out_.push_back(request);
    return true;
}
bool Session::select_land(const LandArea& area,bool snap)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !(area.east>area.west) || !(area.north>area.south)) return false;
    selection_.reset(); selection_wanted_=true; selection_area_.reset(); if (!snap) selection_area_=area;
    std::erase_if(parcel_requests_out_,[](const ParcelRequest& r){return r.kind==ParcelRequest::Kind::select || r.kind==ParcelRequest::Kind::select_area;});
    ParcelRequest request; request.kind=ParcelRequest::Kind::select_area; request.area=area; request.snap=snap;
    parcel_requests_out_.push_back(request);
    return true;
}
bool Session::request_hovered_parcel(const Vec3& point)
{
    std::lock_guard lock(mutex_);
    hovered_parcel_.reset();
    if (!chat_ready_ || logout_ || teleporting_ || !std::isfinite(point[0]) || !std::isfinite(point[1])) return false;
    std::erase_if(parcel_requests_out_,[](const ParcelRequest& r){return r.kind==ParcelRequest::Kind::hover;});
    ParcelRequest request; request.kind=ParcelRequest::Kind::hover; request.point=point;
    parcel_requests_out_.push_back(request);
    return true;
}
std::shared_ptr<const ParcelDetails> Session::hovered_parcel()
{
    std::lock_guard lock(mutex_);
    return hovered_parcel_;
}
void Session::deselect_parcel()
{
    std::lock_guard lock(mutex_);
    selection_.reset(); selection_wanted_=false;
}
std::shared_ptr<const ParcelSelection> Session::selected_parcel()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && !teleporting_ ? selection_ : nullptr;
}
std::vector<std::shared_ptr<const ParcelOverlay>> Session::parcel_overlays()
{
    std::lock_guard lock(mutex_);
    std::vector<std::shared_ptr<const ParcelOverlay>> result;
    if (!chat_ready_ || logout_ || teleporting_) return result;
    for (const auto& [region,overlay]:parcel_overlays_) result.push_back(overlay);
    return result;
}
std::optional<BanLines> Session::ban_lines(std::uint64_t region)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !ban_lines_) return {};
    auto lines=*ban_lines_;
    if (const auto found=region_flags_.find(region);found!=region_flags_.end()) lines.no_flyover=(found->second & (1u<<27))!=0; // REGION_FLAGS_BLOCK_FLYOVER
    return lines;
}
bool Session::go_here(const Vec3& point)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !std::isfinite(point[0]) || !std::isfinite(point[1]) || !std::isfinite(point[2])) return false;
    ParcelRequest request; request.kind=ParcelRequest::Kind::go_here; request.point=point;
    parcel_requests_out_.push_back(request);
    return true;
}
bool Session::request_about_land(bool selected)
{
    std::lock_guard lock(mutex_);
    const auto parcel=about_land_parcel(selected);
    if (!parcel) return false;
    const auto local=parcel->local_id;
    const auto revision=about_land_.revision+1;
    about_land_=AboutLand{}; about_land_.revision=revision; about_land_parcel_=local; about_land_selected_=selected;
    std::erase_if(parcel_requests_out_,[](const ParcelRequest& r){return r.kind!=ParcelRequest::Kind::select && r.kind!=ParcelRequest::Kind::select_area && r.kind!=ParcelRequest::Kind::hover && r.kind!=ParcelRequest::Kind::go_here;});
    using Kind=ParcelRequest::Kind;
    parcel_requests_out_.push_back({Kind::dwell,local});
    parcel_requests_out_.push_back({Kind::covenant,local});
    parcel_requests_out_.push_back({Kind::access,local,access_allowed|access_banned|access_allow_experience|access_block_experience});
    parcel_requests_out_.push_back({Kind::owners,local});
    return true;
}
bool Session::parcel_action(ParcelAction action)
{
    if (gate_ && !gate_->parcel(action)) return false;
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || parcel_actions_out_.size()>=32) return false;
    if (action.kind==ParcelAction::Kind::select_objects) {parcel_highlight_wanted_=true;parcel_highlight_.objects.clear();++parcel_highlight_.revision;}
    // The simulator does not send a changed list back: About Land shows it as sent.
    if (action.kind==ParcelAction::Kind::access_list && action.local_id==about_land_parcel_) {
        auto& land=about_land_;
        auto& target=action.type&access_banned ? land.banned : action.type&access_allow_experience ? land.experiences_allowed :
                     action.type&access_block_experience ? land.experiences_blocked : land.allowed;
        target=action.entries;++land.revision;
    }
    parcel_actions_out_.push_back(std::move(action));
    return true;
}
bool Session::refresh_parcel_owners()
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !about_land_parcel_) return false;
    about_land_.owners.reset();++about_land_.revision;
    parcel_requests_out_.push_back({ParcelRequest::Kind::owners,about_land_parcel_});
    return true;
}
Session::ParcelHighlightState Session::parcel_highlight()
{
    std::lock_guard lock(mutex_);
    return parcel_highlight_;
}
void Session::clear_parcel_highlight()
{
    std::lock_guard lock(mutex_);
    parcel_highlight_wanted_=false;
    if (!parcel_highlight_.objects.empty()) {parcel_highlight_.objects.clear();++parcel_highlight_.revision;}
}
namespace {
std::span<const std::uint8_t> text_bytes(const std::string&);
std::string xml_text(std::string_view);
// A capability's address with `suffix` (a path and query) after it.
std::optional<HttpsUrl> endpoint_with(const HttpsUrl& endpoint,std::string_view suffix) {
    return parse_https_url(L"https://"+endpoint.host()+(endpoint.port()!=443 ? L":"+std::to_wstring(endpoint.port()) : std::wstring())+endpoint.path()+
                           std::wstring(suffix.begin(),suffix.end()));
}
std::string uri_escape(std::string_view text) {
    std::string out;
    for (const unsigned char c:text) {
        if (std::isalnum(c) || c=='-' || c=='_' || c=='.' || c=='~') out+=char(c);
        else out+=std::format("%{:02X}",unsigned(c));
    }
    return out;
}
// ll_sd_from_U32: four bytes, big-endian, as LLSD binary.
std::string llsd_u32(std::uint32_t value) {
    constexpr char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const std::uint8_t bytes[4]{std::uint8_t(value>>24),std::uint8_t(value>>16),std::uint8_t(value>>8),std::uint8_t(value)};
    std::string out="<binary encoding=\"base64\">";
    const std::uint32_t first=std::uint32_t(bytes[0])<<16|std::uint32_t(bytes[1])<<8|bytes[2];
    for (int shift:{18,12,6,0}) out+=digits[(first>>shift)&63];
    const std::uint32_t last=std::uint32_t(bytes[3])<<16;
    out+=digits[(last>>18)&63];out+=digits[(last>>12)&63];out+="==</binary>";
    return out;
}
std::string llsd_vec(const Vec3& v) {return std::format("<array><real>{}</real><real>{}</real><real>{}</real></array>",v[0],v[1],v[2]);}
// llsd::format_xml writes a whole document; a value inside another map is what lies between its <llsd> tags.
std::string llsd_inner_xml(const std::string& document) {
    const auto start=document.find("<llsd>"),end=document.rfind("</llsd>");
    if (start==document.npos || end==document.npos || end<start+6) return document;
    return document.substr(start+6,end-start-6);
}
// The experiences in a GetExperienceInfo or FindExperienceByName reply.
std::vector<std::pair<Uuid,std::string>> experience_keys(const HttpResult& reply) {
    std::vector<std::pair<Uuid,std::string>> out;
    const auto parsed=parse_llsd(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size()));
    const auto* map=parsed ? std::get_if<Value::Object>(&parsed->data) : nullptr;
    const auto keys=map ? map->find("experience_keys") : Value::Object::const_iterator{};
    const auto* list=map && keys!=map->end() ? std::get_if<Value::Array>(&keys->second.data) : nullptr;
    if (list) for (const auto& entry:*list) if (const auto* item=std::get_if<Value::Object>(&entry.data)) {
        const auto id=item->find("public_id"),name=item->find("name");
        const auto* id_text=id!=item->end() ? std::get_if<std::string>(&id->second.data) : nullptr;
        const auto* name_text=name!=item->end() ? std::get_if<std::string>(&name->second.data) : nullptr;
        if (const auto parsed_id=id_text ? parse_uuid(*id_text) : std::nullopt) out.emplace_back(*parsed_id,name_text ? *name_text : std::string());
    }
    return out;
}
}
bool Session::update_parcel(const ParcelDetails& d)
{
    {std::lock_guard lock(mutex_);if (!chat_ready_ || logout_ || teleporting_ || !parcel_properties_endpoint_) return false;parcel_update_error_.clear();}
    // The whole parcel, as the reference viewer's LLParcel::packMessage writes it; flags 1 asks for its properties back.
    std::string body="<llsd><map><key>flags</key>"+llsd_u32(1)+"<key>local_id</key><integer>"+std::to_string(d.local_id)+"</integer>";
    const auto text=[&](const char* key,const std::string& value){body+=std::string("<key>")+key+"</key><string>"+xml_text(value)+"</string>";};
    const auto number=[&](const char* key,std::int64_t value){body+=std::format("<key>{}</key><integer>{}</integer>",key,value);};
    const auto real=[&](const char* key,double value){body+=std::format("<key>{}</key><real>{}</real>",key,value);};
    const auto boolean=[&](const char* key,bool value){body+=std::string("<key>")+key+"</key><boolean>"+(value ? "true" : "false")+"</boolean>";};
    const auto uuid=[&](const char* key,const Uuid& value){body+=std::string("<key>")+key+"</key><uuid>"+inventory_uuid(value)+"</uuid>";};
    body+="<key>parcel_flags</key>"+llsd_u32(d.flags);
    number("sale_price",d.sale_price);text("name",d.name);text("description",d.description);text("music_url",d.music);text("media_url",d.media_url);
    text("media_desc",d.media_description);text("media_type",d.media_type.empty() ? std::string("none/none") : d.media_type);
    number("media_width",d.media_width);number("media_height",d.media_height);number("auto_scale",d.media_scale);number("media_loop",d.media_loop);
    text("media_current_url","");boolean("obscure_media",false);boolean("obscure_music",false);uuid("media_id",d.media_texture);
    number("media_allow_navigate",1);number("media_prevent_camera_zoom",0);real("media_url_timeout",0);
    uuid("group_id",d.group);number("pass_price",d.pass_price);real("pass_hours",d.pass_hours);number("category",d.category);
    uuid("auth_buyer_id",d.buyer);uuid("snapshot_id",d.snapshot);
    body+="<key>user_location</key>"+llsd_vec(d.landing_point)+"<key>user_look_at</key>"+llsd_vec(d.landing_look);
    number("landing_type",d.landing);boolean("see_avs",d.see_avatars);boolean("group_av_sounds",d.group_sounds);boolean("any_av_sounds",d.any_sounds);
    boolean("obscure_moap",d.obscure_moap);
    body+="</map></llsd>";
    return object_job([this,body=std::move(body)](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> endpoint;
        {std::lock_guard lock(mutex_);endpoint=parcel_properties_endpoint_;}
        if (!endpoint) return;
        const auto reply=https_post(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
        if (reply.error==HttpError::cancelled) return;
        std::lock_guard lock(mutex_);
        if (reply.error!=HttpError::none) parcel_update_error_=reply.error==HttpError::status ? "The parcel was not changed (HTTP "+std::to_string(reply.status)+")." : "The parcel could not be changed.";
    });
}
std::string Session::parcel_update_error()
{
    std::lock_guard lock(mutex_);
    return std::exchange(parcel_update_error_,{});
}
bool Session::can_change_parcel_environment()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && environment_endpoints_ && environment_endpoints_->extended;
}
bool Session::change_parcel_environment(ParcelEnvironmentChange change)
{
    if (change.local_id<0) return false;
    EnvironmentChange next;next.parcel=change.local_id;next.reset=change.reset;next.asset=change.day_asset;next.name=std::move(change.day_name);
    next.no_modify=change.no_modify;next.no_transfer=change.no_transfer;
    // About Land keeps its offset in (0, 24] h, so 0 here still means "leave it".
    if (change.day_length>0) next.day_length=change.day_length;
    if (change.day_offset>0) next.day_offset=change.day_offset;
    return queue_environment_change(std::move(next),true)!=0;
}
std::uint64_t Session::change_environment(EnvironmentChange change) {return queue_environment_change(std::move(change),false);}
// ExtEnvironment PUT (DELETE for a reset), as the old viewer's coroUpdateEnvironment sends it: ?parcelid=N for a parcel
// and trackno=T for one track; length, offset and (region only) altitudes only for the whole day; day_cycle inline or
// day_asset with its day_name; flags always. Then the region's and parcel's environment are asked for again.
std::uint64_t Session::queue_environment_change(EnvironmentChange change,bool about_land)
{
    if (change.track<-1 || change.track>4) return 0;
    if (change.parcel<0) change.parcel=-1;
    if (!change.reset && change.asset==Uuid{} && !change.day_cycle && !change.day_length && !change.day_offset && !(change.parcel<0 && change.altitudes)) return 0;
    // The jobs run one at a time, some seconds after they are queued when media or scripts are slow to answer. A change is
    // for the region (and the parcel there) the agent was in when it was made, never for one entered since.
    std::shared_ptr<const EnvironmentCapabilities> endpoints;std::uint64_t ticket=0;
    {
        std::lock_guard lock(mutex_);
        if (!chat_ready_ || logout_ || !environment_endpoints_ || !environment_endpoints_->extended) return 0;
        endpoints=environment_endpoints_;ticket=++environment_tickets_;
    }
    const bool queued=object_job([this,change=std::move(change),about_land,ticket,endpoints=std::move(endpoints)](std::stop_token stop) {
        bool moved=false;
        {std::lock_guard lock(mutex_);moved=logout_ || environment_endpoints_!=endpoints;}
        std::string query;
        if (change.parcel>=0) query="?parcelid="+std::to_string(change.parcel);
        if (change.track>=0) query+=(query.empty() ? "?trackno=" : "&trackno=")+std::to_string(change.track);
        const auto url=moved ? std::nullopt : endpoint_with(*endpoints->extended,query);
        std::string error;
        HttpResult reply;
        if (moved) error="You left the region before the change was sent.";
        else if (!url) error="This region does not take environment changes.";
        else if (change.reset) reply=https_delete(*url,stop,std::chrono::seconds(20));
        else {
            std::string environment;
            if (change.track<0) {
                if (change.day_length && *change.day_length>0) environment+=std::format("<key>day_length</key><integer>{}</integer>",*change.day_length);
                // An offset of 0 is sent too (the old viewer never sent it); a negative one as the same time of day after it.
                if (change.day_offset) environment+=std::format("<key>day_offset</key><integer>{}</integer>",*change.day_offset<0 ? *change.day_offset%86400+86400 : *change.day_offset);
                if (change.parcel<0 && change.altitudes) environment+="<key>track_altitudes</key>"+llsd_vec(*change.altitudes);
            }
            if (change.day_cycle) environment+="<key>day_cycle</key>"+llsd_inner_xml(llsd::format_xml(*change.day_cycle));
            else if (change.asset!=Uuid{}) {
                environment+="<key>day_asset</key><uuid>"+inventory_uuid(change.asset)+"</uuid>";
                if (!change.name.empty()) environment+="<key>day_name</key><string>"+xml_text(change.name)+"</string>";
            }
            // LLSettingsBase's FLAG_NOMOD and FLAG_NOTRANS.
            environment+=std::format("<key>flags</key><integer>{}</integer>",(change.no_modify ? 2 : 0)|(change.no_transfer ? 4 : 0));
            const auto body="<llsd><map><key>environment</key><map>"+environment+"</map></map></llsd>";
            reply=https_put(*url,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
        }
        if (url) {
            // The reply says success and, when it failed, why (message); a failed request's body may still say.
            std::optional<bool> success;std::string message;
            if (!reply.body.empty()) {
                const auto parsed=parse_llsd(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size()));
                if (const auto* map=parsed ? std::get_if<Value::Object>(&parsed->data) : nullptr) {
                    if (const auto found=map->find("success");found!=map->end()) if (const auto* value=std::get_if<bool>(&found->second.data)) success=*value;
                    if (const auto found=map->find("message");found!=map->end()) if (const auto* value=std::get_if<std::string>(&found->second.data)) message=*value;
                }
            }
            if (reply.error==HttpError::cancelled) error="The change was cancelled.";
            else if (reply.error!=HttpError::none)
                error=!message.empty() ? message : reply.error==HttpError::status ? "The region refused the change (HTTP "+std::to_string(reply.status)+")." : std::string("The change could not reach the region.");
            else if (success==false) error=message.empty() ? std::string("The region did not make the change.") : message;
        }
        if (error.empty()) {std::lock_guard lock(mutex_);if (environment_refresh_) environment_refresh_();}
        std::lock_guard lock(mutex_);
        if (about_land) {if (!error.empty()) parcel_update_error_="The parcel's environment was not changed: "+error;return;}
        environment_results_[ticket]=std::move(error);
        while (environment_results_.size()>64) environment_results_.erase(environment_results_.begin());
    });
    return queued ? ticket : 0;
}
std::optional<std::string> Session::environment_change_result(std::uint64_t ticket)
{
    std::lock_guard lock(mutex_);
    const auto found=environment_results_.find(ticket);
    if (found==environment_results_.end()) return std::nullopt;
    auto error=std::move(found->second);environment_results_.erase(found);return error;
}
bool Session::can_change_region_environment()
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || !environment_endpoints_ || !environment_endpoints_->extended || !region_rights_) return false;
    return region_rights_->manager || (session_agent_!=Uuid{} && region_rights_->owner==session_agent_);
}
std::int32_t Session::agent_parcel()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && !teleporting_ && parcel_music_ ? parcel_music_->parcel_id : -1;
}
bool Session::can_save_settings()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && update_settings_agent_endpoint_;
}
std::optional<std::string> Session::experience_name(const Uuid& id)
{
    if (id==Uuid{}) return {};
    {
        std::lock_guard lock(mutex_);
        if (const auto found=experience_names_.find(id);found!=experience_names_.end()) return found->second;
        if (!experience_info_endpoint_ || !experience_asked_.insert(id).second) return {};
    }
    object_job([this,id](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> endpoint;
        {std::lock_guard lock(mutex_);endpoint=experience_info_endpoint_;}
        const auto url=endpoint ? endpoint_with(*endpoint,"/id/?page_size=1&public_id="+inventory_uuid(id)) : std::nullopt;
        if (!url) return;
        const auto reply=https_get(*url,stop,std::chrono::seconds(20));
        std::lock_guard lock(mutex_);
        if (reply.error!=HttpError::none) {experience_asked_.erase(id);return;}
        for (auto& [key,name]:experience_keys(reply)) experience_names_[key]=std::move(name);
        if (!experience_names_.contains(id)) experience_names_[id]="(unknown experience)";
    });
    return {};
}
std::uint64_t Session::search_experiences(std::string text)
{
    std::uint64_t query=0;
    {
        std::lock_guard lock(mutex_);
        if (!chat_ready_ || logout_ || !find_experience_endpoint_) return 0;
        query=++experience_queries_;experience_search_=ExperienceSearch{};experience_search_.query=query;
    }
    if (!object_job([this,query,text=std::move(text)](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> endpoint;
        {std::lock_guard lock(mutex_);endpoint=find_experience_endpoint_;}
        const auto url=endpoint ? endpoint_with(*endpoint,"?page=1&page_size=30&query="+uri_escape(text)) : std::nullopt;
        const auto reply=url ? https_get(*url,stop,std::chrono::seconds(20)) : HttpResult{};
        std::lock_guard lock(mutex_);
        if (experience_search_.query!=query) return;
        experience_search_.done=true;
        if (!url || reply.error!=HttpError::none) {experience_search_.error="Search is unavailable right now";return;}
        experience_search_.results=experience_keys(reply);
        for (const auto& [id,name]:experience_search_.results) experience_names_[id]=name;
    })) return 0;
    return query;
}
Session::ExperienceSearch Session::experience_search()
{
    std::lock_guard lock(mutex_);
    return experience_search_;
}
bool Session::can_show_script_info()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && !teleporting_ && land_resources_endpoint_ && remote_parcel_endpoint_;
}
// As the reference viewer's script_limits floater: the parcel id, then LandResources for the two URLs to read.
std::uint64_t Session::request_script_info(const Uuid& region,const Vec3& point)
{
    std::uint64_t query=0;
    {
        std::lock_guard lock(mutex_);
        if (!chat_ready_ || logout_ || teleporting_ || !land_resources_endpoint_ || !remote_parcel_endpoint_ || region==Uuid{}) return 0;
        query=++script_info_queries_;script_info_=ScriptInfo{};script_info_.query=query;
    }
    if (!object_job([this,query,region,point](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> parcel_endpoint,resources_endpoint;
        {std::lock_guard lock(mutex_);parcel_endpoint=remote_parcel_endpoint_;resources_endpoint=land_resources_endpoint_;}
        const auto finish=[&](std::string error) {
            std::lock_guard lock(mutex_);
            if (script_info_.query==query && !script_info_.done) {script_info_.done=true;script_info_.error=std::move(error);}
        };
        const auto text=[](const HttpResult& r){return std::string_view(reinterpret_cast<const char*>(r.body.data()),r.body.size());};
        const auto field=[](const Value* v,std::string_view key)->const Value* {
            const auto* o=v?std::get_if<Value::Object>(&v->data):nullptr;if (!o) return nullptr;
            const auto found=o->find(key);return found==o->end()?nullptr:&found->second;
        };
        const auto number=[](const Value* v)->std::optional<std::int64_t> {
            if (!v) return {};
            if (const auto* i=std::get_if<std::int64_t>(&v->data)) return *i;
            if (const auto* d=std::get_if<double>(&v->data)) return std::int64_t(*d);
            if (const auto* s=std::get_if<std::string>(&v->data)) {std::int64_t n=0;if (std::from_chars(s->data(),s->data()+s->size(),n).ec==std::errc{}) return n;}
            return {};
        };
        const auto string=[](const Value* v){const auto* s=v?std::get_if<std::string>(&v->data):nullptr;return s?*s:std::string();};
        const auto array=[](const Value* v){return v?std::get_if<Value::Array>(&v->data):nullptr;};
        constexpr auto error="Error requesting information";
        if (!parcel_endpoint || !resources_endpoint) {finish(error);return;}
        const auto parcel_body=remote_parcel_request_body(region,point);
        const auto parcel_reply=https_post(*parcel_endpoint,text_bytes(parcel_body),HttpContent::llsd,stop,std::chrono::seconds(20));
        if (stop.stop_requested()) return;
        const auto parcel=parcel_reply.error==HttpError::none?read_remote_parcel_reply(text(parcel_reply)):std::nullopt;
        if (!parcel) {finish(error);return;}
        const auto resources_body="<llsd><map><key>parcel_id</key><uuid>"+inventory_uuid(*parcel)+"</uuid></map></llsd>";
        const auto resources_reply=https_post(*resources_endpoint,text_bytes(resources_body),HttpContent::llsd,stop,std::chrono::seconds(20));
        if (stop.stop_requested()) return;
        if (resources_reply.error==HttpError::status && (resources_reply.status==401 || resources_reply.status==403)) {finish("You do not have permission to examine this parcel");return;}
        const auto resources=resources_reply.error==HttpError::none?parse_llsd(text(resources_reply)):std::nullopt;
        if (!resources) {finish(error);return;}
        const auto summary_url=parse_https_url_utf8(string(field(&*resources,"ScriptResourceSummary")));
        const auto details_url=parse_https_url_utf8(string(field(&*resources,"ScriptResourceDetails")));
        if (!summary_url && !details_url) {finish(error);return;}
        if (summary_url) {
            const auto reply=https_get(*summary_url,stop,std::chrono::seconds(20));
            if (stop.stop_requested()) return;
            const auto parsed=reply.error==HttpError::none?parse_llsd(text(reply)):std::nullopt;
            const auto* summary=parsed?field(&*parsed,"summary"):nullptr;
            // Each list holds {type, amount} for "memory" and "urls".
            const auto amount=[&](const char* list,std::string_view type)->std::optional<std::int64_t> {
                if (const auto* entries=array(field(summary,list))) for (const auto& entry:*entries) if (string(field(&entry,"type"))==type) return number(field(&entry,"amount"));
                return {};
            };
            std::lock_guard lock(mutex_);
            if (script_info_.query!=query) return;
            script_info_.memory_used=amount("used","memory");script_info_.memory_max=amount("available","memory");
            script_info_.urls_used=amount("used","urls");script_info_.urls_max=amount("available","urls");
        }
        if (details_url) {
            const auto reply=https_get(*details_url,stop,std::chrono::seconds(20));
            if (stop.stop_requested()) return;
            const auto parsed=reply.error==HttpError::none?parse_llsd(text(reply)):std::nullopt;
            if (!parsed) {finish(error);return;}
            std::vector<ScriptObject> objects;
            if (const auto* parcels=array(field(&*parsed,"parcels"))) for (const auto& parcel_entry:*parcels) {
                const auto parcel_name=string(field(&parcel_entry,"name"));
                if (const auto* list=array(field(&parcel_entry,"objects"))) for (const auto& entry:*list) {
                    ScriptObject o;
                    o.id=parse_uuid(string(field(&entry,"id"))).value_or(Uuid{});o.owner=parse_uuid(string(field(&entry,"owner_id"))).value_or(Uuid{});
                    if (const auto* group=field(&entry,"is_group_owned")) if (const auto* on=std::get_if<bool>(&group->data)) o.group_owned=*on;
                    o.name=string(field(&entry,"name"));o.owner_name=string(field(&entry,"owner_name"));o.parcel=parcel_name;
                    const auto* used=field(&entry,"resources");
                    o.memory=number(field(used,"memory")).value_or(0);o.urls=number(field(used,"urls")).value_or(0);
                    if (const auto* at=array(field(&entry,"location"));at && at->size()==3) {
                        Vec3 position{};
                        for (int i=0;i<3;++i) {const auto& c=(*at)[i].data;position[i]=std::holds_alternative<double>(c)?float(std::get<double>(c)):std::holds_alternative<std::int64_t>(c)?float(std::get<std::int64_t>(c)):0.f;}
                        o.location=position;
                    }
                    objects.push_back(std::move(o));
                }
            }
            std::lock_guard lock(mutex_);
            if (script_info_.query!=query) return;
            script_info_.objects=std::make_shared<const std::vector<ScriptObject>>(std::move(objects));
        }
        finish({});
    })) return 0;
    return query;
}
std::uint64_t Session::request_land_impact(std::vector<Uuid> roots)
{
    std::uint64_t query=0;
    {
        std::lock_guard lock(mutex_);
        if (!chat_ready_ || logout_ || teleporting_ || !object_cost_endpoint_ || roots.empty()) return 0;
        query=++land_impact_queries_;
    }
    if (!object_job([this,query,roots=std::move(roots)](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> endpoint;
        {std::lock_guard lock(mutex_);if (query!=land_impact_queries_) return;endpoint=object_cost_endpoint_;} // a newer one asks instead
        std::optional<double> total;
        if (endpoint) {
            std::string body="<llsd><map><key>object_ids</key><array>";
            for (const auto& id:roots) body+="<uuid>"+inventory_uuid(id)+"</uuid>";
            body+="</array></map></llsd>";
            const auto reply=https_post(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
            if (stop.stop_requested()) return;
            const auto parsed=reply.error==HttpError::none?parse_llsd(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size())):std::nullopt;
            const auto cost=[&](const Uuid& id)->std::optional<double> {
                const auto* map=parsed?std::get_if<Value::Object>(&parsed->data):nullptr;if (!map) return {};
                const auto entry=map->find(inventory_uuid(id));if (entry==map->end()) return {};
                const auto* costs=std::get_if<Value::Object>(&entry->second.data);if (!costs) return {};
                const auto found=costs->find("linked_set_resource_cost");if (found==costs->end()) return {};
                if (const auto* d=std::get_if<double>(&found->second.data)) return std::isfinite(*d)?std::optional(*d):std::nullopt;
                if (const auto* i=std::get_if<std::int64_t>(&found->second.data)) return double(*i);
                return {};
            };
            double sum=0;bool every=true;
            for (const auto& id:roots) {if (const auto c=cost(id)) sum+=*c;else {every=false;break;}}
            if (every) total=sum;
        }
        std::lock_guard lock(mutex_);
        if (query>land_impact_.query) land_impact_={query,true,total};
    })) return 0;
    return query;
}
Session::LandImpact Session::land_impact()
{
    std::lock_guard lock(mutex_);
    return land_impact_;
}
bool Session::can_create_task_notecard()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && !teleporting_ && create_task_item_endpoint_;
}
std::uint64_t Session::create_task_notecard(const Uuid& object,std::string description)
{
    if (!may_change(object)) return 0;
    std::uint64_t query=0;
    std::shared_ptr<const HttpsUrl> endpoint;
    {
        std::lock_guard lock(mutex_);
        if (!chat_ready_ || logout_ || teleporting_ || !create_task_item_endpoint_) return 0;
        query=++task_item_queries_;endpoint=create_task_item_endpoint_;
    }
    if (!object_job([this,query,endpoint,body=create_task_notecard_body(object,"New Notecard",description)](std::stop_token stop) {
        const auto reply=https_post(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
        if (stop.stop_requested()) return;
        auto error=reply.error==HttpError::none ? read_task_item_created(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size())) :
                                                  std::string("The simulator did not make the notecard.");
        std::lock_guard lock(mutex_);
        if (query>task_item_made_.query) task_item_made_={query,true,std::move(error)};
    })) return 0;
    return query;
}
Session::TaskItemMade Session::task_item_made()
{
    std::lock_guard lock(mutex_);
    return task_item_made_;
}
Session::ScriptInfo Session::script_info()
{
    std::lock_guard lock(mutex_);
    return script_info_;
}
std::string Session::parcel_music_url()
{
    std::lock_guard lock(mutex_);
    return chat_ready_ && !logout_ && !teleporting_ && parcel_music_ ? parcel_music_->url : std::string{};
}
void Session::friendship_accepted(const Uuid& peer) {
    std::lock_guard lock(mutex_);
    if (logout_ || peer==Uuid{} || peer==session_agent_ ||
        std::any_of(friends_.entries.begin(),friends_.entries.end(),[&](const auto& entry){return entry.id==peer;})) return;
    friends_.entries.push_back({peer,1,1});
    friends_.available=true;
    ++friends_.revision;
    if (friend_presence_out_.size()<128) friend_presence_out_.push_back(peer);
}
bool Session::respond_notification(NotificationResponse response) {
    // Only the main thread answers scripts; the circuit declines offers of what is blocked through here too, and asks nothing.
    if (rlv_ && response.notification.kind==Notification::Kind::script_dialog && response.notification.channel==0) {
        // An answer on channel 0 is the agent speaking in local chat.
        const auto& buttons=response.notification.buttons;
        const std::string_view label=response.choice<0 || std::size_t(response.choice)>=buttons.size() ? std::string_view{} :
            buttons[response.choice]=="!!llTextBox!!" ? std::string_view(response.text) : std::string_view(buttons[response.choice]);
        const auto lines=rlv::said(*rlv_,0,label,ChatVolume::say);
        if (!label.empty() && (lines.size()!=1 || lines.front().channel!=0 || lines.front().text!=label)) return false;
    }
    if (rlv_ && response.notification.kind==Notification::Kind::script_question && rlv_->held(rlv::Behaviour::tploc))
        response.notification.questions&=~rlv::permission_teleport;
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || teleporting_ || notifications_out_.size()+notification_http_out_.size()>=32 || response.token==0) return false;
    const auto& n=response.notification;
    if(n.kind==Notification::Kind::experience_permission) {
        if(!experience_cap_ || n.experience==Uuid{} || response.choice<0 || response.choice>2)return false;
        notification_http_out_.push_back(std::move(response));return true;
    }
    if (response.block_experience && (n.kind!=Notification::Kind::script_question || n.experience==Uuid{})) return false;
    if ((n.kind==Notification::Kind::script_dialog || n.kind==Notification::Kind::script_question) && n.generation!=generation_) return false;
    if (n.kind==Notification::Kind::script_question && n.experience!=Uuid{} && response.block_experience) {
        if (!experience_cap_ || !notification_response({session_agent_,{},0},response,session_name_)) return false;
        response.accept=false; notification_http_out_.push_back(std::move(response)); return true;
    }
    if (n.kind==Notification::Kind::group_invitation && n.offline && n.transaction==Uuid{}) {
        if (n.group==Uuid{} || (response.accept?!notification_accept_cap_:!notification_decline_cap_)) return false;
        notification_http_out_.push_back(std::move(response)); return true;
    }
    if (n.kind==Notification::Kind::friendship && n.offline && (response.accept?friendship_accept_cap_:friendship_decline_cap_)) {
        if (n.sender==Uuid{}) return false;
        notification_http_out_.push_back(std::move(response)); return true;
    }
    if (!notification_response({session_agent_,{},0},response,session_name_)) return false;
    notifications_out_.push_back(std::move(response)); return true;
}
std::deque<std::pair<std::uint64_t,bool>> Session::poll_notification_responses() { std::lock_guard lock(mutex_); std::deque<std::pair<std::uint64_t,bool>> result; result.swap(notification_results_); return result; }
std::deque<MoneyTransaction> Session::poll_money_transactions() { std::lock_guard lock(mutex_); std::deque<MoneyTransaction> result; result.swap(money_transactions_); return result; }
std::deque<Notification> Session::poll_notifications() { std::lock_guard lock(mutex_); std::deque<Notification> result; result.swap(notifications_in_); return result; }
std::deque<DirectMessage> Session::poll_direct_messages() { std::lock_guard lock(mutex_); std::deque<DirectMessage> result; result.swap(dm_in_); return result; }
std::deque<GroupChatEvent> Session::poll_group_chat() { std::lock_guard lock(mutex_); std::deque<GroupChatEvent> result; result.swap(group_chat_in_); return result; }
bool Session::group_chat_muted(const GroupChatEvent& event)
{
    if (!muted_groups_.contains(event.session)) return false;
    // An invitation, or the reply to one accepted before the group was muted.
    if ((event.invited || event.whole) && group_chat_out_.size()<64) group_chat_out_.push_back({GroupChatCommand::Kind::leave,event.session,event.session});
    return true;
}
void Session::set_muted_groups(std::set<Uuid> groups)
{
    std::lock_guard lock(mutex_); muted_groups_=std::move(groups);
    std::erase_if(group_chat_http_,[&](const GroupChatRequest& request){return muted_groups_.contains(request.session);});
    std::erase_if(group_chat_in_,[&](const GroupChatEvent& event){return group_chat_muted(event);});
}
bool Session::start_group_chat(const Uuid& group)
{
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || group==Uuid{} || group_chat_out_.size()>=32) return false;
    group_chat_out_.push_back({GroupChatCommand::Kind::start_group,group,group}); changed_.notify_all(); return true;
}
std::optional<Uuid> Session::start_conference(std::vector<Uuid> people)
{
    std::lock_guard lock(mutex_);
    std::erase_if(people,[&](const Uuid& person){return person==Uuid{} || person==session_agent_;});
    if (!chat_ready_ || logout_ || people.empty() || people.size()>40 || group_chat_http_.size()>=32 || group_chat_out_.size()>=32) return {};
    Uuid id{}; std::random_device random; for (auto& byte:id) byte=std::uint8_t(random());
    // Regions without the capability take it as an instant message, as the reference viewer does.
    if (group_chat_endpoint_) group_chat_http_.push_back({GroupChatRequest::Kind::start_conference,id,std::move(people)});
    else {const auto first=people.front(); group_chat_out_.push_back({GroupChatCommand::Kind::start_conference,id,first,{},std::move(people)});}
    changed_.notify_all(); return id;
}
bool Session::say_group_chat(const Uuid& session,const Uuid& to,std::string message)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || session==Uuid{} || message.empty() || message.size()>1023 || message.find('\0')!=std::string::npos || group_chat_out_.size()>=32) return false;
    group_chat_out_.push_back({GroupChatCommand::Kind::say,session,to,std::move(message)}); return true;
}
bool Session::leave_group_chat(const Uuid& session,const Uuid& to)
{
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || session==Uuid{} || group_chat_out_.size()>=64) return false;
    std::erase_if(group_chat_in_,[&](const GroupChatEvent& event){return event.session==session;});
    group_chat_out_.push_back({GroupChatCommand::Kind::leave,session,to}); return true;
}
bool Session::request_group_chat(GroupChatRequest request)
{
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || request.session==Uuid{} || !group_chat_endpoint_ || group_chat_http_.size()>=32) return false;
    group_chat_http_.push_back(std::move(request)); changed_.notify_all(); return true;
}
void Session::group_chat_arrived(GroupChatEvent event)
{
    if (group_chat_muted(event)) return;
    if (event.kind==GroupChatEvent::Kind::message) {
        if (event.invited && event.from==session_agent_) return;
        const bool group=std::any_of(groups_.begin(),groups_.end(),[&](const auto& entry){return entry.id==event.session;});
        if (blocks_text(event.from)) {
            // Someone blocked who starts a conference: it is left at once, as the reference viewer does.
            if (event.invited && !group && group_chat_out_.size()<64) group_chat_out_.push_back({GroupChatCommand::Kind::leave,event.session,event.from});
            return;
        }
    }
    // An invitation is accepted as it comes: that is what makes the rest of the session reach the agent.
    if (event.invited && group_chat_http_.size()<64) group_chat_http_.push_back({GroupChatRequest::Kind::accept,event.session});
    if (event.kind==GroupChatEvent::Kind::history) std::erase_if(event.lines,[&](const auto& line){return blocks_text(line.from);});
    if (group_chat_in_.size()>=2048) group_chat_in_.pop_front();
    group_chat_in_.push_back(std::move(event)); changed_.notify_all();
}
bool Session::request_group_profile(const Uuid& group)
{
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || group==Uuid{} || groups_out_.size()>=128)return false;
    if(std::find(groups_out_.begin(),groups_out_.end(),group)==groups_out_.end())groups_out_.push_back(group);
    changed_.notify_all();return true;
}
bool Session::activate_group(const Uuid& group,bool restore)
{
    if(gate_ && !restore && !gate_->group())return false;
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || group_settings_out_.size()>=32)return false;
    if(group!=Uuid{} && std::none_of(groups_.begin(),groups_.end(),[&](const auto& g){return g.id==group;}))return false;
    GroupSetting setting;setting.kind=GroupSetting::Kind::activate;setting.group=group;group_settings_out_.push_back(setting);
    changed_.notify_all();return true;
}
bool Session::set_group_notices(const Uuid& group,bool accept_notices,bool list_in_profile)
{
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || group==Uuid{} || group_settings_out_.size()>=32)return false;
    const auto it=std::find_if(groups_.begin(),groups_.end(),[&](const auto& g){return g.id==group;});if(it==groups_.end())return false;
    it->accept_notices=accept_notices;it->list_in_profile=list_in_profile;
    GroupSetting setting;setting.kind=GroupSetting::Kind::notices;setting.group=group;setting.accept_notices=accept_notices;setting.list_in_profile=list_in_profile;
    group_settings_out_.push_back(setting);changed_.notify_all();return true;
}
bool Session::join_group(const Uuid& group)
{
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || group==Uuid{} || group_settings_out_.size()>=32)return false;
    if(std::any_of(groups_.begin(),groups_.end(),[&](const auto& g){return g.id==group;}))return false;
    GroupSetting setting;setting.kind=GroupSetting::Kind::join;setting.group=group;group_settings_out_.push_back(setting);
    changed_.notify_all();return true;
}
bool Session::leave_group(const Uuid& group)
{
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || group==Uuid{} || group_settings_out_.size()>=32)return false;
    if(std::none_of(groups_.begin(),groups_.end(),[&](const auto& g){return g.id==group;}))return false;
    GroupSetting setting;setting.kind=GroupSetting::Kind::leave;setting.group=group;group_settings_out_.push_back(setting);
    changed_.notify_all();return true;
}
std::optional<std::uint32_t> Session::group_limit() {std::lock_guard lock(mutex_);return group_limit_;}
std::optional<std::uint32_t> Session::texture_upload_price(std::uint64_t pixels) {std::lock_guard lock(mutex_);return pixels>1024*1024 ? large_texture_cost_ : texture_cost_;}
bool Session::group_request(GroupRequest request)
{
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || group_requests_out_.size()>=64)return false;
    if(request.kind==GroupRequest::Kind::notice ? request.id==Uuid{} : request.group==Uuid{})return false;
    if(request.kind==GroupRequest::Kind::send_notice)request.name=session_name_;
    group_requests_out_.push_back(std::move(request));changed_.notify_all();return true;
}
std::deque<GroupReply> Session::poll_group_replies() {std::lock_guard lock(mutex_);std::deque<GroupReply> result;result.swap(group_replies_in_);return result;}
Session::GroupMembers Session::group_members(const Uuid& group,std::stop_token stop)
{
    std::shared_ptr<const HttpsUrl> endpoint;std::stop_token session_stop;
    {std::lock_guard lock(mutex_);endpoint=group_members_endpoint_;session_stop=asset_stop_.get_token();}
    GroupMembers result;
    if(!endpoint){result.error="Members can't be listed in this region.";return result;}
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    const auto body="<llsd><map><key>group_id</key><uuid>"+inventory_uuid(group)+"</uuid></map></llsd>";
    // Large groups' lists run to megabytes: sent as an inventory request, which allows the larger reply.
    const auto reply=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::inventory,combined.get_token(),std::chrono::seconds(60));
    if(reply.error==HttpError::cancelled){result.error="cancelled";return result;}
    if(reply.error!=HttpError::none){result.error=reply.error==HttpError::status ? "The members did not load (HTTP "+std::to_string(reply.status)+")." : std::string("The members did not load.");return result;}
    auto members=read_group_members({reinterpret_cast<const char*>(reply.body.data()),reply.body.size()});
    if(!members){result.error="The member list could not be read.";return result;}
    result.members=std::move(*members);return result;
}
std::deque<GroupProfileImage> Session::poll_group_profiles() {std::lock_guard lock(mutex_);std::deque<GroupProfileImage> result;result.swap(groups_in_);return result;}
bool Session::request_avatar_profile(const Uuid& avatar)
{
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || avatar==Uuid{} || profiles_out_.size()>=128) return false;
    profiles_out_.push_back(avatar); changed_.notify_all(); return true;
}
std::deque<AvatarProfileImage> Session::poll_avatar_profiles() { std::lock_guard lock(mutex_); std::deque<AvatarProfileImage> result; result.swap(profiles_in_); return result; }
bool Session::request_avatar_pick(const Uuid& avatar,const Uuid& pick) {
    std::lock_guard lock(mutex_);if(!chat_ready_ || logout_ || avatar==Uuid{} || pick==Uuid{} || picks_out_.size()>=32)return false;
    picks_out_.emplace_back(avatar,pick);changed_.notify_all();return true;
}
std::deque<AvatarPick> Session::poll_avatar_picks() {std::lock_guard lock(mutex_);std::deque<AvatarPick> result;result.swap(picks_in_);return result;}
bool Session::request_landmark_info(const Uuid& asset)
{
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || asset==Uuid{} || landmark_info_out_.size()>=8) return false;
    if (std::find(landmark_info_out_.begin(),landmark_info_out_.end(),asset)==landmark_info_out_.end()) landmark_info_out_.push_back(asset);
    changed_.notify_all(); return true;
}
Uuid Session::place_key(std::string_view region,const Vec3& position) {
    // A name for the place that cannot be a landmark's asset id: 0xff marks it, the rest is a hash of region and whole metres.
    std::uint64_t a=1469598103934665603ull,b=1099511628211ull;
    const auto mix=[&](unsigned char c){a=(a^c)*1099511628211ull;b=(b+c)*6364136223846793005ull+1442695040888963407ull;};
    for (const char c:region)mix(static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(c))));
    for (const float v:position)for (int i=0;i<4;++i)mix(static_cast<unsigned char>(int(std::lround(v))>>(8*i)));
    Uuid key{};for (int i=0;i<8;++i){key[i]=std::uint8_t(a>>(8*i));key[8+i]=std::uint8_t(b>>(8*i));}
    key[0]=0xff;return key;
}
bool Session::request_place_info(const std::string& region,const Vec3& position)
{
    if (region.empty() || region.size()>64) return false;
    std::lock_guard lock(mutex_); if (!chat_ready_ || logout_ || place_pending_.size()>=8) return false;
    const auto key=place_key(region,position);
    if (std::any_of(place_pending_.begin(),place_pending_.end(),[&](const PlaceRequest& p){return p.key==key;})) return true;
    place_pending_.push_back({key,region,position,0});place_names_out_.push_back(region);
    changed_.notify_all(); return true;
}
std::deque<Session::LandmarkInfo> Session::poll_landmark_info() { std::lock_guard lock(mutex_); std::deque<LandmarkInfo> result; result.swap(landmark_info_in_); return result; }
std::shared_ptr<Inventory> Session::inventory() { std::lock_guard lock(mutex_); return inventory_; }
std::shared_ptr<AvatarNames> Session::avatar_names() { std::lock_guard lock(mutex_); return avatar_names_; }
Session::FriendsSnapshot Session::friends() { std::lock_guard lock(mutex_); return friends_; }
bool Session::blocks_text(const Uuid& source,std::string_view name) const
{
    if (source==Uuid{} && name.empty()) return false;
    return std::any_of(blocks_.entries.begin(),blocks_.entries.end(),[&](const BlockEntry& entry) {
        if (entry.flags&block_allow_text) return false;
        return entry.type==block_by_name ? !name.empty() && entry.name==name : source!=Uuid{} && entry.id==source;
    });
}
bool Session::blocks_notification(const Notification& n) const
{
    using Kind=Notification::Kind;
    if (n.kind==Kind::group_invitation || n.kind==Kind::group_notice) return false;
    // From an object: a dialog, permission request or web page names it by id; its inventory offer and message name its
    // owner, the message the object as well.
    const bool object=n.kind==Kind::script_dialog || n.kind==Kind::script_question || (n.kind==Kind::inventory_offer && n.dialog==9) ||
        (n.kind==Kind::information && (n.dialog==19 || n.dialog==194));
    return blocks_text(n.sender,object ? std::string_view(n.name) : std::string_view{}) || (n.kind==Kind::information && n.dialog==19 && blocks_text(n.transaction));
}
bool Session::blocked_notification(const Notification& n) { std::lock_guard lock(mutex_); return blocks_notification(n); }
bool Session::blocked_object(const Uuid& object,std::string_view name) { std::lock_guard lock(mutex_); return blocks_text(object,name); }
std::uint64_t Session::block_revision() { std::lock_guard lock(mutex_); return blocks_.revision; }
std::vector<Uuid> Session::blocked_avatars()
{
    std::lock_guard lock(mutex_); std::vector<Uuid> result;
    for (const auto& entry:blocks_.entries) if (entry.type==block_agent) result.push_back(entry.id);
    std::sort(result.begin(),result.end()); return result;
}
bool Session::block(const Uuid& person,std::string name,std::int32_t type)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || block_out_.size()>=64) return false;
    if (type==block_by_name ? person!=Uuid{} : (type!=block_agent && type!=block_object) || person==Uuid{} || person==session_agent_) return false;
    // The simulator keeps the account name ("first last"), as the reference viewer does.
    if (type==block_agent && avatar_names_) if (auto known=avatar_names_->get(person); known && !known->username.empty()) {
        name=known->username; std::replace(name.begin(),name.end(),'.',' ');
        if (name.ends_with(" resident")) name.resize(name.size()-9);
    }
    std::erase(name,'\0'); std::erase(name,'|'); std::erase(name,'\n');
    if (name.size()>254) name.resize(254);
    if (type==block_by_name && name.empty()) return false;
    BlockEdit edit{BlockEdit::Kind::add,BlockEntry{person,std::move(name),type,0}};
    std::erase_if(blocks_.entries,[&](const BlockEntry& entry){return same_block(entry,edit.entry);});
    blocks_.entries.push_back(edit.entry); ++blocks_.revision;
    if (!blocks_.loaded) block_early_.push_back(edit);
    block_out_.push_back(std::move(edit));
    // What they sent that is still waiting to be shown goes too.
    std::erase_if(dm_in_,[&](const DirectMessage& message){return blocks_text(message.peer);});
    std::erase_if(group_chat_in_,[&](const GroupChatEvent& event){return event.kind==GroupChatEvent::Kind::message && blocks_text(event.from);});
    std::erase_if(typing_in_,[&](const LocalChat& chat){return blocks_text(chat.source);});
    std::erase_if(script_commands_in_,[&](const LocalChat& chat){return blocks_text(chat.source,chat.name);});
    std::erase_if(notifications_in_,[&](const Notification& n){return blocks_notification(n);});
    return true;
}
bool Session::unblock(const Uuid& id,std::string_view name)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || block_out_.size()>=64) return false;
    const auto found=std::find_if(blocks_.entries.begin(),blocks_.entries.end(),[&](const BlockEntry& entry){return entry.id==id && (id!=Uuid{} || entry.name==name);});
    if (found==blocks_.entries.end()) return false;
    BlockEdit edit{BlockEdit::Kind::remove,*found};
    blocks_.entries.erase(found); ++blocks_.revision;
    if (!blocks_.loaded) block_early_.push_back(edit);
    block_out_.push_back(std::move(edit));
    return true;
}
bool Session::blocked(const Uuid& person)
{
    std::lock_guard lock(mutex_);
    return std::any_of(blocks_.entries.begin(),blocks_.entries.end(),[&](const BlockEntry& entry){return entry.id==person && entry.type!=block_by_name;});
}
Session::BlockList Session::block_list() { std::lock_guard lock(mutex_); return blocks_; }
std::vector<Uuid> Session::blocked_voices()
{
    std::lock_guard lock(mutex_); std::vector<Uuid> result;
    for (const auto& entry:blocks_.entries) if (entry.type==block_agent && !(entry.flags&block_allow_voice)) result.push_back(entry.id);
    return result;
}
bool Session::grant_friend_rights(const Uuid& peer,std::uint32_t rights)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || friend_rights_out_.size()>=64) return false;
    const auto entry=std::find_if(friends_.entries.begin(),friends_.entries.end(),[&](const auto& buddy){return buddy.id==peer;});
    if (entry==friends_.entries.end()) return false;
    rights&=7u;entry->rights_given=rights;++friends_.revision;
    std::erase_if(friend_rights_out_,[&](const auto& grant){return grant.first==peer;});
    friend_rights_out_.emplace_back(peer,std::int32_t(rights));
    return true;
}
bool Session::remove_friend(const Uuid& peer)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || unfriend_out_.size()>=64) return false;
    if (!std::erase_if(friends_.entries,[&](const auto& buddy){return buddy.id==peer;})) return false;
    ++friends_.revision;
    std::erase_if(friend_rights_out_,[&](const auto& grant){return grant.first==peer;});
    unfriend_out_.push_back(peer); changed_.notify_all();
    return true;
}
std::optional<Uuid> Session::search_avatars(std::string name)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || name.size()<3) return {};
    Uuid query{};std::random_device random;for (auto& byte:query) byte=std::uint8_t(random());
    avatar_search_={};avatar_search_.query=query;avatar_search_out_=std::pair{query,std::move(name)};
    return query;
}
Session::AvatarSearch Session::avatar_search() { std::lock_guard lock(mutex_); return avatar_search_; }
std::optional<Uuid> Session::search_directory(DirectoryQuery query)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_) return {};
    std::random_device random; for (auto& byte:query.id) byte=std::uint8_t(random());
    auto& search=directory_[std::size_t(query.kind)]; search={}; search.query=query.id; ++directory_revision_;
    std::erase_if(directory_out_,[&](const DirectoryQuery& queued){return queued.kind==query.kind;});
    directory_out_.push_back(std::move(query));
    return search.query;
}
Session::DirectorySearch Session::directory_search(DirectoryKind kind) { std::lock_guard lock(mutex_); return directory_[std::size_t(kind)]; }
std::uint64_t Session::directory_revision() { std::lock_guard lock(mutex_); return directory_revision_; }
void Session::directory_arrived(DirectoryReply reply)
{
    auto& search=directory_[std::size_t(reply.kind)];
    if (reply.query!=search.query || reply.query==Uuid{}) return;
    // A search's results come in several replies; each adds to them.
    for (auto& row:reply.results) if (search.results.size()<1024) search.results.push_back(std::move(row));
    search.status|=reply.status; search.replied=true; ++directory_revision_;
}
void Session::reset_directory()
{
    directory_out_.clear(); for (auto& search:directory_) search={}; ++directory_revision_;
    directory_details_out_.clear(); directory_details_in_.clear(); directory_parcels_.clear();
}
bool Session::request_directory_detail(DirectoryDetailRequest request)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || (request.kind==DirectoryDetailRequest::Kind::event ? request.event==0 : request.id==Uuid{})) return false;
    if (directory_details_out_.size()>=8) directory_details_out_.pop_front();
    if (request.kind==DirectoryDetailRequest::Kind::parcel) directory_parcels_.insert(request.id);
    directory_details_out_.push_back(request);
    return true;
}
std::deque<DirectoryDetail> Session::poll_directory_details() { std::lock_guard lock(mutex_); return std::exchange(directory_details_in_,{}); }
Session::ActiveGestures Session::active_gestures() { std::lock_guard lock(mutex_); return gestures_; }
bool Session::activate_gesture(const Uuid& item,const Uuid& asset)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || item==Uuid{} || asset==Uuid{} || gestures_on_out_.size()>=256) return false;
    std::erase(gestures_off_out_,item);
    std::erase_if(gestures_on_out_,[&](const auto& entry){return entry.first==item;});
    gestures_on_out_.emplace_back(item,asset);
    return true;
}
bool Session::deactivate_gestures(const std::vector<Uuid>& items)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || gestures_off_out_.size()+items.size()>1024) return false;
    for (const auto& item:items) {
        if (item==Uuid{}) continue;
        std::erase_if(gestures_on_out_,[&](const auto& entry){return entry.first==item;});
        if (std::find(gestures_off_out_.begin(),gestures_off_out_.end(),item)==gestures_off_out_.end()) gestures_off_out_.push_back(item);
    }
    return true;
}
bool Session::send_sound_trigger(const Uuid& sound,const Vec3& position)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || sound==Uuid{} || sounds_out_.size()>=16 ||
        std::any_of(position.begin(),position.end(),[](float v){return !std::isfinite(v) || std::abs(v)>4096.f;})) return false;
    sounds_out_.emplace_back(sound,position); return true;
}
std::string Session::poll_attachment_notice() { std::lock_guard lock(mutex_);std::string notice;notice.swap(attachment_notice_);return notice; }
bool Session::reorder_outfit(std::vector<std::string> outer_to_inner,std::vector<std::string> all_clothing) {
    std::lock_guard lock(mutex_);if(!circuit_active_ || !chat_ready_ || teleporting_ || logout_ || outfit_reorder_busy_ || outer_to_inner.empty() || outer_to_inner.size()>60 || all_clothing.size()>60)return false;
    std::set<std::string> seen;for(const auto& id:outer_to_inner)if(!parse_uuid(id) || !seen.insert(id).second)return false;
    std::set<std::string> expected;for(const auto& id:all_clothing)if(!parse_uuid(id) || !expected.insert(id).second)return false;
    if(!std::includes(expected.begin(),expected.end(),seen.begin(),seen.end()))return false;
    outfit_reorder_request_=std::pair{std::move(outer_to_inner),std::move(all_clothing)};outfit_reorder_result_.reset();outfit_reorder_busy_=true;changed_.notify_all();return true;
}
std::optional<bool> Session::poll_outfit_reorder() {std::lock_guard lock(mutex_);auto result=outfit_reorder_result_;outfit_reorder_result_.reset();return result;}
void Session::cancel_outfit_reorder() {std::lock_guard lock(mutex_);if(outfit_reorder_request_){outfit_reorder_request_.reset();outfit_reorder_busy_=false;}}
bool Session::attachment_action(AttachmentItem item,bool attach) {
    std::vector<AttachmentAction> actions; actions.push_back({std::move(item),attach});
    return attachment_actions(std::move(actions));
}
bool Session::attachment_actions(std::vector<AttachmentAction> actions) {
    std::lock_guard lock(mutex_);
    if (!circuit_active_ || !chat_ready_ || teleporting_ || logout_ || actions.size()>256 || attachments_out_.size()+actions.size()>256) return false;
    for (const auto& action:actions) {
        const auto& item=action.item;
        if (item.id==Uuid{} || item.owner!=session_agent_ || (action.attach && (item.name.size()>254 || item.description.size()>254 || item.name.find('\0')!=item.name.npos || item.description.find('\0')!=item.description.npos))) return false;
    }
    for (auto& action:actions) attachments_out_.push_back(std::move(action));
    changed_.notify_all(); return true;
}
void Session::cancel() {
    { std::lock_guard lock(mutex_); typing_in_.clear(); typing_out_.clear(); }
    if (worker_.joinable()) worker_.request_stop();
    { std::lock_guard lock(mutex_); chat_ready_=false; chat_out_.clear(); script_commands_in_.clear(); script_replies_out_.clear(); dm_out_.clear(); profiles_out_.clear(); groups_out_.clear(); group_settings_out_.clear(); group_requests_out_.clear(); group_replies_in_.clear(); group_members_endpoint_.reset(); clear_group_chat(); groups_in_.clear(); picks_out_.clear(); picks_in_.clear(); animations_out_.clear(); animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); attachments_out_.clear(); outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false; inventory_.reset(); avatar_names_.reset(); teleport_out_.reset(); asset_stop_.request_stop(); }
    changed_.notify_all();
}
HttpResult Session::mesh_range(const Uuid& id, std::uint64_t offset, std::size_t length, std::stop_token stop)
{ return asset_range(id,offset,length,stop,AssetKind::mesh); }
HttpResult Session::texture_range(const Uuid& id, std::uint64_t offset, std::size_t length, std::stop_token stop)
{ return asset_range(id,offset,length,stop,AssetKind::texture); }
std::optional<BakedTextureSource> Session::baked_source(const Uuid& avatar,const Uuid& image,avatar::BakeSlot slot) {
    std::lock_guard lock(mutex_);
    // A source is good for the login, not for the stay in one region: a teleport is a new generation, and a bake
    // asked for before one was refused after it for as long as it was tried again (2026-12-09).
    BakedTextureSource source{avatar,image,appearance_context_,slot,login_serial_};
    if(!appearance_endpoint_ || asset_stop_.stop_requested() || !source.valid()) return {};
    return source;
}
HttpResult Session::baked_texture_range(const BakedTextureSource& source,std::uint64_t offset,std::size_t length,std::stop_token stop) {
    std::optional<MeshEndpoint> url;std::stop_token session_stop;
    {
        std::lock_guard lock(mutex_);session_stop=asset_stop_.get_token();
        if(source.generation!=login_serial_ || source.context!=appearance_context_) {
            HttpResult result;result.error=HttpError::cancelled;return result;
        }
        if(appearance_endpoint_) url=baked_texture_url(*appearance_endpoint_,source);
    }
    if(stop.stop_requested() || session_stop.stop_requested()) {HttpResult result;result.error=HttpError::cancelled;return result;}
    if(!url) {HttpResult result;result.error=HttpError::capability_unavailable;return result;}
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    return texture_get_range(*url,offset,length,combined.get_token(),std::chrono::seconds(20));
}
HttpResult Session::material_get(const Uuid& id,std::stop_token stop)
{ return asset_range(id,0,2*1024*1024,stop,AssetKind::material); }
HttpResult Session::animation_get(const Uuid& id,std::stop_token stop)
{ return asset_range(id,0,8*1024*1024,stop,AssetKind::animation); }
HttpResult Session::gesture_get(const Uuid& id,std::stop_token stop)
{ return asset_range(id,0,1024*1024,stop,AssetKind::gesture); }
HttpResult Session::sound_get(const Uuid& id,std::stop_token stop)
{ return asset_range(id,0,4*1024*1024,stop,AssetKind::sound); }
HttpResult Session::settings_get(const Uuid& id,std::stop_token stop)
{ return asset_range(id,0,4*1024*1024,stop,AssetKind::settings); }
HttpResult Session::landmark_get(const Uuid& id,std::stop_token stop)
{ return asset_range(id,0,64*1024,stop,AssetKind::landmark); }
HttpResult Session::wearable_get(const Uuid& id,bool bodypart,std::stop_token stop)
{ return asset_range(id,0,64*1024,stop,bodypart?AssetKind::bodypart:AssetKind::clothing); }
bool Session::save_wearable(WearableSave save)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || wearable_save_busy_) return false;
    wearable_save_out_=std::move(save); wearable_save_result_.reset(); wearable_save_busy_=true; changed_.notify_all(); return true;
}
std::optional<WearableSaveResult> Session::poll_wearable_save()
{ std::lock_guard lock(mutex_); auto result=std::move(wearable_save_result_); wearable_save_result_.reset(); return result; }
bool Session::create_wearable(WearableCreate create)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || wearable_new_busy_) return false;
    wearable_new_out_=std::move(create); wearable_new_result_.reset(); wearable_new_busy_=true; changed_.notify_all(); return true;
}
std::optional<WearableSaveResult> Session::poll_wearable_create()
{ std::lock_guard lock(mutex_); auto result=std::move(wearable_new_result_); wearable_new_result_.reset(); return result; }
// UpdateCreateInventoryItem for the item a save is waiting on.
void Session::wearable_item_created(const InventoryUpdate& update)
{
    {
        std::lock_guard lock(mutex_);
        if (!wearable_create_pending_) return;
        for (const auto& item:update.items) if (item.callback==wearable_create_pending_ && item.type==5 && item.inventory_type==18) {
            wearable_created_=item.id; wearable_create_pending_=0; break;
        }
    }
    changed_.notify_all();
}
std::pair<std::uint64_t,std::vector<Session::VoiceRegion>> Session::voice_regions() {
    std::lock_guard lock(mutex_);
    std::vector<VoiceRegion> regions;regions.reserve(voice_regions_.size());
    for (const auto& [id,region]:voice_regions_) regions.push_back(region);
    return {voice_revision_,std::move(regions)};
}
bool Session::teleporting() { std::lock_guard lock(mutex_); return teleporting_; }
std::uint64_t Session::teleport_arrivals() { std::lock_guard lock(mutex_); return teleport_arrivals_; }
std::optional<std::string> Session::teleport_status() { std::lock_guard lock(mutex_); if (!teleporting_) return std::nullopt; return teleport_label_; }
Session::VoicePermission Session::voice_permission(std::uint64_t region) {
    std::lock_guard lock(mutex_);
    VoicePermission permission;
    if (const auto found=region_flags_.find(region);found!=region_flags_.end()) permission.region=(found->second&region_allow_voice)!=0;
    if (parcel_music_ && parcel_music_->flags) {
        permission.parcel=(*parcel_music_->flags&parcel_allow_voice)!=0;
        if (permission.parcel && !(*parcel_music_->flags&parcel_estate_voice)) permission.parcel_channel=parcel_music_->parcel_id;
    }
    return permission;
}
Session::RegionEnvironment Session::region_environment(bool with_parcel)
{
    std::lock_guard lock(mutex_);
    if (with_parcel && parcel_environment_) return {region_environment_revision_,parcel_environment_,"parcel"};
    return {region_environment_revision_,region_environment_,region_environment_source_};
}
HttpResult Session::legacy_material_post(std::span<const std::uint8_t> body,std::stop_token stop,std::uint64_t region) {
    std::shared_ptr<const HttpsUrl> endpoint; std::stop_token session_stop; bool inspected=false;
    { std::lock_guard lock(mutex_); endpoint=legacy_material_endpoint_; session_stop=asset_stop_.get_token();
      inspected=(legacy_material_capability_flags_.load()&4u)!=0;
      // Asked of the agent's region, a neighbour's material came back as not there, for good.
      if (region) {
          const auto found=legacy_material_regions_.find(region);
          endpoint=found==legacy_material_regions_.end() ? nullptr : found->second;
          inspected=found!=legacy_material_regions_.end();
      } }
    if (stop.stop_requested() || session_stop.stop_requested()) { HttpResult result; result.error=HttpError::cancelled; return result; }
    if (body.empty() || body.size()>1024*1024) { HttpResult result; result.error=HttpError::too_large; return result; }
    if (!endpoint) { HttpResult result; result.error=inspected ? HttpError::capability_unavailable : HttpError::not_ready; return result; }
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    return transport_(*endpoint,body,HttpContent::llsd,combined.get_token(),std::chrono::seconds(20));
}
bool Session::object_job(std::function<void(std::stop_token)> job) {
    std::lock_guard lock(object_job_mutex_);
    if (object_jobs_.size()>=64) return false;
    object_jobs_.push_back(std::move(job));
    if (!object_job_thread_.joinable())
        object_job_thread_=std::jthread([this](std::stop_token stop) {
            for (;;) {
                std::function<void(std::stop_token)> next;
                {
                    std::unique_lock lock(object_job_mutex_);
                    if (!object_job_changed_.wait(lock,stop,[&]{return !object_jobs_.empty();})) return;
                    next=std::move(object_jobs_.front()); object_jobs_.pop_front();
                }
                next(stop);
                if (stop.stop_requested()) return;
            }
        });
    object_job_changed_.notify_all();
    return true;
}
namespace {
std::span<const std::uint8_t> text_bytes(const std::string& text) {return {reinterpret_cast<const std::uint8_t*>(text.data()),text.size()};}
std::string xml_text(std::string_view text) {
    std::string out;
    for (const char c:text) { if (c=='&') out+="&amp;"; else if (c=='<') out+="&lt;"; else if (c=='>') out+="&gt;"; else out+=c; }
    return out;
}
// LLSD XML for what ObjectMedia sends back to it (media entries hold strings, integers, booleans and lists of strings).
void write_llsd(std::string& out,const Value& value) {
    std::visit([&](const auto& v) {
        using T=std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T,std::string>) out+="<string>"+xml_text(v)+"</string>";
        else if constexpr (std::is_same_v<T,std::int64_t>) out+="<integer>"+std::to_string(v)+"</integer>";
        else if constexpr (std::is_same_v<T,bool>) out+=v ? "<boolean>true</boolean>" : "<boolean>false</boolean>";
        else if constexpr (std::is_same_v<T,double>) out+="<real>"+std::to_string(v)+"</real>";
        else if constexpr (std::is_same_v<T,Value::Array>) {out+="<array>";for (const auto& item:v) write_llsd(out,item);out+="</array>";}
        else if constexpr (std::is_same_v<T,Value::Object>) {out+="<map>";for (const auto& [key,item]:v){out+="<key>"+xml_text(key)+"</key>";write_llsd(out,item);}out+="</map>";}
        else out+="<undef />";
    },value.data);
}
}
bool Session::put_legacy_materials(std::string body) {
    {
        std::lock_guard lock(mutex_);
        if (!legacy_material_endpoint_ || body.empty() || body.size()>1024*1024) return false;
    }
    return object_job([this,body=std::move(body)](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> endpoint;
        { std::lock_guard lock(mutex_); endpoint=legacy_material_endpoint_; }
        if (!endpoint) return;
        // A refusal shows as the face keeping its material: the Texture tab goes back to what the simulator has.
        https_put(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
        // The simulator takes about one a second (the reference viewer's default throttle).
        std::unique_lock lock(object_job_mutex_);
        object_job_changed_.wait_for(lock,stop,std::chrono::seconds(1),[]{return false;});
    });
}
bool Session::can_apply_pbr() {std::lock_guard lock(mutex_);return modify_material_endpoint_!=nullptr;}
bool Session::can_set_media() {std::lock_guard lock(mutex_);return object_media_endpoint_!=nullptr;}
bool Session::apply_pbr_materials(std::vector<PbrApply> faces) {
    if (gate_) std::erase_if(faces,[&](const PbrApply& face) {return !gate_->change(face.object);});
    if (faces.empty() || !can_apply_pbr()) return false;
    bool queued=true;
    for (std::size_t first=0;first<faces.size();first+=255) {
        // As the reference viewer's LLGLTFMaterialList::queueApply: an empty override list clears the face's overrides.
        std::string body="<llsd><array>";
        for (std::size_t i=first;i<std::min(faces.size(),first+255);++i)
            body+="<map><key>object_id</key><uuid>"+inventory_uuid(faces[i].object)+"</uuid><key>side</key><integer>"+std::to_string(faces[i].side)+
                  "</integer><key>asset_id</key><uuid>"+inventory_uuid(faces[i].asset)+"</uuid><key>gltf_json</key><string></string></map>";
        body+="</array></llsd>";
        queued=object_job([this,body=std::move(body)](std::stop_token stop) {
            std::shared_ptr<const HttpsUrl> endpoint;
            { std::lock_guard lock(mutex_); endpoint=modify_material_endpoint_; }
            if (endpoint) https_post(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
        }) && queued;
    }
    return queued;
}
void Session::read_object_media(const Uuid& object,std::stop_token stop) {
    std::shared_ptr<const HttpsUrl> endpoint;
    { std::lock_guard lock(mutex_); endpoint=object_media_endpoint_; }
    if (!endpoint) return;
    const auto body="<llsd><map><key>verb</key><string>GET</string><key>object_id</key><uuid>"+inventory_uuid(object)+"</uuid></map></llsd>";
    const auto reply=https_post(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
    if (reply.error!=HttpError::none) return;
    const auto parsed=parse_llsd(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size()));
    const auto* map=parsed ? std::get_if<Value::Object>(&parsed->data) : nullptr;
    const auto data=map ? map->find("object_media_data") : Value::Object::const_iterator{};
    const auto* faces=map && data!=map->end() ? std::get_if<Value::Array>(&data->second.data) : nullptr;
    ObjectMediaFaces media;
    if (faces) for (const auto& face:*faces) {
        const auto* entry=std::get_if<Value::Object>(&face.data);
        std::string home;bool play=false;
        if (entry) {
            if (const auto found=entry->find("home_url");found!=entry->end()) if (const auto* text=std::get_if<std::string>(&found->second.data)) home=*text;
            if (const auto found=entry->find("auto_play");found!=entry->end()) if (const auto* on=std::get_if<bool>(&found->second.data)) play=*on;
        }
        media.home.push_back(std::move(home));media.auto_play.push_back(play);
    }
    std::lock_guard lock(object_job_mutex_);
    object_media_[object]=std::move(media);
}
std::optional<Session::ObjectMediaFaces> Session::object_media(const Uuid& object) {
    {
        std::lock_guard lock(object_job_mutex_);
        if (const auto found=object_media_.find(object);found!=object_media_.end()) return found->second;
        if (object_media_.size()>=64) object_media_.clear();
        object_media_[object];
    }
    if (!can_set_media() || !object_job([this,object](std::stop_token stop){read_object_media(object,stop);})) {
        std::lock_guard lock(object_job_mutex_);object_media_.erase(object);
    }
    return std::nullopt;
}
bool Session::set_object_media(const Uuid& object,std::vector<std::uint32_t> faces,std::uint32_t face_count,std::string url,bool auto_play) {
    if (faces.empty() || url.empty() || url.size()>1024 || face_count>45 || !can_set_media() || !may_change(object)) return false;
    return object_job([this,object,faces=std::move(faces),face_count,url=std::move(url),auto_play](std::stop_token stop) {
        std::shared_ptr<const HttpsUrl> endpoint;
        { std::lock_guard lock(mutex_); endpoint=object_media_endpoint_; }
        if (!endpoint) return;
        // The object's media as it is, so the faces not listed keep theirs.
        const auto get="<llsd><map><key>verb</key><string>GET</string><key>object_id</key><uuid>"+inventory_uuid(object)+"</uuid></map></llsd>";
        const auto reply=https_post(*endpoint,text_bytes(get),HttpContent::llsd,stop,std::chrono::seconds(20));
        if (reply.error!=HttpError::none) return;
        auto parsed=parse_llsd(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size()));
        auto* map=parsed ? std::get_if<Value::Object>(&parsed->data) : nullptr;
        Value::Array* current=nullptr;
        if (map) if (const auto found=map->find("object_media_data");found!=map->end()) current=std::get_if<Value::Array>(&found->second.data);
        const auto count=std::max<std::size_t>({std::size_t(face_count),current ? current->size() : 0,std::size_t(*std::max_element(faces.begin(),faces.end()))+1});
        std::string body="<llsd><map><key>verb</key><string>UPDATE</string><key>object_id</key><uuid>"+inventory_uuid(object)+"</uuid><key>object_media_data</key><array>";
        const auto escaped=xml_text(url);
        for (std::size_t i=0;i<count;++i) {
            if (std::find(faces.begin(),faces.end(),std::uint32_t(i))==faces.end()) {
                if (current && i<current->size()) write_llsd(body,(*current)[i]); else body+="<undef />";
                continue;
            }
            // The reference viewer's LLMediaEntry defaults, with this URL and auto-play.
            body+="<map><key>alt_image_enable</key><boolean>false</boolean><key>auto_loop</key><boolean>false</boolean>"
                  "<key>auto_play</key><boolean>"+std::string(auto_play ? "true" : "false")+"</boolean><key>auto_scale</key><boolean>false</boolean>"
                  "<key>auto_zoom</key><boolean>false</boolean><key>controls</key><integer>0</integer><key>current_url</key><string>"+escaped+"</string>"
                  "<key>first_click_interact</key><boolean>false</boolean><key>height_pixels</key><integer>0</integer><key>home_url</key><string>"+escaped+"</string>"
                  "<key>perms_control</key><integer>7</integer><key>perms_interact</key><integer>7</integer><key>whitelist</key><array />"
                  "<key>whitelist_enable</key><boolean>false</boolean><key>width_pixels</key><integer>0</integer></map>";
        }
        body+="</array></map></llsd>";
        https_post(*endpoint,text_bytes(body),HttpContent::llsd,stop,std::chrono::seconds(20));
        read_object_media(object,stop);
    });
}
HttpResult Session::asset_range(const Uuid& id, std::uint64_t offset, std::size_t length, std::stop_token stop, AssetKind kind)
{
    std::optional<MeshEndpoint> url; std::stop_token session_stop; bool inspected = false;
    {
        std::lock_guard lock(mutex_);
        session_stop=asset_stop_.get_token();
        inspected=(mesh_capability_flags_.load() & (1u << 9)) != 0;
        const auto& endpoint=kind==AssetKind::mesh ? mesh_endpoint_ : texture_endpoint_;
        if (endpoint) url=kind==AssetKind::mesh ? mesh_url(*endpoint,id) :
                          kind==AssetKind::texture ? texture_url(*endpoint,id) :
                          kind==AssetKind::animation ? animation_url(*endpoint,id) :
                          kind==AssetKind::settings ? settings_url(*endpoint,id) :
                          kind==AssetKind::sound ? sound_url(*endpoint,id) :
                          kind==AssetKind::landmark ? landmark_url(*endpoint,id) :
                          kind==AssetKind::bodypart || kind==AssetKind::clothing ? wearable_url(*endpoint,id,kind==AssetKind::bodypart) :
                          kind==AssetKind::gesture ? gesture_url(*endpoint,id) : material_url(*endpoint,id);
    }
    if (stop.stop_requested() || session_stop.stop_requested()) { HttpResult result; result.error=HttpError::cancelled; return result; }
    if (!url) {
        HttpResult result;
        result.error=inspected ? HttpError::capability_unavailable : HttpError::not_ready;
        return result;
    }
    std::stop_source combined;
    std::stop_callback caller_stop(stop,[&] { combined.request_stop(); });
    std::stop_callback logout_stop(session_stop,[&] { combined.request_stop(); });
    if (kind==AssetKind::texture) return texture_get_range(*url,offset,length,combined.get_token(),std::chrono::seconds(20));
    if (kind==AssetKind::material || kind==AssetKind::settings) return session::material_get(*url,length,combined.get_token(),std::chrono::seconds(20));
    if (kind==AssetKind::animation || kind==AssetKind::sound || kind==AssetKind::gesture) return session::animation_get(*url,combined.get_token(),std::chrono::seconds(20));
    if (kind==AssetKind::landmark || kind==AssetKind::bodypart || kind==AssetKind::clothing) return session::material_get(*url,length,combined.get_token(),std::chrono::seconds(20));
    return mesh_get_range(*url,offset,length,combined.get_token(),std::chrono::seconds(20));
}
void Session::set_camera(const CameraView& camera)
{
    const auto valid = [](const Vec3& v, float maximum) {
        return std::all_of(v.begin(),v.end(),[=](float x) { return std::isfinite(x) && std::abs(x) <= maximum; });
    };
    if (!valid(camera.position,65536.f) || !valid(camera.at,1.001f) || !valid(camera.left,1.001f) || !valid(camera.up,1.001f)) return;
    std::lock_guard lock(mutex_); camera_ = camera;
}
bool Session::set_typing(bool typing)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || typing_out_.size()>=16) return false;
    typing_out_.push_back(typing);
    return true;
}
std::deque<LocalChat> Session::poll_typing()
{
    std::lock_guard lock(mutex_);
    std::deque<LocalChat> result; result.swap(typing_in_); return result;
}
bool Session::start_animation(const Uuid& animation)
{
    std::lock_guard lock(mutex_);
    if (!chat_ready_ || logout_ || teleporting_ || animation==Uuid{} || animations_start_out_.size()>=255) return false;
    std::erase(animations_out_,animation);
    if (std::find(animations_start_out_.begin(),animations_start_out_.end(),animation)==animations_start_out_.end()) animations_start_out_.push_back(animation);
    return true;
}
bool Session::finish_animation(const Uuid& animation)
{
    std::lock_guard lock(mutex_);
    // Stops wait out a teleport: the simulator keeps the agent's animations across it.
    if(!chat_ready_ || logout_ || animation==Uuid{} || animations_out_.size()>=255) return false;
    std::erase(animations_start_out_,animation);
    if(std::find(animations_out_.begin(),animations_out_.end(),animation)==animations_out_.end()) animations_out_.push_back(animation);
    return true;
}
bool Session::stop_animations()
{
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_) return false;
    animations_start_out_.clear();stop_all_out_=true;return true;
}
Session::ScriptControls Session::script_controls()
{
    std::lock_guard lock(mutex_);ScriptControls result;
    for(unsigned i=0;i<32;++i) {if(controls_taken_[i])result.taken|=1u<<i;if(controls_passed_[i])result.passed|=1u<<i;}
    return result;
}
bool Session::release_script_controls()
{
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_) return false;
    // The counts drop with the ScriptControlChange releases the simulator sends for what it frees.
    control_release_out_=true;return true;
}
std::deque<FollowCamChange> Session::poll_follow_cams() {std::lock_guard lock(mutex_);return std::exchange(follow_cams_in_,{});}
std::deque<SitResponse> Session::poll_sit_responses() {std::lock_guard lock(mutex_);return std::exchange(sit_responses_in_,{});}
void Session::set_agent_input(const AgentInput& input)
{
    const auto valid=[](const auto& values,float maximum) {
        return std::all_of(values.begin(),values.end(),[=](float x){return std::isfinite(x) && std::abs(x)<=maximum;});
    };
    const auto& c=input.camera;
    if(!valid(c.position,65536.f) || !valid(c.at,1.001f) || !valid(c.left,1.001f) || !valid(c.up,1.001f) ||
       !valid(input.body_rotation,1.001f) || (input.controls & ~(movement_controls|control_mouselook|control_ml_lbutton_down))) return;
    float length2=0;for(float v:input.body_rotation)length2+=v*v;
    if(std::abs(length2-1.f)>.001f)return;
    std::lock_guard lock(mutex_);input_=input;input_observed_=std::chrono::steady_clock::now();
}
std::optional<AgentInput> Session::agent_input(std::chrono::steady_clock::time_point now)
{
    std::lock_guard lock(mutex_);auto result=input_;
    if(result) {
        if(logout_ || teleporting_) {result->controls=0;result->running=false;}
        else if(now-input_observed_>=std::chrono::milliseconds(250)) {result->controls&=control_fly;result->running=false;}
    }
    return result;
}
bool Session::touch(const Touch& touch) {
    if(!session::valid(touch) || (gate_ && touch.phase!=Touch::Phase::end && !gate_->touch(touch)))return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || teleporting_ || logout_)return false;
    if(touch.phase==Touch::Phase::update && !touches_out_.empty() && touches_out_.back().phase==Touch::Phase::update && touches_out_.back().object==touch.object)
        touches_out_.back()=touch;
    else {
        if(touches_out_.size()>=64)return false;
        touches_out_.push_back(touch);
    }
    return true;
}
bool Session::request_properties(PropertyRequest request) {
    if(!request.region || request.roots.empty())return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || teleporting_ || logout_ || property_requests_out_.size()>=64)return false;
    property_requests_out_.push_back(std::move(request));changed_.notify_all();return true;
}
std::deque<ObjectProperties> Session::poll_properties() {
    std::lock_guard lock(mutex_);
    std::deque<ObjectProperties> replies;
    replies.swap(properties_in_);
    return replies;
}
bool Session::task_request(TaskRequest request) {
    if(gate_ && !gate_->task(request))return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || teleporting_ || logout_ || tasks_out_.size()>=64)return false;
    tasks_out_.push_back(std::move(request));changed_.notify_all();return true;
}
std::deque<TaskReply> Session::take_task_replies(const std::function<bool(const TaskReply&)>& wanted) {
    std::lock_guard lock(mutex_);std::deque<TaskReply> taken;
    for(auto it=tasks_in_.begin();it!=tasks_in_.end();)if(wanted(*it)){taken.push_back(std::move(*it));it=tasks_in_.erase(it);}else ++it;
    return taken;
}
std::deque<TaskReply> Session::poll_task_replies() {
    std::lock_guard lock(mutex_);
    std::deque<TaskReply> replies;replies.swap(tasks_in_);return replies;
}
ScriptSave Session::save_task_script(const Uuid& object,const Uuid& item,std::string_view text,bool running,std::string_view target,std::stop_token stop) {
    std::shared_ptr<const HttpsUrl> endpoint;std::stop_token session_stop;
    const bool agent_item=object==Uuid{};
    {std::lock_guard lock(mutex_);endpoint=agent_item ? update_agent_script_endpoint_ : update_script_endpoint_;session_stop=asset_stop_.get_token();}
    ScriptSave save;
    if(!endpoint){save.failure="This region does not offer script saving.";return save;}
    if(text.size()+1>1024*1024){save.failure="The script is too large to save.";return save;}
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    // A failed request's reply may still say why.
    const auto failed=[](const HttpResult& result) {
        if(result.error==HttpError::cancelled)return std::string("The save was cancelled.");
        if(!result.body.empty())if(auto reason=read_upload_start(body(result)).error;!reason.empty() && reason!="The simulator did not accept the script." &&
                                   reason!="The simulator's reply could not be read.")return reason;
        return result.error==HttpError::status ? "The simulator refused the save (HTTP "+std::to_string(result.status)+")." : std::string("The save could not reach the simulator.");
    };
    const auto request=agent_item ? update_script_agent_body(item,target) : update_script_task_body(object,item,running,target);
    const auto first=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(request.data()),request.size()},HttpContent::llsd,combined.get_token(),std::chrono::seconds(30));
    if(first.error!=HttpError::none){save.failure=failed(first);return save;}
    const auto start=read_upload_start(body(first));
    if(!start.error.empty()){save.failure=start.error;return save;}
    const auto uploader=parse_https_url_utf8(start.uploader);
    if(!uploader){save.failure="The simulator gave an upload address that cannot be used.";return save;}
    // The asset is the text with a closing NUL, as the reference viewer uploads it.
    std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);
    const auto second=transport_(*uploader,bytes,HttpContent::binary,combined.get_token(),std::chrono::seconds(60));
    if(second.error!=HttpError::none){save.failure=failed(second);return save;}
    return read_script_save(body(second));
}
ScriptSave Session::save_notecard(const Uuid& object,const Uuid& item,std::string_view asset,std::stop_token stop) {
    std::shared_ptr<const HttpsUrl> endpoint;std::stop_token session_stop;
    const bool agent_item=object==Uuid{};
    {std::lock_guard lock(mutex_);endpoint=agent_item ? update_notecard_agent_endpoint_ : update_notecard_task_endpoint_;session_stop=asset_stop_.get_token();}
    ScriptSave save;
    if(!endpoint){save.failure="This region does not offer notecard saving.";return save;}
    if(asset.size()+1>1024*1024){save.failure="The notecard is too large to save.";return save;}
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    const auto failed=[](const HttpResult& result) {
        if(result.error==HttpError::cancelled)return std::string("The save was cancelled.");
        if(!result.body.empty())if(auto reason=read_upload_start(body(result)).error;!reason.empty() && reason!="The simulator did not accept the script." &&
                                   reason!="The simulator's reply could not be read.")return reason;
        return result.error==HttpError::status ? "The simulator refused the save (HTTP "+std::to_string(result.status)+")." : std::string("The save could not reach the simulator.");
    };
    const auto request=update_notecard_body(object,item);
    const auto first=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(request.data()),request.size()},HttpContent::llsd,combined.get_token(),std::chrono::seconds(30));
    if(first.error!=HttpError::none){save.failure=failed(first);return save;}
    const auto start=read_upload_start(body(first));
    if(!start.error.empty()){save.failure=start.error;return save;}
    const auto uploader=parse_https_url_utf8(start.uploader);
    if(!uploader){save.failure="The simulator gave an upload address that cannot be used.";return save;}
    const std::vector<std::uint8_t> bytes(asset.begin(),asset.end());
    const auto second=transport_(*uploader,bytes,HttpContent::binary,combined.get_token(),std::chrono::seconds(60));
    if(second.error!=HttpError::none){save.failure=failed(second);return save;}
    return read_script_save(body(second));
}
ScriptSave Session::save_settings(const Uuid& object,const Uuid& item,std::string_view asset,std::stop_token stop) {
    std::shared_ptr<const HttpsUrl> endpoint;std::stop_token session_stop;std::shared_ptr<Inventory> inventory;
    const bool agent_item=object==Uuid{};
    // A prim's settings go to the task capability (the old viewer posted them to the agent's).
    {std::lock_guard lock(mutex_);endpoint=agent_item ? update_settings_agent_endpoint_ : update_settings_task_endpoint_;session_stop=asset_stop_.get_token();inventory=inventory_;}
    ScriptSave save;
    if(!endpoint){save.failure="This region does not offer saving environment settings.";return save;}
    // The bytes as the old viewer uploads them: notation with its header line, and a closing NUL.
    std::string text(asset);
    if(!text.empty() && text.back()=='\0')text.pop_back();
    if(text.starts_with('{'))text.insert(0,"<? llsd/notation ?>\n");
    if(text.empty()){save.failure="There is nothing to save.";return save;}
    if(text.size()+1>1024*1024){save.failure="The settings are too large to save.";return save;}
    std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    const auto failed=[](const HttpResult& result) {
        if(result.error==HttpError::cancelled)return std::string("The save was cancelled.");
        if(!result.body.empty())if(auto reason=read_upload_start(body(result)).error;!reason.empty() && reason!="The simulator did not accept the script." &&
                                   reason!="The simulator's reply could not be read.")return reason;
        return result.error==HttpError::status ? "The simulator refused the save (HTTP "+std::to_string(result.status)+")." : std::string("The save could not reach the simulator.");
    };
    const auto request=update_notecard_body(object,item); // the same {task_id, item_id} map
    // As the old viewer: an upload that fails is tried twice more, a second apart, each with a new uploader.
    for(int attempt=0;;++attempt) {
        save=ScriptSave{};
        const auto first=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(request.data()),request.size()},HttpContent::llsd,combined.get_token(),std::chrono::seconds(30));
        if(first.error!=HttpError::none){save.failure=failed(first);return save;}
        const auto start=read_upload_start(body(first));
        if(!start.error.empty()){save.failure=start.error=="The simulator did not accept the script." ? "The simulator did not accept the settings." : start.error;return save;}
        const auto uploader=parse_https_url_utf8(start.uploader);
        if(!uploader){save.failure="The simulator gave an upload address that cannot be used.";return save;}
        const auto second=transport_(*uploader,bytes,HttpContent::binary,combined.get_token(),std::chrono::seconds(60));
        if(second.error==HttpError::none)save=read_script_save(body(second));else save.failure=failed(second);
        if(save.saved || second.error==HttpError::cancelled || attempt>=2)break;
        std::mutex wait_mutex;std::condition_variable_any wait;std::unique_lock wait_lock(wait_mutex);
        static_cast<void>(wait.wait_for(wait_lock,combined.get_token(),std::chrono::seconds(1),[]{return false;}));
        if(combined.stop_requested()){save=ScriptSave{};save.failure="The save was cancelled.";return save;}
    }
    // The item's new asset shows once its folder is fetched again.
    if(save.saved && agent_item && inventory)inventory->refresh_item_folder(inventory_uuid(item));
    return save;
}
Session::NewFileResult Session::upload_new_file(std::string_view body,std::span<const std::uint8_t> bytes,bool send,std::optional<std::int32_t> price,std::stop_token stop) {
    std::shared_ptr<const HttpsUrl> endpoint;std::stop_token session_stop;
    {std::lock_guard lock(mutex_);endpoint=new_file_endpoint_;session_stop=asset_stop_.get_token();}
    NewFileResult result;
    if(!endpoint){result.error="This region does not take uploads.";return result;}
    std::stop_source combined;
    std::stop_callback caller(stop,[&]{combined.request_stop();});
    std::stop_callback logout(session_stop,[&]{combined.request_stop();});
    // The reply's map, kept alive in `holder` (a parsed value is not copied).
    const auto reply_map=[](const HttpResult& reply,std::optional<Value>& holder)->const Value::Object* {
        holder=parse_llsd(std::string_view(reinterpret_cast<const char*>(reply.body.data()),reply.body.size()));
        return holder ? std::get_if<Value::Object>(&holder->data) : nullptr;
    };
    const auto text_of=[](const Value::Object& map,std::string_view key)->std::string {
        const auto found=map.find(key);if(found==map.end())return {};
        if(const auto* s=std::get_if<std::string>(&found->second.data))return *s;
        return {};
    };
    const auto failure=[&](const HttpResult& reply,const char* fallback)->std::string {
        if(reply.error==HttpError::cancelled)return "The upload was cancelled.";
        std::optional<Value> holder;
        if(const auto* map=reply_map(reply,holder))if(const auto found=map->find("error");found!=map->end()) {
            if(const auto* inner=std::get_if<Value::Object>(&found->second.data))if(auto message=text_of(*inner,"message");!message.empty())return message;
            if(const auto* s=std::get_if<std::string>(&found->second.data))if(!s->empty())return *s;
        }
        return reply.error==HttpError::status ? std::string(fallback)+" (HTTP "+std::to_string(reply.status)+")." : std::string(fallback)+".";
    };
    const auto first=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,combined.get_token(),std::chrono::seconds(30));
    if(first.error!=HttpError::none){result.error=failure(first,"The upload was refused");return result;}
    std::optional<Value> start_holder,done_holder;
    const auto* start=reply_map(first,start_holder);
    if(!start){result.error="The simulator's reply could not be read.";return result;}
    if(const auto found=start->find("upload_price");found!=start->end()) {
        if(const auto* i=std::get_if<std::int64_t>(&found->second.data))result.price=std::int32_t(*i);
    }
    const auto uploader=parse_https_url_utf8(text_of(*start,"uploader"));
    if(text_of(*start,"state")!="upload" || !uploader){result.error=failure(first,"The upload was refused");return result;}
    if(!send){result.ok=true;return result;}
    // Never for more than was agreed to. Less is let through: the region is not told the size, so may name the ordinary
    // price for a large texture.
    if(price && result.price>*price){result.error="The upload now costs L$"+std::to_string(result.price)+".";return result;}
    const auto second=transport_(*uploader,bytes,HttpContent::binary,combined.get_token(),std::chrono::seconds(120));
    if(second.error!=HttpError::none){result.error=failure(second,"The upload failed");return result;}
    const auto* done=reply_map(second,done_holder);
    if(!done || text_of(*done,"state")!="complete"){result.error=done ? failure(second,"The upload was not completed") : "The simulator's reply could not be read.";return result;}
    const auto uuid=[&](std::string_view key)->Uuid {
        const auto found=done->find(key);if(found==done->end())return {};
        if(const auto* s=std::get_if<std::string>(&found->second.data))return parse_uuid(*s).value_or(Uuid{});
        return {};
    };
    result.item=uuid("new_inventory_item");result.asset=uuid("new_asset");result.ok=true;
    return result;
}
bool Session::edit_pick(PickEdit edit) {
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || logout_ || teleporting_ || edit.id==Uuid{} || pick_edits_out_.size()>=32)return false;
    pick_edits_out_.push_back(std::move(edit));changed_.notify_all();return true;
}
std::string Session::save_profile(const std::vector<ProfileField>& fields,std::stop_token stop) {
    std::shared_ptr<const HttpsUrl> endpoint;Uuid agent{};
    {std::lock_guard lock(mutex_);endpoint=profile_endpoint_;agent=session_agent_;}
    if(!endpoint || agent==Uuid{})return "Profiles can't be changed on this connection.";
    // The agent's own record: the capability's address with the agent's id after it.
    const auto url=parse_https_url(L"https://"+endpoint->host()+(endpoint->port()!=443 ? L":"+std::to_wstring(endpoint->port()) : std::wstring())+endpoint->path()+L"/"+
        [&]{const auto id=inventory_uuid(agent);return std::wstring(id.begin(),id.end());}());
    if(!url)return "Profiles can't be changed on this connection.";
    const auto escape=[](const std::string& text){std::string out;for(const char c:text){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else out+=c;}return out;};
    for(const auto& field:fields) {
        const auto body="<llsd><map><key>"+field.key+"</key>"+(field.image ? "<uuid>"+inventory_uuid(field.id)+"</uuid>" : "<string>"+escape(field.text)+"</string>")+"</map></llsd>";
        const auto reply=https_put(*url,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(20));
        if(reply.error==HttpError::cancelled)return "The save was cancelled.";
        if(reply.error!=HttpError::none)return reply.error==HttpError::status ? "The profile was not saved (HTTP "+std::to_string(reply.status)+")." : std::string("The profile could not be saved.");
    }
    return {};
}
std::deque<PhysicsProperties> Session::poll_physics() {
    std::lock_guard lock(mutex_);
    std::deque<PhysicsProperties> replies;
    replies.swap(physics_in_);
    return replies;
}
std::vector<AgentGroup> Session::groups() {
    std::lock_guard lock(mutex_);
    return groups_;
}
AgentData Session::agent_data() {
    std::lock_guard lock(mutex_);
    return agent_data_;
}
std::optional<std::string> Session::group_name(const Uuid& id) {
    if(id==Uuid{})return {};
    std::lock_guard lock(mutex_);
    for(const auto& group:groups_)if(group.id==id)return group.name;
    if(const auto found=group_names_.find(id);found!=group_names_.end())return found->second;
    const auto now=std::chrono::steady_clock::now();
    auto& asked=group_names_asked_[id];
    if((asked==std::chrono::steady_clock::time_point{} || now-asked>std::chrono::seconds(15)) && group_names_out_.size()<64) {
        asked=now;group_names_out_.push_back(id);
    }
    return {};
}
bool Session::edit_object(ObjectEdit edit) {
    if(!valid(edit) || (gate_ && !gate_->edit(edit)))return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || teleporting_ || logout_)return false;
    // A newer placement of the same object replaces one not yet sent.
    if(edit.kind==ObjectEdit::Kind::transform && !edits_out_.empty() && edits_out_.back().kind==ObjectEdit::Kind::transform &&
       edits_out_.back().object==edit.object && edits_out_.back().type==edit.type) {edits_out_.back()=edit;return true;}
    // Room for a move of every object Shift+click can select (one placement each).
    if(edits_out_.size()>=320)return false;
    edits_out_.push_back(std::move(edit));changed_.notify_all();return true;
}
bool Session::object_commerce(CommerceCommand command) {
    if(gate_ && !gate_->commerce(command))return false;
    std::lock_guard lock(mutex_);
    const bool avatar=command.kind==CommerceKind::pay_avatar;
    if(!chat_ready_ || teleporting_ || logout_ || commerce_out_.size()>=16 ||
       (!avatar && (!command.object.region || !command.object.local)) || command.object.id==Uuid{})return false;
    if(avatar && (command.amount<=0 || command.object.id==session_agent_ || command.name.size()>254))return false;
    if(command.kind==CommerceKind::buy) {
        if(!inventory_ || command.sale_type<1 || command.sale_type>3 || command.amount<0)return false;
        const auto root=parse_uuid(inventory_->root_id());
        const auto folder=command.sale_type==3 ? root : inventory_->folder_for_asset(6);
        command.folder=folder.value_or(root.value_or(Uuid{}));
        if(command.folder==Uuid{})return false;
    }
    if(command.kind==CommerceKind::pay && (command.amount<=0 || command.name.size()>254))return false;
    commerce_out_.push_back(std::move(command));
    return true;
}

std::deque<CommerceQuote> Session::poll_commerce() {
    std::lock_guard lock(mutex_);
    std::deque<CommerceQuote> replies;
    replies.swap(commerce_in_);
    return replies;
}

bool Session::request_seat(SeatCommand command) {
    if(gate_ && !gate_->seat(command))return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || teleporting_ || logout_ || (!command.ground && (!command.target.region ||
       !command.target.local || command.target.id==Uuid{})))return false;
    if(!command.ground) {
        seat_out_=command;seat_out_time_=std::chrono::steady_clock::now();
        return true;
    }
    ground_sit_seen_=false;ground_sitting_=!command.stand;
    ground_sit_grace_=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()+4000;
    seat_out_=command;seat_out_time_=std::chrono::steady_clock::now();
    return true;
}
bool Session::request_ground_seat(bool stand) {
    SeatCommand command;command.stand=stand;command.ground=true;return request_seat(command);
}
bool Session::click_touch(Touch touch) {
    touch.phase=Touch::Phase::begin;
    if(!session::valid(touch) || (gate_ && !gate_->touch(touch)))return false;
    std::lock_guard lock(mutex_);
    if(!chat_ready_ || teleporting_ || logout_ || touches_out_.size()>62)return false;
    touches_out_.push_back(touch);
    touch.phase=Touch::Phase::end;
    touches_out_.push_back(touch);
    return true;
}
std::chrono::steady_clock::time_point Session::last_packet() const
{
    return std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(last_packet_ticks_.load()));
}
std::vector<Event> Session::poll(std::size_t world_limit)
{
    if (hover_save_ && std::chrono::steady_clock::now()>=hover_save_->due) save_hover_height();
    std::lock_guard lock(mutex_);
    std::vector<Event> output;
    output.reserve(events_.size()+std::min(world_limit,world_events_.size()));
    // In the order queued, until the world limit is spent; control events never wait behind world events.
    while (!events_.empty() || (world_limit && !world_events_.empty())) {
        const bool world=world_limit && !world_events_.empty() && (events_.empty() || world_events_.front().first<events_.front().first);
        auto& queue=world ? world_events_ : events_;
        output.push_back(std::move(queue.front().second));queue.pop_front();
        if (world) --world_limit;
    }
    changed_.notify_all();
    return output;
}
bool Session::emit(Event event, std::stop_token stop)
{
    const bool world = event.world.has_value();
    if (world) {
        event.observed=std::chrono::steady_clock::now();
        event.time_us=std::chrono::duration_cast<std::chrono::microseconds>(event.observed-started_).count();
    }
    std::unique_lock evidence_lock(evidence_mutex_,std::defer_lock);
    if (!world) evidence_lock.lock();
    Event record;
    {
        std::unique_lock lock(mutex_);
        // The circuit thread calls this, and while it waits here it reads no packets and sends no acknowledgements:
        // held for long, the simulator's acknowledgements go stale in the socket and the circuit times out. So the
        // bound is a last resort against a runaway simulator, far above what a region sends; what paces the bulk
        // (cache hits) is world_room in the circuit's callbacks.
        constexpr std::size_t max_world = 32768, max_control = 16;
        if (world && stop.stop_possible()) {
            if (!changed_.wait(lock,stop,[&]{return world_events_.size()<max_world || event.generation!=generation_ || logout_.load();}) ||
                stop.stop_requested() || logout_) return false;
        }
        if (event.generation != generation_) return false;
        if (!world && !event.counters && !event.capability_update &&
            (event.state == State::offline || event.state == State::failed)) {
            asset_stop_.request_stop();
            mesh_endpoint_.reset();
            texture_endpoint_.reset();
            legacy_material_endpoint_.reset(); legacy_material_regions_.clear(); appearance_endpoint_.reset();
            chat_ready_=false; teleporting_=false; teleport_out_.reset();
        }
        if (world && world_events_.size() >= max_world) { ++dropped_; return false; }
        event.dropped_world = dropped_; event.appearance_service_flags=appearance_service_flags_;
        if (!world) {
            record.generation = event.generation; record.state = event.state; record.failure = event.failure;
            record.traffic = event.traffic; record.counters = event.counters; record.capability_update = event.capability_update;
            record.capability_ready = event.capability_ready; record.capability_polls_started = event.capability_polls_started;
            record.capability_polls_completed = event.capability_polls_completed; record.capability_events = event.capability_events;
            record.dropped_world = event.dropped_world; record.appearance_service_flags=event.appearance_service_flags;
            record.material_overrides=event.material_overrides; record.malformed_overrides=event.malformed_overrides;
            record.capability_poll_ms=event.capability_poll_ms; record.capability_http_error=event.capability_http_error;
            record.capability_http_status=event.capability_http_status; record.capability_native_error=event.capability_native_error;
            record.appearance_bootstrap=event.appearance_bootstrap;
            if (event.teleport_error) record.teleport_error=std::string{};
            record.disconnect_reason=event.disconnect_reason; record.failure_detail=event.failure_detail;
        }
        bool enqueue = true;
        if (!world && events_.size() >= max_control) {
            const auto terminal = [](const Event& queued) {
                return !queued.world && !queued.counters && !queued.capability_update &&
                       (queued.state == State::offline || queued.state == State::failed);
            };
            auto old = std::find_if(events_.begin(),events_.end(),[&](const auto& queued) { return !terminal(queued.second) && !queued.second.teleport_error; });
            if (old == events_.end() && terminal(event)) old = events_.begin();
            if (old != events_.end()) events_.erase(old);
            else enqueue = false;
        }
        if (enqueue) (world ? world_events_ : events_).emplace_back(++event_serial_,std::move(event));
    }
    // Counters come every second (about 3 MB an hour), so they stop at 64 MB; state changes are always written.
    constexpr std::size_t evidence_limit=64ull*1024*1024;
    const bool routine=record.counters || record.capability_update;
    if (!world && evidence_ && (!routine || evidence_bytes_ < evidence_limit)) {
        const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started_).count();
        std::ostringstream line;
        line << "{\"generation\":" << record.generation << ",\"elapsed_ms\":" << milliseconds
             << ",\"appearance_service_flags\":" << record.appearance_service_flags
             << ",\"appearance_stage\":" << unsigned(record.appearance_bootstrap.stage)
             << ",\"appearance_failure\":" << unsigned(record.appearance_bootstrap.failure)
             << ",\"appearance_http_error\":" << unsigned(record.appearance_bootstrap.error)
             << ",\"appearance_http_status\":" << record.appearance_bootstrap.status;
        line << ",\"outfit_attachment_status\":" << record.appearance_bootstrap.attachment_status
              << ",\"outfit_attachment_count\":" << record.appearance_bootstrap.attachment_count
              << ",\"outfit_attachment_normalized_types\":" << record.appearance_bootstrap.attachment_normalized_types
              << ",\"outfit_attachment_skipped\":" << record.appearance_bootstrap.attachment_skipped
              << ",\"outfit_attachment_site\":" << record.appearance_bootstrap.attachment_site
              << ",\"outfit_attachment_error\":" << unsigned(record.appearance_bootstrap.attachment_error)
              << ",\"outfit_attachment_http\":" << record.appearance_bootstrap.attachment_http
              << ",\"outfit_attempts\":" << record.appearance_bootstrap.attempts
              << ",\"attachment_requests\":" << record.traffic.attachment_requests
              << ",\"attachment_retried\":" << record.traffic.attachment_retried
              << ",\"attachment_missing\":" << record.traffic.attachment_missing
              << ",\"attachment_existing\":" << record.traffic.attachment_existing
              << ",\"attachment_unidentified\":" << record.traffic.attachment_unidentified
              << ",\"attachment_twins\":" << record.traffic.attachment_twins
              << ",\"attachment_detached\":" << record.traffic.attachment_detached;
        if (record.teleport_error) line << ",\"kind\":\"teleport_failed\"";
        else if (record.counters || record.capability_update) {
            line << (record.counters ? ",\"kind\":\"counters\",\"packets_in\":" : ",\"kind\":\"capability\",\"packets_in\":")
                 << record.traffic.packets_in << ",\"packets_out\":" << record.traffic.packets_out
                 << ",\"malformed\":" << record.traffic.malformed << ",\"retries\":" << record.traffic.retries
                 << ",\"entry_flags\":" << record.traffic.entry_flags
                 << ",\"region_packet_bytes\":" << record.traffic.region_packet_bytes << ",\"region_rejected_at\":" << record.traffic.region_rejected_at
                 << ",\"terrain_patches\":" << record.traffic.terrain_patches << ",\"object_messages_received\":" << record.traffic.object_messages
                 << ",\"removed_objects\":" << record.traffic.removed_objects << ",\"logout_replies\":" << record.traffic.logout_replies
                 << ",\"capability_ready\":" << (record.capability_ready ? "true" : "false")
                 << ",\"capability_polls_started\":" << record.capability_polls_started
                 << ",\"capability_polls_completed\":" << record.capability_polls_completed << ",\"capability_events\":" << record.capability_events
                 << ",\"udp_material_overrides\":" << record.traffic.material_overrides
                 << ",\"material_overrides\":" << record.material_overrides << ",\"malformed_overrides\":" << record.malformed_overrides
                 << ",\"avatar_appearances\":" << record.traffic.avatar_appearances
                 << ",\"avatar_animations\":" << record.traffic.avatar_animations
                 << ",\"dropped_world\":" << record.dropped_world
                 << ",\"object_cache_hits\":" << record.traffic.object_cache_hits << ",\"object_cache_misses\":" << record.traffic.object_cache_misses
                 << ",\"pending_misses\":" << record.traffic.pending_misses << ",\"known_objects\":" << record.traffic.known_objects
                 << ",\"protocol_site\":" << record.traffic.protocol_site;
            if (record.capability_update)
                line << ",\"capability_http_error\":" << record.capability_http_error << ",\"capability_http_status\":" << record.capability_http_status
                     << ",\"capability_native_error\":" << record.capability_native_error << ",\"capability_poll_ms\":" << record.capability_poll_ms;
        } else {
            line << ",\"kind\":\"state\",\"state\":\"" << state_name(record.state) << "\",\"failure\":\"" << failure_name(record.failure) << '"';
            if (record.disconnect_reason) {
                line << ",\"kick\":\"";
                for (const char c:*record.disconnect_reason) line << (c=='"' || c=='\\' || static_cast<unsigned char>(c)<0x20 ? ' ' : c);
                line << '"';
            }
            if (!record.failure_detail.empty()) {
                line << ",\"detail\":\"";
                for (const char c:record.failure_detail) line << (c=='"' || c=='\\' || static_cast<unsigned char>(c)<0x20 ? ' ' : c);
                line << '"';
            }
        }
        line << "}\n";
        const auto output = line.str();
        if (!routine || output.size() <= evidence_limit-evidence_bytes_) { evidence_ << output; evidence_.flush(); evidence_bytes_ += output.size(); }
        // The evidence file starts over at every launch; failures are also appended to disconnects.log, which is kept.
        if (!routine && !record.teleport_error && record.state==State::failed && !disconnect_log_.empty()) {
            // Kept to about 1 MB: past that the log so far becomes disconnects.previous.log.
            std::error_code ec;
            if (std::filesystem::file_size(disconnect_log_,ec)>(1u<<20) && !ec) std::filesystem::rename(disconnect_log_,std::filesystem::path(disconnect_log_).replace_extension(".previous.log"),ec);
            std::ofstream log(disconnect_log_,std::ios::binary | std::ios::app);
            const auto wall=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm local{}; localtime_s(&local,&wall);
            char stamp[32]; std::strftime(stamp,sizeof stamp,"%Y-%m-%d %H:%M:%S",&local);
            log << stamp << ' ' << output;
        }
    }
    return true;
}

void Session::run(std::stop_token stop, LoginInput input, std::uint64_t generation)
{
    auto state = [&](State value, Failure failure = Failure::none, std::string challenge = {}) {
        Event event; event.generation = generation; event.state = value; event.failure = failure; event.challenge = std::move(challenge); emit(std::move(event));
    };
    state(State::authenticating);
    if (input.first.empty() || input.first.size() > 64 || input.last.empty() || input.last.size() > 64 ||
        input.password.empty() || input.password.size() > 1024 || input.token.size() > 128) {
        state(State::failed,Failure::invalid_input); return;
    }
    if (!device_identifiers_(input)) { state(State::failed,Failure::invalid_input); return; }
    const auto account=input.first+" "+input.last;bool new_mfa_token=false;
    if (input.mfa_hash.empty() && mfa_load_) input.mfa_hash=mfa_load_(account);
    auto trusted = parse_https_url(login_url), current = parse_https_url(login_url);
    if (!trusted || !current) { state(State::failed,Failure::protocol); return; }
    std::string method = "login_to_simulator";
    unsigned redirects = 0, challenges = 0;
    std::optional<LoginReply> accepted;
    while (!stop.stop_requested()) {
        auto request = make_login_request(input,method);
        if (!request) { state(State::failed,Failure::invalid_input); return; }
        Wipe clear{*request};
        auto http = transport_(*current,bytes(*request),HttpContent::xmlrpc,stop,30s);
        if (stop.stop_requested()) break;
        if (http.error != HttpError::none) { state(State::failed,http_failure(http.error)); return; }
        auto response = parse_xmlrpc_response(body(http));
        if (!response) { state(State::failed,Failure::protocol); return; }
        auto reply = read_login_reply(*response);
        if (reply.mfa_hash) { wipe(input.mfa_hash); input.mfa_hash = std::move(*reply.mfa_hash); wipe(input.token); new_mfa_token=true; }
        if (reply.disposition == LoginDisposition::redirect) {
            if (++redirects > 3 || !reply.url || !same_authority(*trusted,*reply.url)) { state(State::failed,Failure::protocol); return; }
            current = std::move(reply.url); method = std::move(reply.next_method); continue;
        }
        if (reply.disposition == LoginDisposition::accepted) { accepted.emplace(std::move(reply)); break; }
        if (reply.disposition == LoginDisposition::rejected) { state(State::failed,Failure::rejected,std::move(reply.challenge)); return; }
        if (reply.disposition == LoginDisposition::invalid || ++challenges > 8) { state(State::failed,Failure::protocol); return; }
        const auto requested = reply.disposition == LoginDisposition::mfa ? State::mfa :
                               reply.disposition == LoginDisposition::tos ? State::tos : State::critical;
        {
            std::lock_guard lock(mutex_); awaiting_ = true; answered_ = false; accepted_ = false; wipe(answer_token_);
        }
        state(requested,Failure::none,std::move(reply.challenge));
        std::unique_lock lock(mutex_);
        if (!changed_.wait(lock,stop,[&] { return answered_; })) break;
        const bool answer = accepted_; awaiting_ = false;
        if (requested == State::mfa) { wipe(input.token); input.token = std::move(answer_token_); }
        else wipe(answer_token_);
        lock.unlock();
        if (!answer) { state(State::offline); return; }
        if (requested == State::tos) input.agree_to_tos = true;
        if (requested == State::critical) input.read_critical = true;
        state(State::authenticating);
    }
    if (!accepted || stop.stop_requested()) { state(State::offline); return; }
    if (new_mfa_token && mfa_save_) mfa_save_(account,input.mfa_hash);
    wipe(input.password); wipe(input.token); wipe(input.mfa_hash);
    PWSTR legacy_roaming=nullptr;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData,KF_FLAG_DONT_VERIFY,nullptr,&legacy_roaming))) {
        ao::import_legacy_collections(std::filesystem::path(legacy_roaming)/L"Prism",input.first,input.last,inventory_uuid(accepted->identity.agent));CoTaskMemFree(legacy_roaming);
    }
    auto inventory=std::make_shared<Inventory>(std::move(accepted->inventory),inventory_uuid(accepted->identity.agent),inventory_cache_path(accepted->identity.agent));
    auto names=std::make_shared<AvatarNames>();
    {
        std::lock_guard lock(mutex_);
        if (generation==generation_ && !asset_stop_.stop_requested()) {inventory_=inventory;avatar_names_=names;session_agent_=accepted->identity.agent;load_hover_height();friends_.available=accepted->friends_available;friends_.entries=accepted->friends;group_limit_=accepted->group_limit;texture_cost_=accepted->texture_cost;large_texture_cost_=accepted->large_texture_cost;++friends_.revision;
            gestures_.items=accepted->gestures;++gestures_.revision;}
        appearance_service_flags_=accepted->appearance_service_flags;
        if (generation==generation_ && accepted->appearance_service && !asset_stop_.stop_requested()) {
            appearance_context_=baked_context(*accepted->appearance_service).value_or(Uuid{});
            appearance_endpoint_=std::make_shared<MeshEndpoint>(std::move(*accepted->appearance_service));
        }
    }
    state(State::connecting);
    bool changing_region=false;
    bool arriving=false; // a teleport handed the agent over to a region not entered yet
    // Set once the login pass that restores the outfit's attachments has settled every item (AttachmentRestoreQueue).
    std::atomic_bool outfit_restored=false;
    // hover_ survives region handoff and is reset by start(), never shared across logins.
    for (;;) {
    CapabilityProgress cap_progress;
    AppearanceCapabilities appearance_caps;
    InventoryCapabilities inventory_caps;
    NotificationCapabilities notification_caps;
    std::optional<HttpsUrl> names_cap;
    std::optional<HttpsUrl> profile_cap;
    std::optional<HttpsUrl> parcel_cap;
    std::optional<HttpsUrl> terrain_cap;
    std::mutex appearance_result_mutex;
    AppearanceBootstrapResult appearance_result;
    std::optional<std::vector<AttachmentItem>> outfit_attachments;
    bool seed_ready=false; // Protected by mutex_, including the wake-up predicate.
    std::atomic_bool cap_failed = false, circuit_ready = false, online_sent = false, overflow = false;
    std::stop_source circuit_stop;
    std::mutex overrides_mutex;
    std::deque<material::OverrideUpdate> overrides;
    std::mutex teleport_mutex;
    std::optional<TeleportFinish> pending_finish, destination;
    std::optional<std::string> pending_failure;
    std::mutex simulator_mutex;
    std::deque<SimulatorNotice> simulator_notices;
    std::uint64_t primary_sim=0;
    std::map<std::uint64_t,ParcelMusicUpdate> simulator_parcels;
    // Region environment (doc/environment-settings.md, phase 3): fetched whenever the
    // primary simulator changes or its capabilities arrive. The newest request wins.
    std::mutex environment_mutex;
    std::condition_variable_any environment_changed;
    std::uint64_t environment_request=0;
    std::shared_ptr<const EnvironmentCapabilities> environment_caps;
    // The parcel layer (section 8): the agent's parcel, asked about when it changes or its ParcelEnvironmentVersion
    // does (section 12.2), and again with each region request. -1: none known yet. The key is what was last asked,
    // guarded by simulator_mutex.
    std::uint64_t parcel_environment_request=0;
    std::int32_t parcel_environment_wanted=-1;
    std::pair<std::int32_t,std::int32_t> parcel_environment_key{-1,0};
    {std::lock_guard lock(mutex_);region_environment_.reset();parcel_environment_.reset();region_environment_source_.clear();++region_environment_revision_;}
    const auto request_environment=[&](std::shared_ptr<const EnvironmentCapabilities> endpoints) {
        {std::lock_guard lock(environment_mutex);environment_caps=std::move(endpoints);++environment_request;}
        environment_changed.notify_all();
    };
    const auto request_parcel_environment=[&](std::int32_t parcel) {
        {std::lock_guard lock(environment_mutex);parcel_environment_wanted=parcel;++parcel_environment_request;}
        environment_changed.notify_all();
    };
    std::jthread environment_worker([&](std::stop_token thread_stop) {
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::uint64_t seen=0,parcel_seen=0;
        const auto set_parcel=[&](std::shared_ptr<const environment::RegionEnvironment> value) {
            std::lock_guard state(mutex_);
            if (generation!=generation_ || value==parcel_environment_) return;
            parcel_environment_=std::move(value);++region_environment_revision_;
        };
        while (!combined.stop_requested()) {
            std::unique_lock lock(environment_mutex);
            if (!environment_changed.wait(lock,combined.get_token(),[&]{return environment_request!=seen || parcel_environment_request!=parcel_seen;})) break;
            const bool region=environment_request!=seen;
            seen=environment_request;parcel_seen=parcel_environment_request;
            const auto endpoints=environment_caps;
            const auto parcel=parcel_environment_wanted;
            lock.unlock();
            if (parcel<0) set_parcel(nullptr);
            // Capabilities not known yet: the simulator's ready callback asks again.
            if (!endpoints) continue;
            try {
                if (region) {
                    auto result=fetch_region_environment(*endpoints,[this](const Uuid& id,std::stop_token s){return settings_get(id,s);},combined.get_token());
                    lock.lock();
                    if (environment_request!=seen || combined.stop_requested()) continue;
                    lock.unlock();
                    if (result.value) {
                        std::lock_guard state(mutex_);
                        if (generation==generation_) {region_environment_=std::move(result.value);region_environment_source_=std::move(result.source);++region_environment_revision_;}
                    }
                }
                if (parcel<0) continue;
                auto result=fetch_parcel_environment(*endpoints,parcel,combined.get_token());
                lock.lock();
                if (environment_request!=seen || parcel_environment_request!=parcel_seen || combined.stop_requested()) continue;
                lock.unlock();
                if (result.answered) set_parcel(std::move(result.value));
            } catch (...) { /* Keep the current environment if the optional query fails. */ }
        }
    });
    // A change this viewer made to the region's or parcel's environment asks for both again (queue_environment_change).
    {std::lock_guard lock(mutex_);environment_refresh_=[&]{{std::lock_guard guard(environment_mutex);++environment_request;}environment_changed.notify_all();};}
    struct ForgetRefresh { Session& session; ~ForgetRefresh() {std::lock_guard lock(session.mutex_);session.environment_refresh_=nullptr;} } forget_refresh{*this};
    struct Services {
        std::shared_ptr<const MeshEndpoint> mesh, texture;
        std::shared_ptr<const HttpsUrl> legacy;
        std::shared_ptr<const HttpsUrl> preferences;
        std::shared_ptr<const EnvironmentCapabilities> environment;
        std::shared_ptr<const HttpsUrl> update_script,update_agent_script,update_notecard_task,update_notecard_agent,modify_material,object_media;
        std::shared_ptr<const HttpsUrl> update_settings_task,update_settings_agent;
        std::shared_ptr<const HttpsUrl> parcel_properties,experience_info,find_experience,remote_parcel,land_resources,object_cost,create_task_item,simulator_features,script_definitions;
        std::shared_ptr<const VoiceCapabilities> voice;
        std::shared_ptr<const HttpsUrl> group_members,group_chat;
        std::uint32_t mesh_flags=0,legacy_flags=0;
        bool ready=false;
        std::deque<material::OverrideUpdate> overrides;
    };
    Services initial_services;
    std::shared_ptr<const HttpsUrl> active_preferences;
    struct NeighborCaps {
        std::uint64_t handle=0;
        std::string seed;
        std::shared_ptr<Services> services;
        std::shared_ptr<std::atomic_bool> finished;
        std::jthread thread;
    };
    std::atomic_bool initial_caps_alive=true;
    std::map<std::uint64_t,NeighborCaps> neighbor_caps;
    std::vector<NeighborCaps> retired_caps;
    // Voice regions by simulator: the initial region's handle is learnt from its first world update (guarded by simulator_mutex).
    std::optional<std::uint64_t> initial_voice_handle;
    // The same handle for the materials' region table, which is filled under mutex_ (0 until learnt).
    std::atomic_uint64_t initial_material_handle{0};
    const auto publish_voice=[&](std::uint64_t id,std::optional<std::uint64_t> handle,std::shared_ptr<const VoiceCapabilities> voice) {
        std::lock_guard lock(mutex_);
        if (!handle || !voice) {if (voice_regions_.erase(id)) ++voice_revision_;return;}
        auto& region=voice_regions_[id];
        if (region.handle==*handle && region.caps==voice) return;
        region={*handle,std::move(voice)};++voice_revision_;
    };
    const auto publish_services=[&](const Services& services) {
        if (!services.ready) return;
        std::lock_guard lock(mutex_);
        if (asset_stop_.stop_requested()) return;
        if (services.mesh) mesh_endpoint_=services.mesh;
        if (services.texture) texture_endpoint_=services.texture;
        if (services.legacy) legacy_material_endpoint_=services.legacy;
        mesh_capability_flags_=services.mesh_flags;
        legacy_material_capability_flags_=services.legacy_flags;
        group_members_endpoint_=services.group_members;group_chat_endpoint_=services.group_chat;
        update_script_endpoint_=services.update_script;update_agent_script_endpoint_=services.update_agent_script;update_notecard_task_endpoint_=services.update_notecard_task;update_notecard_agent_endpoint_=services.update_notecard_agent;
        update_settings_task_endpoint_=services.update_settings_task;update_settings_agent_endpoint_=services.update_settings_agent;
        modify_material_endpoint_=services.modify_material;object_media_endpoint_=services.object_media;
        parcel_properties_endpoint_=services.parcel_properties;experience_info_endpoint_=services.experience_info;find_experience_endpoint_=services.find_experience;
        remote_parcel_endpoint_=services.remote_parcel;land_resources_endpoint_=services.land_resources;object_cost_endpoint_=services.object_cost;create_task_item_endpoint_=services.create_task_item;
        simulator_features_endpoint_=services.simulator_features;script_definitions_endpoint_=services.script_definitions;
        environment_endpoints_=services.environment;
        ++asset_context_revision_;
        active_preferences=services.preferences;
        hover_capable_=bool(active_preferences);
        ++hover_revision_;
        changed_.notify_all();
    };
    // The event queues' recent messages, repeats folded together, for the failure record.
    struct QueueEntry { std::chrono::steady_clock::time_point first,last; std::string name; std::uint64_t source=0; unsigned count=0; };
    std::mutex queue_log_mutex; std::deque<QueueEntry> queue_log;
    const auto capability_message=[&](std::uint64_t source,std::string_view name,const Value& body) {
        {
            // ParcelProperties carries its sequence: a negative one is a land selection, hover or ban-line collision reply.
            std::string label(name.substr(0,64));
            if (name=="ParcelProperties") if (const auto* map=std::get_if<Value::Object>(&body.data)) if (const auto block=map->find("ParcelData");block!=map->end())
                if (const auto* list=std::get_if<Value::Array>(&block->second.data);list && list->size()==1) if (const auto* item=std::get_if<Value::Object>(&list->front().data))
                    if (const auto sequence=item->find("SequenceID");sequence!=item->end()) if (const auto* number=std::get_if<std::int64_t>(&sequence->second.data)) label+=" seq "+std::to_string(*number);
            const auto now=std::chrono::steady_clock::now();
            std::lock_guard lock(queue_log_mutex);
            if (!queue_log.empty() && queue_log.back().name==label && queue_log.back().source==source) {queue_log.back().last=now;++queue_log.back().count;}
            else {if (queue_log.size()>=64) queue_log.pop_front(); queue_log.push_back({now,now,std::move(label),source,1});}
        }
        if (auto notice=read_simulator_notice(name,body,accepted->identity)) {
            std::lock_guard lock(simulator_mutex);
            if (simulator_notices.size()>=256) {
                if (notice->kind!=SimulatorNotice::Kind::cross) return;
                simulator_notices.pop_front();
            }
            notice->source=source;
            simulator_notices.push_back(std::move(*notice));
            return;
        }
        std::lock_guard sim_lock(simulator_mutex);
        if (name=="ParcelObjectOwnersReply") {
            if (source!=primary_sim) return;
            if (auto owners=read_parcel_object_owners(body)) {
                std::lock_guard lock(mutex_);
                if (generation==generation_ && !logout_) {about_land_.owners=std::move(*owners);++about_land_.revision;}
            }
            return;
        }
        if (name=="ParcelProperties" && source==primary_sim) if (auto lines=read_ban_lines(body)) {
            std::lock_guard lock(mutex_);
            if (generation==generation_ && !logout_) {
                if (ban_lines_) lines->blocked=ban_lines_->blocked;
                lines->revision=++parcel_overlay_revision_;ban_lines_=std::move(*lines);
            }
            return;
        }
        if (name=="ParcelProperties" && source==primary_sim) if (auto hovered=read_parcel_selection(body,hovered_parcel_sequence)) {
            std::lock_guard lock(mutex_);
            if (generation==generation_ && !logout_) hovered_parcel_=std::move(hovered->parcel);
            return;
        }
        if (name=="ParcelProperties" && source==primary_sim) if (auto selection=read_parcel_selection(body)) {
            std::lock_guard lock(mutex_);
            // A late answer to the rectangle before a whole parcel was asked for, or the other way round, is not this selection.
            if (selection->whole.value_or(!selection_area_)==selection_area_.has_value()) return;
            selection->whole=!selection_area_;
            if (selection_area_) {selection->area=*selection_area_; selection->bitmap=area_bitmap(*selection_area_);}
            else selection->area=bitmap_area(selection->bitmap);
            if (generation==generation_ && !logout_ && selection_wanted_) {selection->revision=++selection_revision_;selection_=std::make_shared<const ParcelSelection>(std::move(*selection));}
            return;
        }
        if (name=="ParcelProperties") {
            if (auto parcel=read_parcel_music(body)) {
                if (const auto found=simulator_parcels.find(source);found!=simulator_parcels.end()) {
                    const auto previous=found->second.sequence;
                    if (parcel->sequence && (parcel->sequence<previous ||
                        (parcel->sequence==previous && parcel->parcel_id!=found->second.parcel_id))) return;
                    if (!parcel->sequence) parcel->sequence=previous;
                }
                simulator_parcels[source]=*parcel;
                if (source==primary_sim) {
                    // A new parcel underfoot, or its environment changed: ask for its own (section 12.2).
                    const std::pair key{parcel->parcel_id,parcel->details ? parcel->details->environment_version : -1};
                    if (key!=parcel_environment_key) {parcel_environment_key=key;request_parcel_environment(key.first);}
                    std::lock_guard lock(mutex_);
                    if (generation==generation_ && !logout_) parcel_music_=std::move(parcel);
                }
            }
            return;
        }
        if (source!=primary_sim) return;
        if (name=="ObjectPhysicsProperties") {
            auto physics=read_physics_properties(body);
            std::lock_guard lock(mutex_);
            if (generation==generation_ && !logout_) for (auto& item:physics) {
                if (physics_in_.size()>=512) physics_in_.pop_front();
                physics_in_.push_back(item);
            }
            return;
        }
        if (name=="ScriptRunningReply") {
            std::lock_guard lock(mutex_);
            if (generation==generation_ && !logout_) for (auto& running:read_script_running(body)) {
                if (tasks_in_.size()>=256) tasks_in_.pop_front();
                TaskReply reply;reply.kind=TaskReply::Kind::running;reply.object=running.object;reply.item=running.item;reply.ok=true;reply.running=running;
                tasks_in_.push_back(std::move(reply));
            }
            return;
        }
        if (name=="AgentGroupDataUpdate") {
            if (auto groups=read_agent_groups(body)) {
                std::lock_guard lock(mutex_);
                if (generation==generation_ && !logout_) groups_=std::move(*groups);
            }
            return;
        }
        if (name=="TeleportFinish") {
            if (auto finish=read_teleport_finish(body,accepted->identity.agent)) {
                std::lock_guard lock(teleport_mutex);
                if (!pending_finish) pending_finish=std::move(finish);
            }
            return;
        }
        if (name=="TeleportFailed") {
            if (auto reason=read_teleport_failed(body,accepted->identity.agent)) {
                std::lock_guard lock(teleport_mutex);
                pending_failure=std::move(reason);
            }
            return;
        }
        if (auto update=read_inventory_update_event(name,body,accepted->identity)) {inventory->observe_update(*update);wearable_item_created(*update);}
        if (name.starts_with("Dir")) if (auto reply=read_directory_reply_event(name,body,accepted->identity)) {
            std::lock_guard lock(mutex_);
            if (generation==generation_ && !logout_) directory_arrived(std::move(*reply));
            return;
        }
        if (name.starts_with("ChatterBox") || name=="ForceCloseChatterBoxSession") {
            if (auto event=read_group_chat_event(name,body)) {
                std::lock_guard lock(mutex_);
                if (generation==generation_ && !logout_) group_chat_arrived(std::move(*event));
            }
            return;
        }
        if (auto notification=read_notification_event(name,body,accepted->identity)) {
            std::lock_guard lock(mutex_);
            note_entry_refused(*notification);
            if (notification->membership_changed) {agent_data_wanted_=true;changed_.notify_all();}
            if (blocks_notification(*notification)) return;
            notification->generation=generation;
            if (notifications_in_.size()>=1024) notifications_in_.pop_front();
            notifications_in_.push_back(std::move(*notification));
        }
    };
    // Failures always give a reason. None means TeleportLocal: the agent arrived, within the region.
    auto teleport_result = [&](std::string reason) {
        bool quiet=false;
        { std::lock_guard lock(mutex_); quiet=teleport_limits_.quiet; if (reason.empty()) ++teleport_arrivals_; teleporting_=false; teleport_out_.reset(); input_.reset(); camera_.reset(); animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); tasks_out_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); }
        // A script's teleport that a restriction stops ends without a word to the person.
        if (!reason.empty() && !(quiet && reason==gate_refusal)) {
            Event event; event.generation=generation; event.state=State::online; event.teleport_error=std::move(reason); emit(std::move(event));
        }
    };
    auto enqueue_override = [&](material::OverrideUpdate update) {
        std::lock_guard lock(overrides_mutex);
        if (circuit_stop.stop_requested() || logout_.load()) return true;
        if (overrides.size()>=1280) { overflow=true; circuit_stop.request_stop(); return false; }
        overrides.push_back(std::move(update)); return true;
    };
    std::stop_callback propagate(stop,[&] { circuit_stop.request_stop(); });
    auto capability_event = [&] {
        Event event;
        {std::lock_guard lock(mutex_);event.asset_context_revision=asset_context_revision_;}
        { std::lock_guard lock(appearance_result_mutex); event.appearance_bootstrap=appearance_result; } event.generation = generation; event.capability_update = true; event.capability_ready = cap_progress.ready.load();
        event.capability_polls_started = cap_progress.polls_started.load(); event.capability_polls_completed = cap_progress.polls_completed.load();
        event.capability_events = cap_progress.events.load();
        event.capability_http_error=cap_progress.http_error.load(); event.capability_http_status=cap_progress.http_status.load();
        event.capability_native_error=cap_progress.native_error.load(); event.capability_poll_ms=cap_progress.poll_ms.load();
        event.material_overrides=cap_progress.material_overrides.load(); event.malformed_overrides=cap_progress.malformed_overrides.load(); emit(std::move(event));
    };
    auto try_online = [&] {
        bool expected = false;
        if (!logout_.load() && !circuit_stop.stop_requested() && circuit_ready.load() && cap_progress.ready.load() &&
            online_sent.compare_exchange_strong(expected,true)) state(State::online);
    };
    std::jthread caps([&,seed=std::move(*accepted->url)](std::stop_token cap_stop) mutable {
        try {
            auto mesh_cap = [&](MeshEndpoint endpoint) {
                std::lock_guard lock(mutex_);
                if (generation==generation_ && !asset_stop_.stop_requested()) {initial_services.mesh=std::make_shared<MeshEndpoint>(std::move(endpoint));mesh_endpoint_=initial_services.mesh;}
            };
            auto texture_cap = [&](MeshEndpoint endpoint) {
                std::lock_guard lock(mutex_);
                if (generation==generation_ && !asset_stop_.stop_requested()) {initial_services.texture=std::make_shared<MeshEndpoint>(std::move(endpoint));texture_endpoint_=initial_services.texture;}
            };
            auto legacy_cap = [&](HttpsUrl endpoint) {
                std::lock_guard lock(mutex_);
                if (generation==generation_ && !asset_stop_.stop_requested()) {initial_services.legacy=std::make_shared<HttpsUrl>(std::move(endpoint));legacy_material_endpoint_=initial_services.legacy;}
            };
            if (!run_capabilities(std::move(seed),cap_stop,cap_progress,[&] {
                { std::lock_guard lock(mutex_);
                  auto flags=cap_progress.mesh_flags.load();
                  if (mesh_endpoint_) flags |= 1u << 10;
                  if (asset_stop_.stop_requested()) flags |= 1u << 11;
                  mesh_capability_flags_ = flags;
                  auto legacy_flags=cap_progress.legacy_material_flags.load();
                  if (legacy_material_endpoint_) legacy_flags |= 8u;
                  legacy_material_capability_flags_=legacy_flags;
                  initial_services.mesh_flags=flags; initial_services.legacy_flags=legacy_flags;
                  if (const auto handle=initial_material_handle.load();handle && !asset_stop_.stop_requested()) legacy_material_regions_[handle]=initial_services.legacy;
                  initial_services.ready=true; seed_ready=true;++asset_context_revision_; }
                changed_.notify_all();
                {std::lock_guard lock(simulator_mutex);if (primary_sim==0) request_environment(initial_services.environment);}
                capability_event(); try_online();
            },transport_,mesh_cap,texture_cap,legacy_cap,enqueue_override,
                [&](AppearanceCapabilities endpoints) { appearance_caps=std::move(endpoints); },
                {},[&](HttpsUrl endpoint) {terrain_cap.emplace(std::move(endpoint));},
                [&](InventoryCapabilities endpoints) {
                    {std::lock_guard lock(mutex_);new_file_endpoint_.reset();
                     // A copy (an address is not copyable): rebuilt from its parts.
                     if(endpoints.upload)if(auto copy=parse_https_url(L"https://"+endpoints.upload->host()+(endpoints.upload->port()!=443 ? L":"+std::to_wstring(endpoints.upload->port()) : std::wstring())+endpoints.upload->path()))
                         new_file_endpoint_=std::make_shared<const HttpsUrl>(std::move(*copy));}
                    inventory_caps=std::move(endpoints);
                },
                [&](HttpsUrl endpoint) {names_cap.emplace(std::move(endpoint));},
                [&](HttpsUrl endpoint) {
                    {std::lock_guard lock(mutex_);profile_endpoint_.reset();
                     if(auto copy=parse_https_url(L"https://"+endpoint.host()+(endpoint.port()!=443 ? L":"+std::to_wstring(endpoint.port()) : std::wstring())+endpoint.path()))
                         profile_endpoint_=std::make_shared<const HttpsUrl>(std::move(*copy));}
                    profile_cap.emplace(std::move(endpoint));
                },
                [&](NotificationCapabilities endpoints) {
                    if(endpoints.group_members) {
                        std::lock_guard lock(mutex_);
                        initial_services.group_members=std::make_shared<const HttpsUrl>(std::move(*endpoints.group_members));
                        if(generation==generation_ && !asset_stop_.stop_requested())group_members_endpoint_=initial_services.group_members;
                    }
                    if(endpoints.group_chat) {
                        std::lock_guard lock(mutex_);
                        initial_services.group_chat=std::make_shared<const HttpsUrl>(std::move(*endpoints.group_chat));
                        if(generation==generation_ && !asset_stop_.stop_requested())group_chat_endpoint_=initial_services.group_chat;
                    }
                    notification_caps=std::move(endpoints);
                },
                [&](std::string_view name,const Value& body) {capability_message(0,name,body);},
                [&](EnvironmentCapabilities endpoints) {std::lock_guard lock(simulator_mutex);initial_services.environment=std::make_shared<const EnvironmentCapabilities>(std::move(endpoints));
                    std::lock_guard state(mutex_);if (generation==generation_ && primary_sim==0) environment_endpoints_=initial_services.environment;},
                [&](ScriptCapabilities endpoints) {
                    std::lock_guard lock(mutex_);
                    if (generation!=generation_ || asset_stop_.stop_requested()) return;
                    if (endpoints.task) initial_services.update_script=std::make_shared<const HttpsUrl>(std::move(*endpoints.task));
                    if (endpoints.agent) initial_services.update_agent_script=std::make_shared<const HttpsUrl>(std::move(*endpoints.agent));
                    update_script_endpoint_=initial_services.update_script;update_agent_script_endpoint_=initial_services.update_agent_script;
                    if (endpoints.notecard_task) initial_services.update_notecard_task=std::make_shared<const HttpsUrl>(std::move(*endpoints.notecard_task));
                    if (endpoints.notecard_agent) initial_services.update_notecard_agent=std::make_shared<const HttpsUrl>(std::move(*endpoints.notecard_agent));
                    update_notecard_task_endpoint_=initial_services.update_notecard_task;update_notecard_agent_endpoint_=initial_services.update_notecard_agent;
                    if (endpoints.settings_task) initial_services.update_settings_task=std::make_shared<const HttpsUrl>(std::move(*endpoints.settings_task));
                    if (endpoints.settings_agent) initial_services.update_settings_agent=std::make_shared<const HttpsUrl>(std::move(*endpoints.settings_agent));
                    update_settings_task_endpoint_=initial_services.update_settings_task;update_settings_agent_endpoint_=initial_services.update_settings_agent;
                    if (endpoints.modify_material) initial_services.modify_material=std::make_shared<const HttpsUrl>(std::move(*endpoints.modify_material));
                    if (endpoints.object_media) initial_services.object_media=std::make_shared<const HttpsUrl>(std::move(*endpoints.object_media));
                    modify_material_endpoint_=initial_services.modify_material;object_media_endpoint_=initial_services.object_media;
                    if (endpoints.parcel_properties) initial_services.parcel_properties=std::make_shared<const HttpsUrl>(std::move(*endpoints.parcel_properties));
                    if (endpoints.experience_info) initial_services.experience_info=std::make_shared<const HttpsUrl>(std::move(*endpoints.experience_info));
                    if (endpoints.find_experience) initial_services.find_experience=std::make_shared<const HttpsUrl>(std::move(*endpoints.find_experience));
                    parcel_properties_endpoint_=initial_services.parcel_properties;experience_info_endpoint_=initial_services.experience_info;find_experience_endpoint_=initial_services.find_experience;
                    if (endpoints.remote_parcel) initial_services.remote_parcel=std::make_shared<const HttpsUrl>(std::move(*endpoints.remote_parcel));
                    if (endpoints.land_resources) initial_services.land_resources=std::make_shared<const HttpsUrl>(std::move(*endpoints.land_resources));
                    if (endpoints.object_cost) initial_services.object_cost=std::make_shared<const HttpsUrl>(std::move(*endpoints.object_cost));
                    if (endpoints.create_task_item) initial_services.create_task_item=std::make_shared<const HttpsUrl>(std::move(*endpoints.create_task_item));
                    remote_parcel_endpoint_=initial_services.remote_parcel;land_resources_endpoint_=initial_services.land_resources;object_cost_endpoint_=initial_services.object_cost;create_task_item_endpoint_=initial_services.create_task_item;
                    if (endpoints.simulator_features) initial_services.simulator_features=std::make_shared<const HttpsUrl>(std::move(*endpoints.simulator_features));
                    if (endpoints.script_definitions) initial_services.script_definitions=std::make_shared<const HttpsUrl>(std::move(*endpoints.script_definitions));
                    simulator_features_endpoint_=initial_services.simulator_features;script_definitions_endpoint_=initial_services.script_definitions;
                },
                [&](HttpsUrl endpoint) {parcel_cap.emplace(std::move(endpoint));},
                [&](VoiceCapabilities endpoints) {
                    std::shared_ptr<const VoiceCapabilities> voice;std::optional<std::uint64_t> handle;
                    {std::lock_guard lock(simulator_mutex);initial_services.voice=std::make_shared<const VoiceCapabilities>(std::move(endpoints));voice=initial_services.voice;handle=initial_voice_handle;}
                    publish_voice(0,handle,voice);
                })
                && !cap_stop.stop_requested()) {
                std::lock_guard lock(simulator_mutex);
                if (primary_sim==0) {cap_failed=true;circuit_stop.request_stop();}
            }
        } catch (...) {
            std::lock_guard lock(simulator_mutex);
            if (primary_sim==0) {cap_failed=true;circuit_stop.request_stop();}
        }
        initial_caps_alive=false;
    });
    // Negotiate material support before the simulator starts its object stream.
    std::stop_callback cancel_caps(circuit_stop.get_token(),[&]{caps.request_stop();});
    {
        std::unique_lock lock(mutex_);
        changed_.wait(lock,circuit_stop.get_token(),[&]{return seed_ready || logout_.load();});
    }
    if (circuit_stop.stop_requested() || logout_.load()) {
        caps.request_stop(); caps.join();
        capability_event();
        if (changing_region && cap_failed && !stop.stop_requested() && !logout_)
            teleport_result("Could not connect to the destination region's services.");
        state(cap_failed ? State::failed : State::offline,cap_failed ? Failure::capability : Failure::none);
        return;
    }
    std::stop_token appearance_session_stop;
    { std::lock_guard lock(mutex_); appearance_session_stop=asset_stop_.get_token(); }
    std::optional<HttpsUrl> outfit_cap;
    if (inventory_caps.personal_v3) {
        const auto& base=*inventory_caps.personal_v3;
        outfit_cap=parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+base.path());
    }
    std::optional<HttpsUrl> wearable_cap;
    if (inventory_caps.personal_v3) {
        const auto& base=*inventory_caps.personal_v3;
        wearable_cap=parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+base.path());
    }
    std::optional<HttpsUrl> appearance_update;
    if (appearance_caps.update) {const auto& base=*appearance_caps.update;appearance_update=parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+base.path());}
    { std::lock_guard lock(mutex_); notification_accept_cap_=notification_caps.accept_group.has_value(); notification_decline_cap_=notification_caps.decline_group.has_value();friendship_accept_cap_=notification_caps.accept_friend.has_value();friendship_decline_cap_=notification_caps.decline_friend.has_value();experience_cap_=notification_caps.experience.has_value(); }
    std::jthread notification_worker([&,endpoints=std::move(notification_caps)](std::stop_token thread_stop) {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        struct Guard {HRESULT value;~Guard(){if(SUCCEEDED(value))CoUninitialize();}} guard{com};
        while (!thread_stop.stop_requested() && !circuit_stop.stop_requested()) {
            std::optional<NotificationResponse> response;
            { std::unique_lock lock(mutex_); changed_.wait_for(lock,thread_stop,std::chrono::milliseconds(100),[&]{return !notification_http_out_.empty();});
              if (!notification_http_out_.empty()) {response=std::move(notification_http_out_.front()); notification_http_out_.pop_front();} }
            if (!response) continue;
            if (response->block_experience || response->notification.kind==Notification::Kind::experience_permission) {
                const bool management=response->notification.kind==Notification::Kind::experience_permission;
                bool success=false;
                try { if (endpoints.experience) {
                    const auto experience=inventory_uuid(response->notification.experience);
                    HttpResult result;
                    if(management && response->choice==2) {
                        const auto& base=*endpoints.experience;auto path=base.path()+(base.path().find(L'?')==std::wstring::npos?L"?":L"&");path.append(experience.begin(),experience.end());
                        if(auto url=parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+path))result=https_delete(*url,thread_stop,std::chrono::seconds(15));
                    } else {
                        const auto permission=management && response->choice==0?"Allow":"Block";
                        const auto body=std::string("<llsd><map><key>")+experience+"</key><map><key>permission</key><string>"+permission+"</string></map></map></llsd>";
                        result=https_put(*endpoints.experience,std::span(reinterpret_cast<const std::uint8_t*>(body.data()),body.size()),HttpContent::llsd,thread_stop,std::chrono::seconds(15));
                    }
                    success=result.error==HttpError::none;
                } } catch (...) { }
                std::lock_guard lock(mutex_);
                if(management)notification_results_.emplace_back(response->token,success);
                else if (success && response->notification.generation==generation_ && !logout_ && !teleporting_) notifications_out_.push_back(std::move(*response));
                else notification_results_.emplace_back(response->token,false);
                continue;
            }
            const bool friendship=response->notification.kind==Notification::Kind::friendship;
            const auto& endpoint=friendship?(response->accept?endpoints.accept_friend:endpoints.decline_friend):(response->accept?endpoints.accept_group:endpoints.decline_group);
            bool success=false;
            try { if (endpoint) {
                const auto body=friendship?std::string("<llsd><undef/></llsd>"):std::string("<llsd><map><key>group</key><uuid>")+inventory_uuid(response->notification.group)+"</uuid></map></llsd>";
                const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(body.data()),body.size());
                std::optional<HttpsUrl> request_url;
                if (friendship) {
                    const auto& base=*endpoint;std::wstring url=L"https://"+base.host()+L":"+std::to_wstring(base.port())+base.path();
                    url+=base.path().find(L'?')==std::wstring::npos?L"?from=":L"&from=";
                    const auto peer=inventory_uuid(response->notification.sender);url.append(peer.begin(),peer.end());
                    if (response->accept) {url+=L"&agent_name=%22";static constexpr char hex[]="0123456789ABCDEF";for (unsigned char c:session_name_) {url+=L'%';url+=wchar_t(hex[c>>4]);url+=wchar_t(hex[c&15]);}url+=L"%22";}
                    request_url=parse_https_url(url);
                }
                auto result=friendship?(request_url?(response->accept?transport_(*request_url,bytes,HttpContent::llsd,thread_stop,std::chrono::seconds(15)):https_delete(*request_url,thread_stop,std::chrono::seconds(15))):HttpResult{}):transport_(*endpoint,bytes,HttpContent::llsd,thread_stop,std::chrono::seconds(15));
                if (result.error==HttpError::none) if (auto parsed=parse_llsd(std::string_view(reinterpret_cast<const char*>(result.body.data()),result.body.size()))) {
                    if (const auto* object=std::get_if<Value::Object>(&parsed->data)) if (auto it=object->find("success");it!=object->end()) if (const auto* value=std::get_if<bool>(&it->second.data)) success=*value;
                }
            } } catch (...) { }
            std::lock_guard lock(mutex_); notification_results_.emplace_back(response->token,success);
        }
    });
    // Group chats' requests, one at a time, to the region the agent is in when each is sent.
    std::jthread group_chat_worker([&](std::stop_token thread_stop) {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        struct Guard {HRESULT value;~Guard(){if(SUCCEEDED(value))CoUninitialize();}} guard{com};
        while (!thread_stop.stop_requested() && !circuit_stop.stop_requested()) {
            GroupChatRequest request; std::shared_ptr<const HttpsUrl> endpoint;
            { std::unique_lock lock(mutex_); changed_.wait_for(lock,thread_stop,std::chrono::milliseconds(250),[&]{return !group_chat_http_.empty() && group_chat_endpoint_;});
              if (group_chat_http_.empty() || !group_chat_endpoint_) continue;
              request=std::move(group_chat_http_.front()); group_chat_http_.pop_front(); endpoint=group_chat_endpoint_; }
            try {
                using Ask=GroupChatRequest::Kind;
                const auto body=group_chat_body(request);
                const auto reply=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,thread_stop,std::chrono::seconds(30));
                std::optional<GroupChatEvent> event;
                if (reply.error==HttpError::none) event=read_group_chat_reply(request,{reinterpret_cast<const char*>(reply.body.data()),reply.body.size()});
                else if (reply.error==HttpError::cancelled) continue;
                else if (request.kind!=Ask::history) {
                    // A conference the capability will not start is asked for the older way.
                    if (request.kind==Ask::start_conference && reply.status==400) {
                        std::lock_guard lock(mutex_);
                        if (generation==generation_ && !logout_) {const auto first=request.people.front();group_chat_out_.push_back({GroupChatCommand::Kind::start_conference,request.session,first,{},std::move(request.people)});}
                        continue;
                    }
                    event.emplace(); event->kind=GroupChatEvent::Kind::failed; event->session=request.session;
                    event->closed=request.kind==Ask::start_conference || (request.kind==Ask::accept && reply.status==404);
                    event->text=request.kind==Ask::start_conference ? "The chat could not be started." : request.kind==Ask::accept ? (reply.status==404 ? "This chat no longer exists." : "The chat could not be joined.") :
                        request.kind==Ask::invite ? "They could not be added." : reply.status==403 ? "Only a moderator can do that." : "That could not be done.";
                }
                if (event) {std::lock_guard lock(mutex_); if (generation==generation_ && !logout_) group_chat_arrived(std::move(*event));}
            } catch (...) { }
        }
    });
    std::mutex outfit_mutex;std::condition_variable_any outfit_changed;
    std::jthread outfit_worker([&,endpoint=std::move(outfit_cap)](std::stop_token thread_stop) {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        struct Guard {HRESULT value;~Guard(){if(SUCCEEDED(value))CoUninitialize();}} guard{com};
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        // The outfit is baked once the Current Outfit folder stops changing, as the reference viewer asks for one appearance
        // update after its folder changes settle. Changes that come quickly (an outfit, a set, several layers) get one bake.
        bool bake_due=false;std::chrono::steady_clock::time_point last_change{};
        const auto pause=[&](std::chrono::milliseconds time) {std::unique_lock lock(outfit_mutex);outfit_changed.wait_for(lock,combined.get_token(),time,[]{return false;});};
        const auto bake=[&] {
            const auto folder=inventory->current_outfit();
            std::string error;bool baked=false;
            for (unsigned attempt=0;attempt<3 && !baked && !combined.stop_requested();++attempt) {
                if (attempt) pause(std::chrono::milliseconds(1500));
                try {baked=endpoint && appearance_update && folder && update_outfit_appearance(*endpoint,*appearance_update,*folder,combined.get_token(),https_get_inventory,https_post,&error);} catch (...) {}
            }
            if (folder) inventory->refresh(*folder);
            if (!baked && !combined.stop_requested()) {
                std::lock_guard lock(mutex_);attachment_notice_="Your outfit changed, but it was not baked"+(error.empty() ? std::string{} : ": "+error);
            }
        };
        while (!combined.stop_requested()) {
            std::optional<OutfitLinkEdit> edit;
            {std::lock_guard lock(mutex_);if (!link_edits_.empty()) {edit=std::move(link_edits_.front());link_edits_.pop_front();}}
            if (edit) {
                auto folder=inventory->current_outfit();
                for (unsigned tries=0;endpoint && !folder && tries<100 && !combined.stop_requested();++tries) {pause(std::chrono::milliseconds(100));folder=inventory->current_outfit();}
                std::string error="the outfit is unavailable";bool changed=false;
                try {if (endpoint && folder) error=apply_outfit_links(*endpoint,*folder,*edit,combined.get_token(),&changed);} catch (...) {error="the outfit could not be changed";}
                if (!edit->ticket) {
                    // Nobody waits on this one: the folder put right after a detach, or after an attachment arrived that it
                    // did not list. One with nothing to do is not baked; one that failed is tried again, twice.
                    if (changed || !error.empty()) inventory->log_error("outfit links after attachment changes: "+std::to_string(edit->remove.size())+" detached, "+
                        std::to_string(edit->add.size())+" worn"+(error.empty() ? std::string{} : ", "+error));
                    if (!error.empty() && ++edit->attempt<3 && !combined.stop_requested()) {
                        pause(std::chrono::milliseconds(1500));
                        std::lock_guard lock(mutex_);if (!logout_) link_edits_.push_back(*edit);
                    }
                    if (!changed) continue;
                }
                if (folder) inventory->refresh(*folder);
                if (error.empty()) {bake_due=true;last_change=std::chrono::steady_clock::now();}
                if (edit->ticket) {std::lock_guard lock(mutex_);link_results_.emplace_back(edit->ticket,std::move(error));}
                continue;
            }
            if (bake_due && std::chrono::steady_clock::now()-last_change>=std::chrono::milliseconds(1500)) {bake_due=false;bake();continue;}
            std::optional<std::pair<std::vector<std::string>,std::vector<std::string>>> reorder;
            {std::lock_guard lock(mutex_);if(outfit_reorder_request_){reorder=std::move(outfit_reorder_request_);outfit_reorder_request_.reset();}}
            if(reorder) {
                auto folder=inventory->current_outfit();bool saved=false;
                try {saved=endpoint && appearance_update && folder && sync_outfit_reorder(*endpoint,*appearance_update,*folder,reorder->first,reorder->second,combined.get_token());}catch(...) {}
                if(folder)inventory->refresh(*folder);
                std::lock_guard lock(mutex_);outfit_reorder_busy_=false;outfit_reorder_result_=saved;
                continue;
            }
            pause(std::chrono::milliseconds(100));
        }
    });
    // Shape and physics saves (wearable_save.h). The upload and the new item go out on the agent's circuit.
    std::jthread wearable_worker([&,endpoint=std::move(wearable_cap),secure=accepted->secure_session,agent=accepted->identity.agent](std::stop_token thread_stop) {
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        struct Guard {HRESULT value;~Guard(){if(SUCCEEDED(value))CoUninitialize();}} guard{com};
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        WearableSaveContext context; context.inventory=inventory.get(); context.inventory_api=endpoint?&*endpoint:nullptr;
        context.appearance=appearance_update?&*appearance_update:nullptr; context.agent=agent; context.secure_session=secure; context.stop=combined.get_token();
        context.fetch=[&](const Uuid& id,bool bodypart) {return wearable_get(id,bodypart,combined.get_token());};
        context.upload=[&](AssetUpload upload) -> std::optional<Uuid> {
            const auto transaction=upload.transaction;
            std::unique_lock lock(mutex_); asset_upload_in_.reset(); asset_upload_out_=std::move(upload); changed_.notify_all();
            // The circuit gives up after a minute; this covers a circuit that went away with it.
            const bool answered=changed_.wait_for(lock,combined.get_token(),std::chrono::seconds(90),[&]{return asset_upload_in_ && asset_upload_in_->first==transaction;});
            asset_upload_out_.reset(); if (!answered) return std::nullopt;
            auto stored=asset_upload_in_->second; asset_upload_in_.reset(); return stored;
        };
        context.create=[&](InventoryCreate create) -> std::optional<Uuid> {
            std::unique_lock lock(mutex_);
            // Apart from the inventory's and landmarks' callback numbers.
            create.callback=0x40000000u|(++wearable_create_serial_&0x3fffffffu); wearable_create_pending_=create.callback;
            wearable_created_.reset(); wearable_create_out_=std::move(create); changed_.notify_all();
            const bool answered=changed_.wait_for(lock,combined.get_token(),std::chrono::seconds(30),[&]{return wearable_created_.has_value();});
            wearable_create_out_.reset(); wearable_create_pending_=0; if (!answered) return std::nullopt;
            auto created=wearable_created_; wearable_created_.reset(); return created;
        };
        while (!combined.stop_requested()) {
            std::optional<WearableSave> save; std::optional<WearableCreate> create;
            { std::unique_lock lock(mutex_); if (!changed_.wait(lock,combined.get_token(),[&]{return wearable_save_out_.has_value() || wearable_new_out_.has_value() || logout_.load();}) || logout_) break;
              if (wearable_save_out_) {save=std::move(wearable_save_out_); wearable_save_out_.reset();}
              else {create=std::move(wearable_new_out_); wearable_new_out_.reset();} }
            WearableSaveResult result; result.wearable=save ? save->wearable : create->wearable;
            if (save) {
                try {result=prism::session::save_wearable(*save,context);} catch (...) {result.saved=false; result.message="Saving failed.";}
                std::lock_guard lock(mutex_); wearable_save_busy_=false; wearable_save_result_=std::move(result);
            } else {
                try {result=prism::session::create_wearable(*create,context);} catch (...) {result.saved=false; result.message="The new wearable could not be made.";}
                std::lock_guard lock(mutex_); wearable_new_busy_=false; wearable_new_result_=std::move(result);
            }
        }
        std::lock_guard lock(mutex_);
        if (wearable_new_busy_) {wearable_new_busy_=false; wearable_new_out_.reset(); wearable_new_result_=WearableSaveResult{0u,false,"The connection changed before the new wearable was made. Check your inventory."};}
        if (wearable_save_busy_) {
            wearable_save_busy_=false; wearable_save_result_=WearableSaveResult{wearable_save_out_?wearable_save_out_->wearable:0u,false,"The connection changed before saving finished. Check your inventory before saving again."};
            wearable_save_out_.reset();
        }
    });
    std::jthread names_worker([&,names,endpoint=std::move(names_cap)](std::stop_token thread_stop) {
        if (!endpoint) return;
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        try {names->run(*endpoint,combined.get_token());} catch (...) { }
    });
    const bool profile_http=profile_cap.has_value();
    std::jthread profile_worker([&,endpoint=std::move(profile_cap)](std::stop_token thread_stop) {
        if (!endpoint) return;
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        while (!combined.stop_requested()) {
            Uuid avatar{};
            { std::unique_lock lock(mutex_); if (!changed_.wait(lock,combined.get_token(),[&]{return !profiles_out_.empty() || logout_.load();}) || logout_) break; avatar=profiles_out_.front(); profiles_out_.pop_front(); }
            auto path=endpoint->path(); const auto id=inventory_uuid(avatar); if (!path.empty() && path.back()!=L'/') path+=L'/'; path.append(id.begin(),id.end());
            auto url=parse_https_url(L"https://"+endpoint->host()+L":"+std::to_wstring(endpoint->port())+path);
            // A profile's About alone can be 65,000 characters, so the reply is read with the large limit.
            auto response=url?https_get_large(*url,combined.get_token(),std::chrono::seconds(15)):HttpResult{};
            if (response.error!=HttpError::none) {if (!combined.stop_requested()) std::fprintf(stderr,"Profile %s: HTTP error %u, status %u\n",id.c_str(),unsigned(response.error),response.status); continue;}
            auto profile=read_avatar_profile_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()},avatar);
            if(!profile){std::fprintf(stderr,"Profile %s: %zu-byte reply could not be read\n",id.c_str(),response.body.size());continue;}
            std::lock_guard lock(mutex_); if (profiles_in_.size()>=128) profiles_in_.pop_front(); profiles_in_.push_back(std::move(*profile));
        }
    });
    std::jthread landmark_worker([&,endpoint=std::move(parcel_cap)](std::stop_token thread_stop) {
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        while (!combined.stop_requested()) {
            Uuid asset{};std::optional<PlaceRequest> place_request;
            { std::unique_lock lock(mutex_); if (!changed_.wait(lock,combined.get_token(),[&]{return !landmark_info_out_.empty() || !place_handles_.empty() || logout_.load();}) || logout_) break;
              if (!landmark_info_out_.empty()) {asset=landmark_info_out_.front(); landmark_info_out_.pop_front();}
              else {place_request=place_handles_.front();place_handles_.pop_front();asset=place_request->key;} }
            const auto fail=[&](std::string message) {
                LandmarkInfo reply; reply.asset=asset; reply.error=std::move(message);
                std::lock_guard lock(mutex_); if (landmark_info_in_.size()>=16) landmark_info_in_.pop_front(); landmark_info_in_.push_back(std::move(reply));
            };
            if (place_request) {
                // A place named by its region: the handle is known, so the parcel is asked for directly.
                if (!endpoint) {fail("Place details are not available on this connection");continue;}
                const auto place_body=remote_parcel_request_body(place_request->handle,place_request->position);
                auto place_posted=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(place_body.data()),place_body.size()},HttpContent::llsd,combined.get_token(),std::chrono::seconds(15));
                if (combined.stop_requested()) break;
                const auto place_parcel=place_posted.error==HttpError::none?read_remote_parcel_reply({reinterpret_cast<const char*>(place_posted.body.data()),place_posted.body.size()}):std::nullopt;
                if (!place_parcel) {fail("No parcel was found at this place");continue;}
                std::lock_guard lock(mutex_);
                if (parcel_lookups_.size()>=32) parcel_lookups_.clear();
                parcel_lookups_[*place_parcel]=ParcelLookup{asset,place_request->position}; parcel_info_out_.push_back(*place_parcel);
                continue;
            }
            auto response=landmark_get(asset,combined.get_token());
            if (combined.stop_requested()) break;
            if (response.error!=HttpError::none) {fail("The landmark could not be read");continue;}
            const auto place=parse_landmark_asset({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
            if (!place) {fail("The landmark has no usable location");continue;}
            if (!endpoint) {fail("Place details are not available on this connection");continue;}
            const auto body=remote_parcel_request_body(place->region,place->position);
            auto posted=transport_(*endpoint,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,combined.get_token(),std::chrono::seconds(15));
            if (combined.stop_requested()) break;
            const auto parcel=posted.error==HttpError::none?read_remote_parcel_reply({reinterpret_cast<const char*>(posted.body.data()),posted.body.size()}):std::nullopt;
            if (!parcel) {fail("No parcel was found at this landmark");continue;}
            std::lock_guard lock(mutex_);
            if (parcel_lookups_.size()>=32) parcel_lookups_.clear();
            parcel_lookups_[*parcel]=ParcelLookup{asset,place->position}; parcel_info_out_.push_back(*parcel);
        }
    });
    std::jthread inventory_worker([&,inventory,endpoints=std::move(inventory_caps)](std::stop_token thread_stop) mutable {
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        { std::unique_lock lock(mutex_); if (!changed_.wait(lock,combined.get_token(),[&]{return circuit_ready.load() || logout_.load();}) || logout_.load()) return; }
        try { inventory->run(std::move(endpoints.personal),std::move(endpoints.library),combined.get_token(),transport_,std::move(endpoints.personal_v3),std::move(endpoints.library_v3),https_get_inventory,std::move(endpoints.upload),std::move(endpoints.assets)); } catch (...) { }
    });
    // A bounded control exchange runs independently of UDP and EventQueue polling.
    // It is joined before this session's locals or endpoint context are retired.
    {
        std::lock_guard lock(mutex_);
        if (appearance_caps.preferences) initial_services.preferences=std::make_shared<HttpsUrl>(std::move(*appearance_caps.preferences));
        active_preferences=initial_services.preferences;
        hover_capable_=bool(active_preferences);
    }
    std::jthread appearance_worker([&,endpoints=std::move(appearance_caps),root=accepted->inventory_root,
                                   agent=accepted->identity.agent](std::stop_token thread_stop) {
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock,combined.get_token(),[&]{return circuit_ready.load() || logout_.load();}) || logout_.load()) return;
        }
        // The outfit's attachments are asked for at login only, and only from this exchange's list, so one slow reply must
        // not lose it: a busy region's inventory service can stall a request for its whole timeout, and that left the
        // avatar without its attachments for the session. It is tried again, a few seconds apart, until the list is out
        // and the bake accepted. A login whose restore had not finished when the region changed carries on in the next.
        AppearanceBootstrapResult result;
        bool listed=false,baked=false;
        std::mutex pause_mutex;std::condition_variable_any pause;
        for (unsigned attempt=0;attempt<5 && root && (!changing_region || !outfit_restored) && !combined.stop_requested();++attempt) {
            if (attempt) {
                std::unique_lock lock(pause_mutex);
                pause.wait_for(lock,combined.get_token(),std::chrono::seconds(3<<(attempt-1)),[]{return false;});
                if (combined.stop_requested()) break;
            }
            std::function<void(std::vector<AttachmentItem>)> publish;
            if (!listed) publish=[&](std::vector<AttachmentItem> items) {
                std::lock_guard lock(appearance_result_mutex);outfit_attachments=std::move(items);listed=true;
            };
            AppearanceBootstrapResult next;
            try { next=bootstrap_appearance(agent,*root,endpoints,combined.get_token(),transport_,publish); }
            catch (...) { next.failure=AppearanceFailure::response; }
            if (!publish) {
                next.attachment_status=result.attachment_status;next.attachment_count=result.attachment_count;
                next.attachment_normalized_types=result.attachment_normalized_types;next.attachment_skipped=result.attachment_skipped;
            }
            next.attempts=attempt+1;baked=baked || next.stage==AppearanceStage::accepted;
            if (baked && next.stage!=AppearanceStage::cancelled) {next.stage=AppearanceStage::accepted;next.failure=AppearanceFailure::none;}
            result=next;
            { std::lock_guard lock(appearance_result_mutex); appearance_result=result; }
            if (!combined.stop_requested()) capability_event();
            if ((listed && baked) || result.stage==AppearanceStage::unavailable) break;
        }
        if (!result.attempts && !combined.stop_requested()) capability_event();
        // Kept beside the inventory cache (inventory-errors.log): the session evidence file starts over at every launch.
        if (result.attempts && !combined.stop_requested() && inventory && (!listed || result.attempts>1))
            inventory->log_error(std::string(listed ? "login outfit attachments listed after " : "login outfit attachments NOT restored after ")+std::to_string(result.attempts)+
                (result.attempts==1 ? " try" : " tries")+": "+std::to_string(result.attachment_count)+" listed, "+std::to_string(result.attachment_skipped)+" links left out, last failure at appearance_bootstrap.cpp:"+
                std::to_string(result.attachment_site)+" (request error "+std::to_string(unsigned(result.attachment_error))+", http "+std::to_string(result.attachment_http)+"), bake stage "+
                std::to_string(unsigned(result.stage))+" (error "+std::to_string(unsigned(result.error))+", http "+std::to_string(result.status)+")");
        std::uint64_t sent=UINT64_MAX;
        while(!combined.stop_requested()) {
            float height;std::uint64_t revision;
            std::shared_ptr<const HttpsUrl> preferences;
            {
                std::unique_lock lock(mutex_);
                if(!changed_.wait(lock,combined.get_token(),[&]{return hover_ && active_preferences && hover_revision_!=sent;}))return;
                revision=hover_revision_;
                if(changed_.wait_until(lock,combined.get_token(),hover_changed_+250ms,[&]{return hover_revision_!=revision;}))continue;
                if(combined.stop_requested())return;
                if (!active_preferences) continue;
                preferences=active_preferences; height=(*hover_)[2];
            }
            char number[64];const auto encoded=std::to_chars(std::begin(number),std::end(number),height);
            if(encoded.ec!=std::errc{})return;
            const auto body="<llsd><map><key>hover_height</key><real>"+std::string(number,encoded.ptr)+"</real></map></llsd>";
            bool saved=false;
            for(unsigned attempt=0;attempt<3 && !combined.stop_requested();++attempt) {
                try {saved=transport_(*preferences,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,combined.get_token(),15s).error==HttpError::none;}catch(...){}
                if(saved)break;
                std::unique_lock lock(mutex_);
                changed_.wait_for(lock,combined.get_token(),1s,[&]{return hover_revision_!=revision;});
                if(hover_revision_!=revision)break;
            }
            {std::lock_guard lock(mutex_);if(hover_revision_==revision && !combined.stop_requested())hover_error_=saved?"":"Hover height could not be saved to the region";}
            sent=revision;
        }
    });
    std::mutex terrain_mutex;
    std::condition_variable_any terrain_changed;
    std::uint64_t terrain_revision=0;
    std::optional<std::uint64_t> terrain_handle;
    std::jthread terrain_worker([&](std::stop_token thread_stop) {
        if (!terrain_cap) return;
        std::stop_source combined;
        std::stop_callback cancel_thread(thread_stop,[&]{combined.request_stop();});
        std::stop_callback cancel_circuit(circuit_stop.get_token(),[&]{combined.request_stop();});
        std::stop_callback cancel_logout(appearance_session_stop,[&]{combined.request_stop();});
        std::uint64_t seen=0;
        while (!combined.stop_requested()) {
            std::unique_lock lock(terrain_mutex);
            if (!terrain_changed.wait(lock,combined.get_token(),[&]{return terrain_revision!=seen;})) break;
            seen=terrain_revision;
            const auto handle=terrain_handle;
            if (!handle) continue;
            lock.unlock();
            try {
                auto response=https_get(*terrain_cap,combined.get_token(),std::chrono::seconds(15));
                if (response.error!=HttpError::none) continue;
                auto value=parse_terrain_overrides({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
                lock.lock();
                if (!value || terrain_revision!=seen || combined.stop_requested()) continue;
                Event event; event.generation=generation; event.world=std::move(*value); event.region=handle;
                if (!emit(std::move(event),combined.get_token()) && !combined.stop_requested() && !logout_) {overflow=true; circuit_stop.request_stop();}
            } catch (...) { /* Keep the material defaults if the optional region query fails. */ }
        }
    });
    CircuitCallbacks callbacks;
    {std::lock_guard lock(mutex_); callbacks.object_cache=object_cache_;}
    callbacks.outgoing_teleport = [&] {
        std::lock_guard lock(mutex_); auto result=std::move(teleport_out_); teleport_out_.reset(); return result;
    };
    callbacks.teleport_refused = [&](std::uint64_t handle,const Vec3& position) {
        std::lock_guard lock(mutex_); return teleport_limits_.allows(handle,position) ? std::string{} : std::string(gate_refusal);
    };
    callbacks.keep_seat = [&] {return keep_seat_.load();};
    callbacks.away = [&] {return away_.load();};
    callbacks.teleport_finish = [&] {
        std::lock_guard lock(teleport_mutex); auto result=std::move(pending_finish); pending_finish.reset(); return result;
    };
    callbacks.teleport_failed = [&] {
        std::lock_guard lock(teleport_mutex); auto result=std::move(pending_failure); pending_failure.reset(); return result;
    };
    callbacks.handoff = [&](TeleportFinish finish) { destination=std::move(finish); };
    callbacks.teleport_result = teleport_result;
    callbacks.outfit_attachments=[&] {
        std::lock_guard lock(appearance_result_mutex);auto result=std::move(outfit_attachments);outfit_attachments.reset();return result;
    };
    callbacks.outfit_restored=[&] {outfit_restored=true;};
    SimulatorCallbacks simulators;
    simulators.notices=[&] {
        std::erase_if(retired_caps,[](const auto& caps){return caps.finished->load();});
        std::lock_guard lock(simulator_mutex);
        std::deque<SimulatorNotice> ready; ready.swap(simulator_notices); return ready;
    };
    simulators.left=[&](std::uint64_t id) {
        publish_voice(id,std::nullopt,nullptr);
        if (auto cap=neighbor_caps.extract(id);!cap.empty()) {
            {std::lock_guard lock(mutex_);legacy_material_regions_.erase(cap.mapped().handle);}
            cap.mapped().thread.request_stop();
            retired_caps.push_back(std::move(cap.mapped()));
        }
        if (!id) {
            caps.request_stop();
            {std::lock_guard lock(mutex_);legacy_material_regions_.erase(initial_material_handle.load());}
            std::lock_guard lock(terrain_mutex);
            terrain_handle.reset();++terrain_revision;
        }
        std::lock_guard lock(simulator_mutex);
        simulator_parcels.erase(id);
    };
    simulators.seed=[&](std::uint64_t id,const TeleportFinish& endpoint) {
        if (!id && initial_caps_alive) return;
        const auto existing=neighbor_caps.find(id);
        if (existing!=neighbor_caps.end() && existing->second.seed==endpoint.seed && !existing->second.finished->load()) return;
        if (retired_caps.size()>=32) return;
        if (existing!=neighbor_caps.end()) {
            existing->second.thread.request_stop();
            retired_caps.push_back(std::move(existing->second));
            neighbor_caps.erase(existing);
        }
        auto seed=parse_https_url_utf8(endpoint.seed);
        if (!seed) return;
        auto services=std::make_shared<Services>();
        auto finished=std::make_shared<std::atomic_bool>(false);
        auto& neighbor=neighbor_caps[id];
        neighbor.handle=endpoint.handle;
        neighbor.seed=endpoint.seed; neighbor.services=services; neighbor.finished=finished;
        neighbor.thread=std::jthread([&,id,handle=endpoint.handle,seed=std::move(*seed),services,finished](std::stop_token stop) mutable {
            CapabilityProgress progress;
            std::optional<HttpsUrl> modify_region;
            try {
                run_capabilities(std::move(seed),stop,progress,[&] {
                    {
                        std::lock_guard lock(simulator_mutex);
                        if (stop.stop_requested()) return;
                        services->mesh_flags=progress.mesh_flags.load() | (services->mesh ? 1u<<10 : 0);
                        services->legacy_flags=progress.legacy_material_flags.load() | (services->legacy ? 8u : 0);
                        services->ready=true;
                        {std::lock_guard lock(mutex_);if (!asset_stop_.stop_requested()) legacy_material_regions_[handle]=services->legacy;}
                        if (primary_sim==id) {publish_services(*services);capability_event();request_environment(services->environment);}
                    }
                    if (modify_region && !stop.stop_requested()) {
                        auto result=https_get(*modify_region,stop,5s);
                        if (result.error==HttpError::none) if (auto value=parse_terrain_overrides(body(result))) {
                            std::lock_guard lock(simulator_mutex);
                            if (stop.stop_requested()) return;
                            Event event;event.generation=generation;event.region=handle;event.world=std::move(*value);
                            event.primary_region=primary_sim==id;
                            if (!emit(std::move(event),stop) && !stop.stop_requested() && !logout_) {overflow=true;circuit_stop.request_stop();}
                        }
                    }
                },transport_,
                [&](MeshEndpoint value) {services->mesh=std::make_shared<MeshEndpoint>(std::move(value));},
                [&](MeshEndpoint value) {services->texture=std::make_shared<MeshEndpoint>(std::move(value));},
                [&](HttpsUrl value) {services->legacy=std::make_shared<HttpsUrl>(std::move(value));},
                [&](material::OverrideUpdate value) {
                    std::lock_guard lock(simulator_mutex);
                    if (services->overrides.size()>=1280) return false;
                    services->overrides.push_back(std::move(value));return true;
                },
                [&](AppearanceCapabilities value) {
                    if (value.preferences) services->preferences=std::make_shared<HttpsUrl>(std::move(*value.preferences));
                },{},
                [&](HttpsUrl value) {modify_region=std::move(value);},{},{},{},
                [&](NotificationCapabilities endpoints) {
                    std::lock_guard lock(simulator_mutex);
                    if (endpoints.group_members) services->group_members=std::make_shared<const HttpsUrl>(std::move(*endpoints.group_members));
                    if (endpoints.group_chat) services->group_chat=std::make_shared<const HttpsUrl>(std::move(*endpoints.group_chat));
                },
                [&](std::string_view name,const Value& value) {if (!stop.stop_requested()) capability_message(id,name,value);},
                [&](EnvironmentCapabilities endpoints) {std::lock_guard lock(simulator_mutex);services->environment=std::make_shared<const EnvironmentCapabilities>(std::move(endpoints));},
                [&](ScriptCapabilities endpoints) {
                    std::lock_guard lock(simulator_mutex);
                    if (endpoints.task) services->update_script=std::make_shared<const HttpsUrl>(std::move(*endpoints.task));
                    if (endpoints.agent) services->update_agent_script=std::make_shared<const HttpsUrl>(std::move(*endpoints.agent));
                    if (endpoints.notecard_task) services->update_notecard_task=std::make_shared<const HttpsUrl>(std::move(*endpoints.notecard_task));
                    if (endpoints.notecard_agent) services->update_notecard_agent=std::make_shared<const HttpsUrl>(std::move(*endpoints.notecard_agent));
                    if (endpoints.settings_task) services->update_settings_task=std::make_shared<const HttpsUrl>(std::move(*endpoints.settings_task));
                    if (endpoints.settings_agent) services->update_settings_agent=std::make_shared<const HttpsUrl>(std::move(*endpoints.settings_agent));
                    if (endpoints.modify_material) services->modify_material=std::make_shared<const HttpsUrl>(std::move(*endpoints.modify_material));
                    if (endpoints.object_media) services->object_media=std::make_shared<const HttpsUrl>(std::move(*endpoints.object_media));
                    if (endpoints.parcel_properties) services->parcel_properties=std::make_shared<const HttpsUrl>(std::move(*endpoints.parcel_properties));
                    if (endpoints.experience_info) services->experience_info=std::make_shared<const HttpsUrl>(std::move(*endpoints.experience_info));
                    if (endpoints.find_experience) services->find_experience=std::make_shared<const HttpsUrl>(std::move(*endpoints.find_experience));
                    if (endpoints.remote_parcel) services->remote_parcel=std::make_shared<const HttpsUrl>(std::move(*endpoints.remote_parcel));
                    if (endpoints.land_resources) services->land_resources=std::make_shared<const HttpsUrl>(std::move(*endpoints.land_resources));
                    if (endpoints.object_cost) services->object_cost=std::make_shared<const HttpsUrl>(std::move(*endpoints.object_cost));
                    if (endpoints.create_task_item) services->create_task_item=std::make_shared<const HttpsUrl>(std::move(*endpoints.create_task_item));
                    if (endpoints.simulator_features) services->simulator_features=std::make_shared<const HttpsUrl>(std::move(*endpoints.simulator_features));
                    if (endpoints.script_definitions) services->script_definitions=std::make_shared<const HttpsUrl>(std::move(*endpoints.script_definitions));
                },{},
                [&,id,handle](VoiceCapabilities endpoints) {
                    if (stop.stop_requested()) return;
                    auto voice=std::make_shared<const VoiceCapabilities>(std::move(endpoints));
                    {std::lock_guard lock(simulator_mutex);services->voice=voice;}
                    publish_voice(id,handle,std::move(voice));
                });
            } catch (...) {}
            finished->store(true);
        });
    };
    simulators.promoted=[&](std::uint64_t id) {
        std::lock_guard sim_lock(simulator_mutex);
        primary_sim=id;
        {std::lock_guard lock(teleport_mutex);pending_finish.reset();pending_failure.reset();}
        {
            std::lock_guard lock(mutex_);
            parcel_music_.reset(); selection_.reset(); selection_wanted_=false; ban_lines_.reset();
            if (auto found=simulator_parcels.find(id);found!=simulator_parcels.end()) parcel_music_=found->second;
            touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear();
            teleporting_=false;teleport_out_.reset();
            active_preferences.reset();hover_capable_=false;++hover_revision_;changed_.notify_all();
        }
        // None when not known yet: the old region's capability must not be asked about this region's parcel, nor sent a
        // change to it. The region's own come with its services.
        std::shared_ptr<const EnvironmentCapabilities> environment;
        if (auto found=neighbor_caps.find(id);found!=neighbor_caps.end()) {publish_services(*found->second.services);environment=found->second.services->environment;}
        else if (!id) {publish_services(initial_services);environment=initial_services.environment;}
        {std::lock_guard lock(mutex_);environment_endpoints_=environment;}
        request_environment(std::move(environment));
        // The new region's parcel, if it has said which one the agent is on; otherwise its ParcelProperties will.
        {
            const auto found=simulator_parcels.find(id);
            parcel_environment_key=found!=simulator_parcels.end() ? std::pair{found->second.parcel_id,found->second.details ? found->second.details->environment_version : -1} : std::pair{-1,0};
            request_parcel_environment(parcel_environment_key.first);
        }
        capability_event();
    };
    simulators.overrides=[&](std::uint64_t id) {
        std::deque<material::OverrideUpdate> ready;
        if (auto found=neighbor_caps.find(id);found!=neighbor_caps.end()) {
            std::lock_guard lock(simulator_mutex); ready.swap(found->second.services->overrides);
        } else if (!id) {std::lock_guard lock(overrides_mutex);ready.swap(overrides);}
        return ready;
    };
    simulators.world = [&](WorldEvent world, std::uint32_t sequence,std::optional<std::uint64_t> region,bool primary) {
        if (auto* appearance=std::get_if<avatar::Appearance>(&world); primary && appearance && appearance->id==accepted->identity.agent) {
            std::lock_guard lock(mutex_);
            // Learn before sending; a new region's default must not reset the retained preference.
            if (!hover_ && appearance->hover && std::abs((*appearance->hover)[2])<=3.f) {hover_=appearance->hover;++hover_revision_;}
            if (hover_) appearance->hover=hover_;
            changed_.notify_all();
        }
        if (primary_sim==0 && primary && region) {
            std::shared_ptr<const VoiceCapabilities> voice;bool first=false;
            {std::lock_guard lock(simulator_mutex);first=!initial_voice_handle;if (first) {initial_voice_handle=region;voice=initial_services.voice;}}
            if (first) {
                initial_material_handle=*region;
                std::lock_guard lock(mutex_);
                if (initial_services.ready && !asset_stop_.stop_requested()) legacy_material_regions_[*region]=initial_services.legacy;
            }
            if (first && voice) publish_voice(0,region,voice);
        }
        if (primary_sim==0 && primary && region &&
            (std::holds_alternative<Region>(world) || std::holds_alternative<Movement>(world))) {
            {std::lock_guard lock(terrain_mutex);terrain_handle=region;++terrain_revision;}
            terrain_changed.notify_all();
        }
        if (const auto* handshake=std::get_if<Region>(&world); region && handshake && handshake->flags) {
            std::lock_guard lock(mutex_);
            if (generation==generation_ && (region_flags_.size()<64 || region_flags_.contains(*region))) region_flags_[*region]=*handshake->flags;
        }
        // The agent's region (sent again as it becomes the agent's): who may change its environment.
        if (const auto* handshake=std::get_if<Region>(&world); primary && handshake) {
            std::lock_guard lock(mutex_);
            if (generation==generation_) region_rights_=RegionRights{handshake->owner,handshake->estate_manager};
        }
        Event event; event.generation = generation; event.sequence = sequence; event.world = std::move(world); event.region=region;event.primary_region=primary;
        if (!emit(std::move(event),circuit_stop.get_token()) && !circuit_stop.stop_requested() && !logout_) { overflow = true; circuit_stop.request_stop(); }
    };
    callbacks.world_room = [&]() -> std::size_t {
        // One pass of the world worker. Events are taken in order, so every cache hit waiting here is ahead of the
        // next avatar movement: with 1280 let through, movement drew seconds late while a region loaded.
        constexpr std::size_t ahead=128;
        std::lock_guard lock(mutex_); return ahead-std::min(ahead,world_events_.size());
    };
    callbacks.outgoing_chat = [&]() -> std::optional<OutgoingChat> {
        std::lock_guard lock(mutex_);
        if (chat_out_.empty()) return {};
        auto text=std::move(chat_out_.front()); chat_out_.pop_front(); return text;
    };
    callbacks.outgoing_script_reply = [&]() -> std::optional<OutgoingChat> {
        if (!script_replies_waiting_) return {};
        std::lock_guard lock(mutex_);
        if (script_replies_out_.empty()) {script_replies_waiting_=false; return {};}
        auto text=std::move(script_replies_out_.front()); script_replies_out_.pop_front(); return text;
    };
    callbacks.incoming_chat = [&](LocalChat chat) {
        std::lock_guard lock(mutex_);
        if (chat.source_type==1 && blocks_text(chat.source)) return;
        if (chat.source_type==2 && (blocks_text(chat.source,chat.name) || blocks_text(chat.owner))) return;
        // llOwnerSay("@..."): RLV's, while it is on. One that finds the queue full (the viewer stopped for long) is lost,
        // never an older one: a @clear that was heard still counts. An object that floods it loses its own, not the others'.
        if (chat.source_type==2 && chat.type==8 && script_commands_ && rlv::Engine::is_command(chat.message)) {
            if (script_commands_in_.size()<4096 && (script_commands_in_.size()<512 || std::ranges::count(script_commands_in_,chat.source,&LocalChat::source)<512))
                script_commands_in_.push_back(std::move(chat));
            return;
        }
        if (chat_in_.size()>=128) chat_in_.pop_front();
        chat_in_.push_back(std::move(chat));
    };
    callbacks.outgoing_typing = [&]() -> std::optional<bool> {
        std::lock_guard lock(mutex_);
        if (typing_out_.empty()) return {};
        const bool typing=typing_out_.front(); typing_out_.pop_front(); return typing;
    };
    callbacks.incoming_typing = [&](LocalChat chat) {
        std::lock_guard lock(mutex_);
        if (blocks_text(chat.source)) return;
        if (typing_in_.size()>=1024) typing_in_.pop_front();
        typing_in_.push_back(std::move(chat));
    };
    callbacks.outgoing_gestures = [&]() -> std::optional<std::pair<std::vector<std::pair<Uuid,Uuid>>,std::vector<Uuid>>> {
        std::lock_guard lock(mutex_);
        if (gestures_on_out_.empty() && gestures_off_out_.empty()) return {};
        return std::pair{std::exchange(gestures_on_out_,{}),std::exchange(gestures_off_out_,{})};
    };
    callbacks.outgoing_sound = [&]() -> std::optional<std::pair<Uuid,Vec3>> {
        std::lock_guard lock(mutex_);
        if (sounds_out_.empty()) return {};
        auto sound=sounds_out_.front(); sounds_out_.pop_front(); return sound;
    };
    callbacks.incoming_sound = [&](world::Sound sound) {
        std::lock_guard lock(mutex_);
        if (std::any_of(blocks_.entries.begin(),blocks_.entries.end(),[&](const BlockEntry& entry){return entry.type!=block_by_name && (entry.id==sound.object || entry.id==sound.owner);})) return;
        if (sound_in_.size()>=256) sound_in_.pop_front();
        sound_in_.push_back(std::move(sound));
    };
    callbacks.outgoing_landmark = [&]() -> std::optional<LandmarkRequest> {std::lock_guard lock(mutex_);auto result=std::move(landmark_out_);landmark_out_.reset();return result;};
    callbacks.inventory_updated = [&](const InventoryUpdate& update) {inventory->observe_update(update);wearable_item_created(update);};
    callbacks.outgoing_asset_upload = [&]() -> std::optional<AssetUpload> {
        std::lock_guard lock(mutex_);
        if (!asset_upload_out_ || teleporting_ || logout_) return {};
        auto upload=std::move(*asset_upload_out_); asset_upload_out_.reset(); return upload;
    };
    callbacks.asset_uploaded = [&](const AssetUpload& upload,std::optional<Uuid> stored) {
        { std::lock_guard lock(mutex_); asset_upload_in_=std::pair{upload.transaction,stored}; }
        changed_.notify_all();
    };
    callbacks.outgoing_inventory_move = [&] {return inventory->take_move();};
    callbacks.inventory_move_sent = [&](bool sent) {inventory->move_sent(sent);};
    callbacks.outgoing_inventory_request = [&]() -> std::optional<InventoryRequest> {
        { std::lock_guard lock(mutex_); if (wearable_create_out_) {auto create=std::move(*wearable_create_out_); wearable_create_out_.reset(); return InventoryRequest{std::move(create)};} }
        return inventory->take_request();
    };
    callbacks.landmark_result = [&](const LandmarkRequest& request,bool saved) {
        if (!saved) inventory->refresh(inventory_uuid(request.folder));
        std::lock_guard lock(mutex_); landmark_busy_=false;
        landmark_result_=LandmarkResult{saved,saved?"Landmark saved":"Could not confirm the landmark was saved. Check Favorites before retrying."};
    };
    callbacks.friend_presence = [&](FriendPresence presence) {
        std::lock_guard lock(mutex_);
        for (const auto& id:presence.avatars) for (auto& entry:friends_.entries) if (entry.id==id && entry.online!=presence.online) { entry.online=presence.online; ++friends_.revision; break; }
    };
    callbacks.outgoing_friend_presence = [&]() -> std::optional<Uuid> {
        std::lock_guard lock(mutex_);
        if (friend_presence_out_.empty() || teleporting_ || logout_) return {};
        const auto peer=friend_presence_out_.front();
        friend_presence_out_.pop_front();
        return peer;
    };
    callbacks.outgoing_friend_rights = [&]() -> std::optional<std::pair<Uuid,std::int32_t>> {
        std::lock_guard lock(mutex_);
        if (friend_rights_out_.empty() || teleporting_ || logout_) return {};
        auto grant=friend_rights_out_.front();friend_rights_out_.pop_front();return grant;
    };
    callbacks.outgoing_unfriend = [&]() -> std::optional<Uuid> {
        std::lock_guard lock(mutex_);
        if (unfriend_out_.empty() || teleporting_ || logout_) return {};
        const auto peer=unfriend_out_.front();unfriend_out_.pop_front();return peer;
    };
    // A friend ended the friendship, or the simulator confirms ours ended.
    callbacks.unfriended = [&](Uuid peer) {
        std::lock_guard lock(mutex_);
        if (std::erase_if(friends_.entries,[&](const auto& buddy){return buddy.id==peer;})) ++friends_.revision;
    };
    callbacks.friend_rights = [&](UserRights change) {
        std::lock_guard lock(mutex_);
        const bool ours=change.agent==session_agent_;
        for (const auto& [related,rights]:change.rights) {
            const auto& peer=ours ? related : change.agent;
            for (auto& entry:friends_.entries) if (entry.id==peer) {
                auto& value=ours ? entry.rights_given : entry.rights_has;
                if (value!=std::uint32_t(rights)) {value=std::uint32_t(rights);++friends_.revision;}
                break;
            }
        }
    };
    callbacks.outgoing_block = [&]() -> std::optional<BlockEdit> {
        std::lock_guard lock(mutex_);
        if (block_out_.empty() || logout_) return {};
        auto edit=std::move(block_out_.front()); block_out_.pop_front(); return edit;
    };
    callbacks.block_list = [&](std::optional<std::vector<BlockEntry>> list) {
        std::lock_guard lock(mutex_);
        if (!list) {
            // The download failed: ask again, twice at most.
            if (!blocks_.loaded && block_requests_<3) {++block_requests_; block_out_.push_back(BlockEdit{});}
            return;
        }
        blocks_.entries=std::move(*list); blocks_.loaded=true; ++blocks_.revision;
        for (const auto& edit:std::exchange(block_early_,{})) {
            std::erase_if(blocks_.entries,[&](const BlockEntry& entry){return same_block(entry,edit.entry);});
            if (edit.kind==BlockEdit::Kind::add) blocks_.entries.push_back(edit.entry);
        }
    };
    callbacks.outgoing_avatar_search = [&]() -> std::optional<std::pair<Uuid,std::string>> {
        std::lock_guard lock(mutex_);
        if (!avatar_search_out_ || teleporting_ || logout_) return {};
        return std::exchange(avatar_search_out_,std::nullopt);
    };
    callbacks.avatar_search_reply = [&](AvatarPickerReply reply) {
        std::lock_guard lock(mutex_);
        if (reply.query!=avatar_search_.query) return;
        // Several replies may come for one search; each adds to what it found.
        for (auto& avatar:reply.avatars) if (std::none_of(avatar_search_.results.begin(),avatar_search_.results.end(),[&](const auto& known){return known.first==avatar.first;}))
            avatar_search_.results.push_back(std::move(avatar));
        avatar_search_.done=true;
    };
    callbacks.outgoing_directory_query = [&]() -> std::optional<DirectoryQuery> {
        std::lock_guard lock(mutex_);
        if (directory_out_.empty() || teleporting_ || logout_) return {};
        auto query=std::move(directory_out_.front()); directory_out_.pop_front(); return query;
    };
    callbacks.directory_reply = [&](DirectoryReply reply) { std::lock_guard lock(mutex_); directory_arrived(std::move(reply)); };
    callbacks.outgoing_directory_detail = [&]() -> std::optional<DirectoryDetailRequest> {
        std::lock_guard lock(mutex_);
        if (directory_details_out_.empty() || teleporting_ || logout_) return {};
        auto request=directory_details_out_.front(); directory_details_out_.pop_front(); return request;
    };
    callbacks.incoming_directory_detail = [&](DirectoryDetail detail) {
        std::lock_guard lock(mutex_);
        if (directory_details_in_.size()>=32) directory_details_in_.pop_front();
        directory_details_in_.push_back(std::move(detail));
    };
    callbacks.outgoing_dm = [&]() -> std::optional<DirectMessage> { std::lock_guard lock(mutex_); if (dm_out_.empty()) return {}; auto item=std::move(dm_out_.front()); dm_out_.pop_front(); return item; };
    callbacks.outgoing_group_chat = [&]() -> std::optional<GroupChatCommand> { std::lock_guard lock(mutex_); if (group_chat_out_.empty()) return {}; auto command=std::move(group_chat_out_.front()); group_chat_out_.pop_front(); return command; };
    callbacks.incoming_group_chat = [&](GroupChatEvent event) { std::lock_guard lock(mutex_); group_chat_arrived(std::move(event)); };
    callbacks.notification_sender_name=session_name_;
    callbacks.outgoing_notification = [&]() -> std::optional<NotificationResponse> { std::lock_guard lock(mutex_); if (notifications_out_.empty()) return {}; auto item=std::move(notifications_out_.front()); notifications_out_.pop_front(); return item; };
    callbacks.notification_sent = [&](std::uint64_t token,bool sent) { std::lock_guard lock(mutex_); notification_results_.emplace_back(token,sent); };
    callbacks.money_balance = [&](std::int32_t balance) { std::lock_guard lock(mutex_); money_balance_=balance; };
    callbacks.money_transaction = [&](MoneyTransaction item) {
        std::lock_guard lock(mutex_);
        if (money_transactions_.size()>=256) money_transactions_.pop_front();
        money_transactions_.push_back(std::move(item));
    };
    callbacks.incoming_notification = [&](Notification item) {
        {std::lock_guard lock(mutex_);note_entry_refused(item);}
        // Delivery diagnostics (inventory-errors.log): what arrives when something is bought or given.
        if (item.kind==Notification::Kind::inventory_offer || item.kind==Notification::Kind::information)
            inventory->log_error("delivery trace: notification kind "+std::to_string(int(item.kind))+" dialog "+std::to_string(item.dialog)+
                " asset "+std::to_string(item.asset_type)+" item "+inventory_uuid(item.item)+" from "+item.name+" ("+inventory_uuid(item.sender)+
                ") offline "+std::to_string(int(item.offline))+": "+item.message.substr(0,120));
        {
            // Inventory and friendship offers from someone or something blocked are declined unseen, as the reference
            // viewer does (a person's offered item goes to the Trash); the rest of what they send is dropped.
            std::unique_lock lock(mutex_);
            if (blocks_notification(item)) {
                lock.unlock();
                if (item.kind==Notification::Kind::inventory_offer || item.kind==Notification::Kind::friendship) {
                    NotificationResponse decline; decline.notification=item; decline.accept=false; decline.token=~std::uint64_t{0};
                    if (item.kind==Notification::Kind::inventory_offer && item.dialog==4) decline.folder=inventory->folder_for_asset(14).value_or(Uuid{});
                    respond_notification(std::move(decline));
                }
                return;
            }
        }
        if (item.kind==Notification::Kind::inventory_offer && item.dialog==4 && !item.offline) {
            InventoryUpdate update;
            const auto parent=inventory->folder_for_asset(item.asset_type).value_or(Uuid{});
            if (item.asset_type==8) update.folders.push_back({item.item,parent});
            else update.items.push_back({item.item,parent});
            inventory->observe_update(update);
        }
        if (item.dialog==39) friendship_accepted(item.sender);
        std::lock_guard lock(mutex_);
        if(item.membership_changed){agent_data_wanted_=true;changed_.notify_all();}
        if(item.kind==Notification::Kind::friendship_ended) {if(std::erase_if(friends_.entries,[&](const auto& entry){return entry.id==item.sender;}))++friends_.revision;}
        item.generation=generation; if (notifications_in_.size()>=1024) notifications_in_.pop_front(); notifications_in_.push_back(std::move(item)); };
    callbacks.incoming_dm = [&](DirectMessage item) { std::lock_guard lock(mutex_); if (blocks_text(item.peer)) return; if (dm_in_.size()>=1024) dm_in_.pop_front(); dm_in_.push_back(std::move(item)); };
    callbacks.outgoing_pick_edit=[&]() -> std::optional<PickEdit> {std::lock_guard lock(mutex_);if(pick_edits_out_.empty())return {};auto edit=std::move(pick_edits_out_.front());pick_edits_out_.pop_front();return edit;};
    callbacks.outgoing_pick=[&]() -> std::optional<std::pair<Uuid,Uuid>> {std::lock_guard lock(mutex_);if(picks_out_.empty())return {};auto item=picks_out_.front();picks_out_.pop_front();return item;};
    callbacks.incoming_pick=[&](AvatarPick item) {std::lock_guard lock(mutex_);if(picks_in_.size()>=32)picks_in_.pop_front();picks_in_.push_back(std::move(item));};
    callbacks.outgoing_agent_data=[&]() {std::lock_guard lock(mutex_);return std::exchange(agent_data_wanted_,false);};
    callbacks.outgoing_group_request=[&]() -> std::optional<GroupRequest> {std::lock_guard lock(mutex_);if(group_requests_out_.empty())return {};auto request=std::move(group_requests_out_.front());group_requests_out_.pop_front();return request;};
    callbacks.incoming_group_reply=[&](GroupReply reply) {std::lock_guard lock(mutex_);if(group_replies_in_.size()>=1024)group_replies_in_.pop_front();group_replies_in_.push_back(std::move(reply));};
    callbacks.outgoing_group_setting=[&]() -> std::optional<GroupSetting> {std::lock_guard lock(mutex_);if(group_settings_out_.empty())return {};auto setting=group_settings_out_.front();group_settings_out_.pop_front();return setting;};
    callbacks.outgoing_group_profile=[&]() -> std::optional<Uuid> {std::lock_guard lock(mutex_);if(groups_out_.empty())return {};auto group=groups_out_.front();groups_out_.pop_front();return group;};
    callbacks.incoming_group_profile=[&](GroupProfileImage item) {std::lock_guard lock(mutex_);if(groups_in_.size()>=128)groups_in_.pop_front();groups_in_.push_back(item);};
    callbacks.outgoing_profile = [&]() -> std::optional<Uuid> { if (profile_http) return {}; std::lock_guard lock(mutex_); if (profiles_out_.empty()) return {}; auto item=profiles_out_.front(); profiles_out_.pop_front(); return item; };
    callbacks.incoming_profile = [&](AvatarProfileImage item) { std::lock_guard lock(mutex_); if (profiles_in_.size()>=128) profiles_in_.pop_front(); profiles_in_.push_back(item); };
    callbacks.outgoing_region_name=[&]() -> std::optional<std::string> {std::lock_guard lock(mutex_);if(place_names_out_.empty())return {};auto name=place_names_out_.front();place_names_out_.pop_front();return name;};
    callbacks.outgoing_map=[&]() -> std::optional<CircuitCallbacks::MapRequest> {
        std::lock_guard lock(mutex_); if (map_out_.empty()) return {};
        auto request=map_out_.front(); map_out_.pop_front(); return request;
    };
    callbacks.outgoing_find_agent=[&]() -> std::optional<Uuid> {
        std::lock_guard lock(mutex_); if (find_out_.empty() || teleporting_ || logout_) return {};
        const auto peer=find_out_.front(); find_out_.pop_front(); return peer;
    };
    callbacks.incoming_find_agent=[&](AgentFound found) {
        std::lock_guard lock(mutex_); if (found.x<=0 && found.y<=0) return; // nowhere: not mappable after all
        friend_locations_[found.prey]={found.x,found.y,std::chrono::steady_clock::now()}; ++map_revision_;
    };
    callbacks.incoming_map_items=[&](MapItems items) {
        std::lock_guard lock(mutex_);
        // Grouped by the region each item is in; a reply replaces what the regions it names had.
        std::map<std::uint64_t,std::vector<MapItem>> by_region;
        for (auto& item:items.items) by_region[(std::uint64_t(item.x/256*256)<<32)|std::uint64_t(item.y/256*256)].push_back(std::move(item));
        auto& kept=map_items_[items.type];
        for (auto& [handle,list]:by_region) kept[handle]=std::move(list);
        ++map_revision_;
    };
    callbacks.incoming_regions=[&](const std::vector<MapRegion>& regions) {
        std::lock_guard lock(mutex_);
        for (const auto& region:regions) map_regions_[region.handle]=region;
        if (!regions.empty()) ++map_revision_;
        for (const auto& region:regions) for (auto it=place_pending_.begin();it!=place_pending_.end();) {
            if (!same_region_name(region.name,it->region)) {++it;continue;}
            if (region.access==255 || region.access==254) {
                LandmarkInfo reply;reply.asset=it->key;reply.error="This region is unavailable";
                if(landmark_info_in_.size()>=16)landmark_info_in_.pop_front();landmark_info_in_.push_back(std::move(reply));
            } else {it->handle=region.handle;place_handles_.push_back(*it);}
            it=place_pending_.erase(it);changed_.notify_all();
        }
    };
    callbacks.outgoing_parcel_request=[&]() -> std::optional<ParcelRequest> {
        std::lock_guard lock(mutex_); if (parcel_requests_out_.empty()) return {};
        auto request=parcel_requests_out_.front(); parcel_requests_out_.pop_front(); return request;
    };
    callbacks.outgoing_parcel_action=[&]() -> std::optional<ParcelAction> {
        std::lock_guard lock(mutex_); if (parcel_actions_out_.empty()) return {};
        auto action=std::move(parcel_actions_out_.front()); parcel_actions_out_.pop_front(); return action;
    };
    callbacks.incoming_parcel_reply=[&](ParcelReply reply) {
        std::lock_guard lock(mutex_);
        if (auto* highlight=std::get_if<ParcelHighlight>(&reply)) {
            if (!parcel_highlight_wanted_) return;
            auto& objects=parcel_highlight_.objects;
            if (highlight->reset) objects.clear();
            if (objects.size()<16384) objects.insert(objects.end(),highlight->objects.begin(),highlight->objects.end());
            ++parcel_highlight_.revision; return;
        }
        auto& land=about_land_;
        if (const auto* dwell=std::get_if<ParcelDwell>(&reply)) {if (dwell->local_id!=about_land_parcel_) return; land.dwell=dwell->dwell;}
        else if (auto* covenant=std::get_if<EstateCovenant>(&reply)) {
            // The notecard comes by a Transfer from the region's estate (process_covenant_reply's getEstateAsset).
            const bool fetch=covenant->covenant!=Uuid{} && (!land.covenant || land.covenant->covenant!=covenant->covenant || land.covenant_status);
            if (fetch && tasks_out_.size()<64) {
                TaskRequest request; request.kind=TaskRequest::Kind::covenant; request.asset.asset=covenant->covenant;
                tasks_out_.push_back(request); land.covenant_asset.reset(); land.covenant_status=0;
            }
            land.covenant=std::move(*covenant);
        }
        else if (auto* list=std::get_if<ParcelAccessList>(&reply)) {
            if (list->local_id!=about_land_parcel_) return;
            auto& target=list->flags&access_banned?land.banned:list->flags&access_allow_experience?land.experiences_allowed:
                         list->flags&access_block_experience?land.experiences_blocked:land.allowed;
            target=std::move(list->entries);
        }
        ++land.revision;
    };
    callbacks.outgoing_parcel_info=[&]() -> std::optional<Uuid> {std::lock_guard lock(mutex_);if(parcel_info_out_.empty())return {};auto parcel=parcel_info_out_.front();parcel_info_out_.pop_front();return parcel;};
    callbacks.incoming_parcel_info=[&](ParcelInfo item) {
        std::lock_guard lock(mutex_);
        if(directory_parcels_.erase(item.parcel)){if(directory_details_in_.size()>=32)directory_details_in_.pop_front();directory_details_in_.push_back(item);}
        const auto found=parcel_lookups_.find(item.parcel);if(found==parcel_lookups_.end())return;
        LandmarkInfo reply;reply.asset=found->second.asset;reply.position=found->second.position;reply.ok=true;reply.parcel=std::move(item);parcel_lookups_.erase(found);
        if(landmark_info_in_.size()>=16)landmark_info_in_.pop_front();landmark_info_in_.push_back(std::move(reply));
    };
    callbacks.entered = [&] {
        { std::lock_guard lock(mutex_); circuit_ready=true; chat_ready_=true; if (changing_region) teleporting_=false; if (std::exchange(arriving,false)) ++teleport_arrivals_; }
        changed_.notify_all(); try_online();
    };
    callbacks.logging_out = [&] { state(State::logging_out); };
    std::optional<std::string> kick_reason; callbacks.kicked = [&](std::string reason) { kick_reason = std::move(reason); };
    std::string circuit_report; simulators.ended=[&](std::string report) { circuit_report=std::move(report); };
    callbacks.camera = [&] { std::lock_guard lock(mutex_); return camera_; };
    callbacks.input = [&] {return agent_input(std::chrono::steady_clock::now());};
    callbacks.hide_group_title = [&] {return hide_group_title_.load();};
    callbacks.outgoing_animation_stop = [&]() -> std::optional<Uuid> {
        std::lock_guard lock(mutex_);
        if(animations_out_.empty() || teleporting_ || logout_) return {};
        const auto animation=animations_out_.front();animations_out_.pop_front();return animation;
    };
    callbacks.outgoing_stop_all = [&] {
        std::lock_guard lock(mutex_);
        if(!stop_all_out_ || teleporting_ || logout_) return false;
        stop_all_out_=false;return true;
    };
    callbacks.outgoing_animation_start = [&]() -> std::optional<Uuid> {
        std::lock_guard lock(mutex_);
        if (animations_start_out_.empty() || teleporting_ || logout_) return {};
        const auto animation=animations_start_out_.front(); animations_start_out_.pop_front(); return animation;
    };
    callbacks.outgoing_touch = [&]() -> std::optional<Touch> {
        std::lock_guard lock(mutex_);
        if(touches_out_.empty() || teleporting_ || logout_)return {};
        auto touch=touches_out_.front();touches_out_.pop_front();return touch;
    };
    callbacks.outgoing_edit = [&]() -> std::optional<ObjectEdit> {
        std::lock_guard lock(mutex_);
        if(edits_out_.empty() || teleporting_ || logout_)return {};
        auto edit=edits_out_.front();edits_out_.pop_front();return edit;
    };
    callbacks.outgoing_properties = [&](std::uint64_t region) -> std::optional<PropertyRequest> {
        std::lock_guard lock(mutex_);
        if(teleporting_ || logout_)return {};
        const auto found=std::find_if(property_requests_out_.begin(),property_requests_out_.end(),[&](const PropertyRequest& r){return r.region==region;});
        if(found==property_requests_out_.end())return {};
        auto request=std::move(*found);property_requests_out_.erase(found);return request;
    };
    callbacks.outgoing_task = [&]() -> std::optional<TaskRequest> {
        std::lock_guard lock(mutex_);
        if(tasks_out_.empty() || teleporting_ || logout_)return {};
        auto request=std::move(tasks_out_.front());tasks_out_.pop_front();return request;
    };
    callbacks.incoming_task = [&](TaskReply reply) {
        std::lock_guard lock(mutex_);
        if(logout_)return;
        if(reply.kind==TaskReply::Kind::covenant) {
            auto& land=about_land_;
            if(!land.covenant || land.covenant->covenant!=reply.item)return;
            if(reply.ok)land.covenant_asset=std::move(reply.text);else land.covenant_status=reply.status?reply.status:transfer_error;
            ++land.revision;return;
        }
        if(tasks_in_.size()>=256)tasks_in_.pop_front();
        tasks_in_.push_back(std::move(reply));
    };
    callbacks.incoming_properties = [&](std::vector<ObjectProperties> properties) {
        std::lock_guard lock(mutex_);
        if(teleporting_ || logout_)return;
        for(auto& item:properties) {
            if(properties_in_.size()>=4096)properties_in_.pop_front();
            properties_in_.push_back(std::move(item));
        }
    };
    callbacks.outgoing_group_names = [&]() -> std::vector<Uuid> {
        std::lock_guard lock(mutex_);
        std::vector<Uuid> ids;
        while(!group_names_out_.empty() && ids.size()<32){ids.push_back(group_names_out_.front());group_names_out_.pop_front();}
        return ids;
    };
    callbacks.incoming_agent_data = [&](AgentData data) {
        std::lock_guard lock(mutex_);
        agent_data_=std::move(data);agent_data_.known=true;
    };
    callbacks.incoming_group_names = [&](std::vector<std::pair<Uuid,std::string>> names) {
        std::lock_guard lock(mutex_);
        for(auto& [id,name]:names)if(group_names_.size()<2048)group_names_[id]=std::move(name);
    };
    callbacks.outgoing_avatar_names = [&]() -> std::vector<Uuid> {
        std::shared_ptr<AvatarNames> names;{std::lock_guard lock(mutex_);names=avatar_names_;}
        return names ? names->take_legacy(32) : std::vector<Uuid>{};
    };
    callbacks.incoming_avatar_names = [&](std::vector<LegacyName> replies) {
        std::shared_ptr<AvatarNames> names;{std::lock_guard lock(mutex_);names=avatar_names_;}
        if(names)for(const auto& reply:replies)names->set_legacy(reply.id,reply.first,reply.last);
    };
    callbacks.self_ground_sitting=[&](bool on){
        const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // We asked to sit: trust that until the simulator's animations show the sit once, or a few seconds pass.
        if(on){ground_sitting_=true;ground_sit_seen_=true;}
        else if(ground_sit_seen_.exchange(false) || now>=ground_sit_grace_)ground_sitting_=false;
    };
    callbacks.incoming_script_controls=[&](std::vector<ScriptControlChange> changes) {
        std::lock_guard lock(mutex_);
        for(const auto& change:changes) {
            auto& counts=change.pass ? controls_passed_ : controls_taken_;
            for(unsigned i=0;i<32;++i) if(change.controls&(1u<<i)) {
                if(change.take) counts[i]=std::uint16_t(std::min(counts[i]+1,0xffff));
                else if(counts[i]) --counts[i];
            }
        }
    };
    callbacks.outgoing_control_release=[&] {
        std::lock_guard lock(mutex_);
        if(!control_release_out_ || teleporting_ || logout_) return false;
        control_release_out_=false;return true;
    };
    callbacks.incoming_follow_cam=[&](FollowCamChange change) {
        std::lock_guard lock(mutex_);
        if(follow_cams_in_.size()>=256) follow_cams_in_.pop_front();
        follow_cams_in_.push_back(std::move(change));
    };
    callbacks.incoming_sit_response=[&](SitResponse response) {
        std::lock_guard lock(mutex_);
        if(sit_responses_in_.size()>=16) sit_responses_in_.pop_front();
        sit_responses_in_.push_back(response);
    };
    callbacks.outgoing_seat = [&](std::uint64_t region,bool primary,bool ready) -> std::optional<SeatCommand> {
        std::lock_guard lock(mutex_);
        if(teleporting_ || logout_ || !seat_out_)return {};
        if(std::chrono::steady_clock::now()-seat_out_time_>std::chrono::seconds(5)){seat_out_.reset();return {};}
        // The circuit drops a sit while it waits for the answer to one before; a script's waits its turn.
        if(seat_out_->forced && !seat_out_->stand && !seat_out_->ground && !ready)return {};
        if(seat_out_->ground || seat_out_->stand ? !primary : seat_out_->target.region!=region)return {};
        auto command=seat_out_;seat_out_.reset();return command;
    };
    callbacks.outgoing_commerce = [&]() -> std::optional<CommerceCommand> {
        std::lock_guard lock(mutex_);
        if(commerce_out_.empty() || teleporting_ || logout_)return {};
        auto command=std::move(commerce_out_.front());commerce_out_.pop_front();return command;
    };
    callbacks.incoming_parcel_overlay = [&](std::uint64_t region,ParcelOverlayChunk chunk) {
        // Four pieces make the grid: 1024 bytes each for a 256 m region (64 squares a side).
        const auto total=chunk.data.size()*4;
        const int grids=int(std::lround(std::sqrt(double(total))));
        if (grids<1 || std::size_t(grids)*std::size_t(grids)!=total || grids>256) return;
        std::lock_guard lock(mutex_);
        if (generation!=generation_ || logout_) return;
        auto& slot=parcel_overlays_[region];
        auto overlay=slot && slot->grids==grids ? std::make_shared<ParcelOverlay>(*slot) : std::make_shared<ParcelOverlay>();
        if (overlay->grids!=grids){overlay->grids=grids;overlay->cells.assign(total,0);overlay->region=region;}
        std::copy(chunk.data.begin(),chunk.data.end(),overlay->cells.begin()+std::ptrdiff_t(chunk.data.size())*chunk.sequence);
        overlay->revision=++parcel_overlay_revision_;slot=std::move(overlay);
        // Regions left behind keep theirs until there are too many; the farthest-back revision goes first.
        if (parcel_overlays_.size()>32) parcel_overlays_.erase(std::min_element(parcel_overlays_.begin(),parcel_overlays_.end(),
            [](const auto& a,const auto& b){return a.second->revision<b.second->revision;}));
    };
    callbacks.incoming_commerce = [&](CommerceQuote quote) {
        std::lock_guard lock(mutex_);
        if(teleporting_ || logout_)return;
        if(commerce_in_.size()>=32)commerce_in_.pop_front();
        commerce_in_.push_back(std::move(quote));
    };
    callbacks.outgoing_attachment = [&]() -> std::optional<AttachmentAction> {
        std::lock_guard lock(mutex_);
        if (attachments_out_.empty() || teleporting_ || logout_) return {};
        auto action=std::move(attachments_out_.front());attachments_out_.pop_front();return action;
    };
    // What came off the avatar leaves the outfit folder: every link to it is removed (ticket 0, nobody waits for it).
    callbacks.attachments_detached = [&](std::vector<Uuid> items) {
        std::lock_guard lock(mutex_);
        if (teleporting_ || logout_ || link_edits_.size()>=64) return;
        if (hold_detached_ && detached_in_.size()<256) {detached_in_.insert(detached_in_.end(),items.begin(),items.end());return;}
        OutfitLinkEdit edit;edit.remove=std::move(items);link_edits_.push_back(std::move(edit));
    };
    callbacks.received = [&] {last_packet_ticks_=std::chrono::steady_clock::now().time_since_epoch().count();};
    callbacks.counters = [&](const Traffic& traffic) {
        Event event; event.generation = generation; event.counters = true; event.traffic = traffic;
        { std::lock_guard lock(appearance_result_mutex); event.appearance_bootstrap=appearance_result; }
        event.capability_ready = cap_progress.ready.load(); event.capability_polls_started = cap_progress.polls_started.load();
        event.capability_polls_completed = cap_progress.polls_completed.load(); event.capability_events = cap_progress.events.load();
        event.material_overrides=cap_progress.material_overrides.load(); event.malformed_overrides=cap_progress.malformed_overrides.load(); emit(std::move(event));
    };
    { std::lock_guard lock(mutex_); circuit_active_ = true; }
    CircuitResult result;
    try {
        result = run_simulators(accepted->identity,accepted->simulator_ip,accepted->simulator_port,circuit_stop.get_token(),logout_,callbacks,simulators);
    } catch (...) {
        for (auto& [id,neighbor]:neighbor_caps) neighbor.thread.request_stop();
        neighbor_caps.clear(); retired_caps.clear();
        { std::lock_guard lock(mutex_); circuit_active_ = false; ground_sitting_=false; chat_ready_=false; chat_out_.clear(); animations_out_.clear(); animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); tasks_out_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); }
        changed_.notify_all();
        throw;
    }
    { std::lock_guard lock(mutex_); circuit_active_ = false; ground_sitting_=false; chat_ready_=false; chat_out_.clear(); animations_out_.clear(); animations_start_out_.clear(); touches_out_.clear(); edits_out_.clear(); properties_in_.clear(); property_requests_out_.clear(); physics_in_.clear(); seat_out_.reset(); commerce_out_.clear(); commerce_in_.clear(); attachments_out_.clear(); outfit_reorder_request_.reset();outfit_reorder_result_.reset();outfit_reorder_busy_=false;
      if (landmark_busy_) {landmark_busy_=false;landmark_out_.reset();landmark_result_=LandmarkResult{false,"Connection changed before the landmark could be confirmed. Check Favorites before retrying."};} }
    changed_.notify_all();
    for (auto& [id,neighbor]:neighbor_caps) neighbor.thread.request_stop();
    neighbor_caps.clear(); retired_caps.clear();
    notification_worker.request_stop(); notification_worker.join();
    group_chat_worker.request_stop(); group_chat_worker.join();
    { std::lock_guard lock(mutex_); notification_accept_cap_=false;notification_decline_cap_=false;friendship_accept_cap_=false;friendship_decline_cap_=false;experience_cap_=false; while (!notification_http_out_.empty()) {notification_results_.emplace_back(notification_http_out_.front().token,false);notification_http_out_.pop_front();} while (!notifications_out_.empty()) {notification_results_.emplace_back(notifications_out_.front().token,false);notifications_out_.pop_front();} }
    terrain_worker.request_stop(); terrain_worker.join();
    inventory_worker.request_stop(); inventory_worker.join();
    outfit_worker.request_stop(); outfit_worker.join();
    names_worker.request_stop(); names_worker.join();
    profile_worker.request_stop(); profile_worker.join();
    appearance_worker.request_stop(); appearance_worker.join();
    caps.request_stop(); caps.join();
    capability_event();
    if (stop.stop_requested()) { state(State::offline); return; }
    if (result==CircuitResult::teleported && destination && !overflow && !cap_failed && !logout_) {
        accepted->simulator_ip=std::move(destination->address); accepted->simulator_port=destination->port;
        accepted->url=parse_https_url_utf8(destination->seed);
        {
            std::lock_guard lock(mutex_);
            generation=++generation_; asset_stop_.request_stop(); asset_stop_=std::stop_source{};
            parcel_music_.reset();
            mesh_endpoint_.reset(); texture_endpoint_.reset(); legacy_material_endpoint_.reset(); legacy_material_regions_.clear(); update_script_endpoint_.reset(); update_agent_script_endpoint_.reset(); update_notecard_task_endpoint_.reset(); update_notecard_agent_endpoint_.reset();
            update_settings_task_endpoint_.reset(); update_settings_agent_endpoint_.reset(); region_rights_.reset();
            modify_material_endpoint_.reset(); object_media_endpoint_.reset(); parcel_properties_endpoint_.reset(); experience_info_endpoint_.reset(); find_experience_endpoint_.reset(); environment_endpoints_.reset(); remote_parcel_endpoint_.reset(); land_resources_endpoint_.reset(); object_cost_endpoint_.reset(); create_task_item_endpoint_.reset(); simulator_features_endpoint_.reset(); script_definitions_endpoint_.reset();
            mesh_capability_flags_=0; legacy_material_capability_flags_=0; camera_.reset(); input_.reset();
        }
        changing_region=arriving=true;
        continue;
    }
    bool teleport_pending;
    { std::lock_guard lock(mutex_); teleport_pending=teleporting_; }
    if (teleport_pending && !logout_) teleport_result("The connection was lost while teleporting.");
    if (logout_ && result==CircuitResult::teleported) { state(State::offline); return; }
    if (overflow) { state(State::failed,Failure::world_overflow); return; }
    if (cap_failed) { state(State::failed,Failure::capability); return; }
    if (result == CircuitResult::logged_out) { state(State::offline); return; }
    const auto failure = result == CircuitResult::timeout ? Failure::timeout : (result == CircuitResult::disconnected || result==CircuitResult::simulator_disabled) ? Failure::disconnected :
                         result == CircuitResult::protocol ? Failure::protocol : Failure::network;
    { Event event; event.generation = generation; event.state = State::failed; event.failure = failure; event.disconnect_reason = std::move(kick_reason);
      event.failure_detail=std::move(circuit_report);
      {
          const auto now=std::chrono::steady_clock::now();
          std::lock_guard lock(queue_log_mutex);
          event.failure_detail+="; event queue: "+std::to_string(cap_progress.polls_started.load())+" polls started, "+std::to_string(cap_progress.polls_completed.load())+" completed, last "+std::to_string(cap_progress.poll_ms.load())+" ms";
          event.failure_detail+="; event queue (circuit, message, when):";
          for (const auto& entry:queue_log) {
              char when[64];
              if (entry.count>1) std::snprintf(when,sizeof when," x%u from %.1f to %.1f s ago",entry.count,std::chrono::duration<double>(now-entry.first).count(),std::chrono::duration<double>(now-entry.last).count());
              else std::snprintf(when,sizeof when," %.1f s ago",std::chrono::duration<double>(now-entry.first).count());
              event.failure_detail+=" "+std::to_string(entry.source)+" "+entry.name+when+',';
          }
      }
      emit(std::move(event)); }
    return;
    }
}

}
