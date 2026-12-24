#include "session_circuit.h"
#include "world.h"
#include "attachment_restore.h"
#include "task_inventory.h"
#include "io_counters.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <coroutine>
#include <memory>
#include <utility>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

namespace prism::session {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Winsock {
    bool ready = false;
    Winsock() { WSADATA data{}; ready = WSAStartup(MAKEWORD(2,2),&data) == 0; }
    ~Winsock() { if (ready) WSACleanup(); }
};
struct Socket {
    SOCKET value = INVALID_SOCKET;
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
};
// Whether an AgentUpdate differs enough from the last one sent to go out before its once-a-second turn: the previous
// viewer's thresholds (1 cm of camera travel, 0.2 degrees of camera turn, about 2.5 degrees of body turn).
bool agent_update_due(const std::optional<AgentInput>& last,const AgentInput& input,bool follow_up)
{
    if(!last || follow_up || input.controls!=last->controls || input.hide_title!=last->hide_title)return true;
    const auto apart=[](const Vec3& a,const Vec3& b){const float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];return std::sqrt(x*x+y*y+z*z);};
    const auto& q=input.body_rotation;const auto& r=last->body_rotation;
    return apart(input.camera.position,last->camera.position)>.01f || apart(input.camera.at,last->camera.at)>.2f*3.14159265f/180.f ||
        std::abs(q[0]*r[0]+q[1]*r[1]+q[2]*r[2]+q[3]*r[3])<.9997f || input.camera.draw_distance!=last->camera.draw_distance;
}
bool zero_coded(MessageId message)
{
    if(task_zero_coded(message))return true;
    if(message==MessageId{Frequency::medium,5} || message==MessageId{Frequency::low,102} ||
       message==MessageId{Frequency::low,311} || message==MessageId{Frequency::low,313} ||
       message==MessageId{Frequency::low,261} || message==MessageId{Frequency::medium,2} ||
       message==MessageId{Frequency::low,110} || message==MessageId{Frequency::low,111} || message==MessageId{Frequency::low,291} ||
       message==MessageId{Frequency::medium,1} || message==MessageId{Frequency::low,95} || message==MessageId{Frequency::low,100} ||
       message==MessageId{Frequency::low,101} || message==MessageId{Frequency::low,105} || message==MessageId{Frequency::low,106} ||
       message==MessageId{Frequency::low,107} || message==MessageId{Frequency::low,108} || message==MessageId{Frequency::low,94} ||
       message==MessageId{Frequency::low,97} || message==MessageId{Frequency::low,98} || message==MessageId{Frequency::low,99} ||
       message==MessageId{Frequency::low,90})return true;
    return message == MessageId{Frequency::high,4} || message == MessageId{Frequency::high,6} ||
           message == MessageId{Frequency::medium,3} || message == MessageId{Frequency::low,81} ||
           message == MessageId{Frequency::low,149} || message == MessageId{Frequency::low,396} || message == MessageId{Frequency::low,80} ||
           message == MessageId{Frequency::low,117} || message == MessageId{Frequency::low,118} || message == MessageId{Frequency::low,254} ||
           message == MessageId{Frequency::low,191} || message == MessageId{Frequency::low,268} || message == MessageId{Frequency::low,275} || message == MessageId{Frequency::low,65} || message == MessageId{Frequency::low,305} || message == MessageId{Frequency::low,269};
}

struct CircuitIo {
    SOCKET socket=INVALID_SOCKET;
    sockaddr_in remote{};
    std::span<const std::uint8_t> packet;
    // For the failure record: the last packet that arrived and why the circuit stopped.
    Clock::time_point last_in{}; std::uint64_t packets_in=0; MessageId last_message{Frequency::high,0}; const char* ended=""; bool logout_unanswered=false;
};

class Circuit {
public:
    struct promise_type {
        CircuitResult result=CircuitResult::cancelled;
        std::exception_ptr error;
        Circuit get_return_object() {return Circuit{std::coroutine_handle<promise_type>::from_promise(*this)};}
        std::suspend_always initial_suspend() noexcept {return {};}
        std::suspend_always final_suspend() noexcept {return {};}
        void return_value(CircuitResult value) noexcept {result=value;}
        void unhandled_exception() noexcept {error=std::current_exception();}
    };
    Circuit(const Circuit&)=delete;
    Circuit(Circuit&& other) noexcept : task_(std::exchange(other.task_,{})) {}
    ~Circuit() {if (task_) task_.destroy();}
    void step() {
        task_.resume();
        if (task_.promise().error) std::rethrow_exception(task_.promise().error);
    }
    bool done() const {return task_.done();}
    CircuitResult result() const {return task_.promise().result;}
private:
    explicit Circuit(std::coroutine_handle<promise_type> task):task_(task) {}
    std::coroutine_handle<promise_type> task_;
};


Circuit poll_circuit(const CircuitIdentity& identity, std::string_view address, std::uint16_t port,
                          std::stop_token stop, const std::atomic_bool& logout, const CircuitCallbacks& callbacks,
                          CircuitTiming timing, CircuitIo& io,std::optional<std::uint64_t> known_region)
{
    if (stop.stop_requested()) co_return CircuitResult::cancelled;
    if (address.empty() || address.size() > 15 || !port || timing.entry_timeout <= 0ms ||
        timing.idle_timeout <= 0ms || timing.logout_timeout <= 0ms) co_return CircuitResult::protocol;
    ReliableWindow reliable;
    Traffic traffic;
    std::uint32_t next_sequence = 1, circuit_sequence = 0;
    bool circuit_acked = false, region_ready = false, movement_ready = false, entered = false, logging_out = false;
    std::uint64_t region_handle = known_region.value_or(0), next_miss = 1;
    const auto is_primary=[&]{return !callbacks.primary || callbacks.primary();};
    std::optional<world::FullObject> child_self;
    std::string region_name;
    std::optional<TeleportDestination> teleport;
    bool teleport_sent=false;
    auto teleport_started=Clock::now();
    struct Miss { std::uint32_t id; std::uint64_t token; Clock::time_point due; };
    struct MissState { std::uint64_t token; std::uint32_t sequence; };
    struct Buffered {
        std::uint32_t sequence;
        std::variant<world::FullObject,world::Motion,world::CacheProbe,RemovedObject,material::OverrideUpdate,avatar::Appearance,avatar::Animations,avatar::LookAt> value;
    };
    struct Known {
        std::uint32_t description=0,latest=0,parent=0;
        Uuid global{};std::optional<Uuid> item;
        bool avatar=false;
        std::uint64_t order=0; // when it was first seen, against the others
    };
    std::uint64_t arrivals=0;
    std::unordered_map<std::uint32_t,Known> known;
    std::unordered_map<std::uint32_t,MissState> misses;
    std::deque<Miss> requests;
    std::vector<Buffered> before_movement;
    Vec3 camera{};
    const auto start = Clock::now();
    AttachmentRestoreQueue attachments;
    bool restore_reported=false;
    auto restore_since=start; // when the outfit's attachment list arrived
    std::map<Uuid,std::pair<AttachmentAction,Clock::time_point>> attachment_pending;
    // Attachments the simulator removed from the agent's avatar, by inventory item, and when. They are reported
    // (callbacks.attachments_detached) once the avatar has stayed in the region 5 s without them. An avatar that leaves
    // the region loses its attachments here too, and that reports nothing.
    std::map<Uuid,Clock::time_point> attachment_removed;
    // Objects taken off for sharing an inventory item with another on the avatar.
    std::set<std::uint32_t> twins_detached;
    std::optional<std::pair<LandmarkRequest,Clock::time_point>> landmark_pending;
    // An asset upload in flight: its request, then the Xfer of its data once the simulator asks for it.
    struct Upload {AssetUpload asset;std::optional<std::uint64_t> xfer;std::uint32_t sent=0;Clock::time_point started;};
    std::optional<Upload> upload;
    std::set<Uuid> attachment_probed;
    std::uint32_t self_local=0;
    // The region leaves an avatar it has just placed a little above where it comes to rest (2.5 cm measured, nearly
    // 10 cm seen once), asleep, until its controls change or something touches it: the first HUD click dropped it.
    // One stop control wakes it, so it stands at its resting height from the start. Armed on arriving, after a
    // teleport within the region, and when the region changes the avatar's size.
    std::optional<Clock::time_point> settle_due;float self_size=0;
    auto attachment_changed=start,twins_checked=start;
    auto last_in = start, last_camera = start, last_counters = start, logout_start = start;
    const auto prejump=*parse_uuid("7a4e87fe-de39-6fcb-6223-024b00893244");
    bool prejump_active=false;
    std::optional<std::uint32_t> self_animation_sequence;
    // The agent's signaled animations with the object that started each, and stops the viewer owes the simulator.
    std::vector<std::pair<Uuid,Uuid>> self_playing;
    std::deque<Uuid> owed_stops;
    std::optional<Uuid> region_id;
    bool stand_after_stops=false;
    const auto do_not_disturb=*parse_uuid("efcf670c-2d18-8128-973a-034ebc806b67"),standing=*parse_uuid("2408fe9e-df1d-1d7d-f4ff-1384fa7b350f");
    const auto owe_stop=[&](const Uuid& animation) {
        if(owed_stops.size()<256 && std::find(owed_stops.begin(),owed_stops.end(),animation)==owed_stops.end())owed_stops.push_back(animation);
    };
    // Like the previous viewer, stop what an object animated once the agent leaves it or it disappears;
    // seat scripts often cannot stop their animations after the avatar stands.
    const auto stop_sourced=[&](const std::set<Uuid>& sources) {
        for(const auto& [animation,source]:self_playing)if(source!=Uuid{} && source!=identity.agent && sources.contains(source))owe_stop(animation);
    };
    std::optional<bool> sent_running;
    std::uint32_t sent_controls=0;std::array<float,4> sent_body{0,0,0,1};
    // The last AgentUpdate sent, when, and whether a change of controls is owed a second one (agent_update_due).
    std::optional<AgentInput> last_update;auto last_update_sent=start;bool update_follow_up=false;
    auto last_ping=start;std::uint8_t ping_id=0;Clock::time_point ping_sent{};
    auto last_request = start-100ms, last_script_reply = start-100ms;
    auto queue_miss = [&](std::uint32_t id, std::uint32_t sequence) {
        if (const auto pending = misses.find(id); pending != misses.end()) {
            if (world::newer(sequence,pending->second.sequence)) pending->second.sequence = sequence;
            return true;
        }
        // A bound on what a simulator can make this hold. It names objects far faster than it then
        // describes them, so the bound is every object a region's cache can keep, not a few seconds' worth.
        constexpr std::size_t miss_limit=world::ObjectCache::region_entries;
        if (misses.size() >= miss_limit || requests.size() >= 2*miss_limit) return false;
        const auto token = next_miss++; misses.emplace(id,MissState{token,sequence}); requests.push_back({id,token,Clock::now()}); return true;
    };
    // Region whose persistent object cache this circuit reads and fills (set at handshake).
    std::optional<Uuid> cache_region;
    // Cache hits waiting to be described (the probe and its packet's sequence), and the order they came in. A
    // region names its objects far faster than the world builds them, and a hit needs nothing more from the
    // simulator, so hits are replayed as the session takes them (callbacks.world_room) while the circuit goes on
    // reading the socket. The reference viewer likewise creates its cached objects a few a frame
    // (LLViewerRegion::createVisibleObjects). Delivered all at once they held this thread on the session's queue,
    // 30 s behind the simulator's acknowledgements, until the circuit timed out.
    std::unordered_map<std::uint32_t,std::pair<world::CacheProbe,std::uint32_t>> replays;
    std::deque<std::uint32_t> replay_order;
    auto last_cache_flush=start;
    struct CacheFlush {
        const CircuitCallbacks& callbacks;
        ~CacheFlush() {if (callbacks.object_cache) try {callbacks.object_cache->flush();} catch (...) {}}
    } cache_flush{callbacks};
    std::function<bool(Buffered)> deliver_cached;
    auto deliver = [&](Buffered item) {
        if (auto* full = std::get_if<world::FullObject>(&item.value)) {
            if (full->region != region_handle) return true;
            const auto previous = known.find(full->local_id);
            if (previous == known.end() && known.size() >= world::World::object_limit) return false;
            const bool current=previous==known.end() || world::newer(full->sequence,previous->second.description);
            if (previous == known.end()) {known[full->local_id] = Known{full->sequence,full->sequence};known[full->local_id].order=++arrivals;}
            else {
                if (world::newer(full->sequence,previous->second.description)) previous->second.description = full->sequence;
                if (world::newer(full->sequence,previous->second.latest)) previous->second.latest = full->sequence;
            }
            if (current) {
                auto& record=known.at(full->local_id);
                if (full->pcode==0x2f && full->global_id==identity.agent) {
                    self_local=full->local_id;
                    if (self_size!=full->scale[2]) {self_size=full->scale[2];settle_due=Clock::now()+2s;}
                }
                if (full->local_id==self_local && record.parent!=0 && full->parent_id==0) {
                    std::set<Uuid> seat;
                    for (const auto& [local,entry]:known) if (local==record.parent || entry.parent==record.parent) seat.insert(entry.global);
                    stop_sourced(seat);
                }
                const auto inventory=full->attachment_item ? full->attachment_item : record.global==full->global_id ? record.item : std::nullopt;
                if ((full->parent_id==self_local || record.parent==self_local) &&
                    (record.parent!=full->parent_id || record.item!=inventory || record.global!=full->global_id)) attachment_changed=Clock::now();
                record.parent=full->parent_id;record.item=inventory;record.global=full->global_id;record.avatar=full->pcode==0x2f;
            }
            const auto pending = misses.find(full->local_id);
            if (pending != misses.end() && (full->sequence == pending->second.sequence ||
                                          world::newer(full->sequence,pending->second.sequence))) misses.erase(pending);
            if (full->global_id==identity.agent && !is_primary()) {
                if (current) child_self=std::move(*full);
            } else if (callbacks.world) callbacks.world(std::move(*full),item.sequence);
        } else if (auto* motion = std::get_if<world::Motion>(&item.value)) {
            if (motion->region != region_handle) return true;
            const auto previous = known.find(motion->local_id);
            if (previous == known.end()) {
                if (!motion->avatar && !queue_miss(motion->local_id,motion->sequence)) return false;
            } else if (world::newer(motion->sequence,previous->second.latest)) previous->second.latest = motion->sequence;
            if (callbacks.world) callbacks.world(std::move(*motion),item.sequence);
        } else if (auto* probe = std::get_if<world::CacheProbe>(&item.value)) {
            if (probe->region != region_handle) return true;
            const auto previous = known.find(probe->local_id);
            if (previous == known.end() || world::newer(probe->sequence,previous->second.description)) {
                // A matching CRC means the cached block is exactly the simulator's current object.
                if (cache_region && callbacks.world_room) {
                    if (callbacks.object_cache->has(*cache_region,probe->local_id,probe->crc)) {
                        const auto [held,fresh]=replays.try_emplace(probe->local_id,*probe,item.sequence);
                        if (fresh) replay_order.push_back(probe->local_id);
                        else if (world::newer(probe->sequence,held->second.first.sequence)) held->second={*probe,item.sequence};
                        return true;
                    }
                    replays.erase(probe->local_id); // a held hit is for an older version
                    ++traffic.object_cache_misses;
                } else if (cache_region) {
                    if (auto block=callbacks.object_cache->find(*cache_region,probe->local_id,probe->crc)) {
                        block->update_flags=probe->update_flags;
                        if (auto cached=world::decode_cached(probe->region,probe->sequence,*block)) {
                            ++traffic.object_cache_hits;
                            return deliver_cached(Buffered{item.sequence,std::move(*cached)});
                        }
                    }
                    ++traffic.object_cache_misses;
                }
                if (!queue_miss(probe->local_id,probe->sequence)) return false;
            }
        } else if (auto* override_value=std::get_if<material::OverrideUpdate>(&item.value)) {
            override_value->region=region_handle; override_value->sequence=item.sequence;
            if (callbacks.world) callbacks.world(std::move(*override_value),item.sequence);
        } else if (auto* appearance=std::get_if<avatar::Appearance>(&item.value)) {
            appearance->region=region_handle;
            if (callbacks.world) callbacks.world(std::move(*appearance),item.sequence);
        } else if (auto* animations=std::get_if<avatar::Animations>(&item.value)) {
            animations->region=region_handle;
            if(animations->id==identity.agent && (!self_animation_sequence || world::newer(item.sequence,*self_animation_sequence))) {
                self_animation_sequence=item.sequence;
                self_playing.clear();
                for (std::size_t i=0;i<animations->playing.size();++i)
                    self_playing.push_back({animations->playing[i].id,i<animations->sources.size() ? animations->sources[i] : Uuid{}});
                if(callbacks.self_ground_sitting)callbacks.self_ground_sitting(std::any_of(animations->playing.begin(),animations->playing.end(),
                    [&](const auto& animation){return avatar::is_ground_sit(animation.id);}));
                prejump_active=std::any_of(animations->playing.begin(),animations->playing.end(),
                    [&](const auto& animation){return animation.id==prejump;});
            }
            if (callbacks.world) callbacks.world(std::move(*animations),item.sequence);
        } else if(auto* look=std::get_if<avatar::LookAt>(&item.value)) {
            look->region=region_handle;
            if(look->target==Uuid{}) {look->position[0]-=double(region_handle>>32);look->position[1]-=double(region_handle&0xffffffff);}
            if(callbacks.world)callbacks.world(std::move(*look),item.sequence);
        } else {
            const auto id = std::get<RemovedObject>(item.value).local_id;
            const auto old_self=self_local;
            const auto previous = known.find(id);
            if (previous != known.end() && world::newer(item.sequence,previous->second.latest)) {
                if (previous->second.parent==self_local) {
                    attachment_changed=Clock::now();
                    // A temporary attachment is its own item, and no folder lists it.
                    const auto& gone=previous->second;
                    if (self_local && id!=self_local && gone.item && *gone.item!=Uuid{} && *gone.item!=gone.global) attachment_removed[*gone.item]=attachment_changed;
                }
                if (id!=self_local) stop_sourced({previous->second.global});
                twins_detached.erase(id);
                known.erase(previous);if (id==self_local) {self_local=0;child_self.reset();attachment_removed.clear();}
            }
            const auto pending = misses.find(id);
            if (pending != misses.end() && world::newer(item.sequence,pending->second.sequence)) misses.erase(pending);
            if (const auto held=replays.find(id);held!=replays.end() && world::newer(item.sequence,held->second.first.sequence)) replays.erase(held);
            if (callbacks.world && id!=old_self) callbacks.world(RemovedObject{id},item.sequence);
        }
        return true;
    };
    deliver_cached=deliver;
    auto receive = [&](Buffered item) {
        if (known_region || entered || movement_ready) return deliver(std::move(item));
        if (before_movement.size() >= 8192) return false;
        before_movement.push_back(std::move(item)); return true;
    };
    // Which of the checks below ended the circuit, for the session evidence.
    const auto protocol_failure = [&](unsigned line) { traffic.protocol_site=line; return CircuitResult::protocol; };
    std::unordered_map<std::uint32_t,std::uint64_t> notification_acks;
    std::set<std::uint32_t> inventory_move_acks;
    TaskDownloads tasks;
    BlockListDownload block_download;
    struct MoveAckGuard {
        const std::set<std::uint32_t>& pending;
        const CircuitCallbacks& callbacks;
        ~MoveAckGuard() { if (!pending.empty() && callbacks.inventory_move_sent) callbacks.inventory_move_sent(false); }
    } move_ack_guard{inventory_move_acks,callbacks};
    struct NotificationAckGuard {
        std::unordered_map<std::uint32_t,std::uint64_t>& pending;
        const CircuitCallbacks& callbacks;
        ~NotificationAckGuard() { if (callbacks.notification_sent) for (const auto& [sequence,token]:pending) callbacks.notification_sent(token,false); }
    } notification_ack_guard{notification_acks,callbacks};
    auto send_wire = [&](std::span<const std::uint8_t> wire) {
        if (sendto(io.socket,reinterpret_cast<const char*>(wire.data()),int(wire.size()),0,
                   reinterpret_cast<const sockaddr*>(&io.remote),sizeof(io.remote)) != int(wire.size())) return false;
        ++traffic.packets_out;counters::add(counters::io.udp_packets_out,1);counters::add(counters::io.udp_out,wire.size()); return true;
    };
    auto send_packet = [&](Packet packet) {
        packet.sequence = next_sequence++;
        auto wire = encode_packet(packet,zero_coded(packet.message));
        if (!wire || !send_wire(*wire)) return false;
        if (packet.reliable && !reliable.track(packet.sequence,std::move(*wire),Clock::now())) return false;
        return true;
    };
    if (stop.stop_requested()) co_return CircuitResult::cancelled;
    circuit_sequence = next_sequence;
    if (!send_packet(use_circuit(identity))) co_return CircuitResult::network;
    bool handed_off_or_closed=false;
    // A cancelled or failed circuit still needs to release the simulator's session.
    struct Disconnect {
        std::function<void()> close;
        ~Disconnect() {try {close();} catch (...) {}}
    } disconnect{[&] {
        if (is_primary() && !logging_out && !handed_off_or_closed) send_packet(logout_request(identity));
        Packet close; close.message={Frequency::low,0xfffd}; send_packet(std::move(close));
        traffic.pending_misses=std::uint32_t(misses.size()); traffic.known_objects=std::uint32_t(known.size());
        if (is_primary() && callbacks.counters) callbacks.counters(traffic);
    }};
    auto acknowledge = [&](std::uint32_t sequence) {
        reliable.acknowledge(sequence);
        if (inventory_move_acks.erase(sequence) && inventory_move_acks.empty() && callbacks.inventory_move_sent)
            callbacks.inventory_move_sent(true);
        if (auto it=notification_acks.find(sequence);it!=notification_acks.end()) { if (callbacks.notification_sent) callbacks.notification_sent(it->second,true); notification_acks.erase(it); }
        if (sequence == circuit_sequence) {circuit_acked = true;traffic.entry_flags|=1;}
    };
    auto finish_teleport = [&](std::string reason) {
        teleport.reset(); teleport_sent=false;
        if (callbacks.teleport_result) callbacks.teleport_result(std::move(reason));
    };
    bool movement_sent = false;
    std::optional<std::uint32_t> balance_sequence;
    std::optional<Touch> held_touch;auto last_touch=Clock::now();
    auto sit_deadline=Clock::time_point{};
    const auto release_touch=[&]() {
        if(!held_touch)return true;
        auto end=*held_touch;held_touch.reset();end.phase=Touch::Phase::end;
        const auto object=known.find(end.local_id);
        if(object==known.end() || object->second.global!=end.object)return true;
        auto packet=object_touch(identity,end);return packet && send_packet(std::move(*packet));
    };
    bool was_primary=false;
    auto completion=CircuitResult::logged_out;
    while (!stop.stop_requested()) {
        co_await std::suspend_always{};
        const bool primary=is_primary();
        const bool crossing=callbacks.crossing_requested && callbacks.crossing_requested();
        if (was_primary && !primary) {
            if (!release_touch()) co_return CircuitResult::network;
            movement_ready=false; movement_sent=false; sent_running.reset();
            sit_deadline={};
            teleport.reset(); teleport_sent=false;
        }
        was_primary=primary;
        if (!primary && !crossing) movement_sent=false;
        const auto now = Clock::now();
        const bool idle=entered && now-last_in >= timing.idle_timeout, unacknowledged=reliable.failed();
        const bool timed_out=(!entered && now-start >= timing.entry_timeout) || idle || unacknowledged;
        if (timed_out && !logging_out) io.ended=unacknowledged ? "reliable packets went unacknowledged" : idle ? "no packets within the idle timeout" : "region entry did not complete";
        if (!logging_out && timed_out && !primary) co_return CircuitResult::timeout;
        if (primary && !logging_out && (logout.load() || timed_out)) {
            if(!release_touch())co_return CircuitResult::network;
            completion=logout.load() ? CircuitResult::logged_out : CircuitResult::timeout;
            reliable=ReliableWindow{};
            if (!send_packet(logout_request(identity))) co_return CircuitResult::network;
            logging_out = true; logout_start = now;
            if (completion==CircuitResult::logged_out && callbacks.logging_out) callbacks.logging_out();
        }
        if (logging_out && now-logout_start >= timing.logout_timeout) {io.logout_unanswered=true;co_return CircuitResult::timeout;}
        if (primary && entered && !logging_out) {
            if (callbacks.outgoing_region_name && reliable.pending()<96)
                if (const auto name=callbacks.outgoing_region_name()) if (!send_packet(map_name_request(identity,*name))) co_return CircuitResult::network;
            if (callbacks.outgoing_map)
                for (unsigned count=0;count<4 && reliable.pending()<64;++count) {
                    const auto map=callbacks.outgoing_map();if (!map) break;
                    if (!send_packet(!map->name.empty() ? map_name_request(identity,map->name) : map->items ? map_item_request(identity,map->type,map->handle) : map_block_request(identity,map->min_x,map->max_x,map->min_y,map->max_y))) co_return CircuitResult::network;
                }
            if (callbacks.outgoing_find_agent && reliable.pending()<64)
                if (const auto prey=callbacks.outgoing_find_agent()) if (!send_packet(find_agent_request(identity,*prey))) co_return CircuitResult::network;
            if (!teleport && callbacks.outgoing_teleport && reliable.pending()<96) {
                teleport=callbacks.outgoing_teleport();
                if (teleport) {
                    if(!release_touch())co_return CircuitResult::network;
                    sit_deadline={};
                    teleport_started=now;
                    // The region's handle, when it is not to be looked up by its name.
                    const bool place=!teleport->lure && !teleport->landmark;
                    const std::uint64_t handle=!place ? 0 : teleport->handle ? *teleport->handle : same_region_name(teleport->region,region_name) ? region_handle : 0;
                    teleport_sent=!place || handle;
                    if (auto refused=callbacks.teleport_refused ? callbacks.teleport_refused(handle,teleport->position) : std::string{}; !refused.empty()) finish_teleport(std::move(refused));
                    else if (!send_packet(teleport->lure ? teleport_lure_request(identity,*teleport->lure) : teleport->landmark ? teleport_landmark_request(identity,*teleport->landmark) :
                                     teleport_sent ? teleport_location_request(identity,handle,teleport->position,teleport->look_at) :
                                                     map_name_request(identity,teleport->region))) co_return CircuitResult::network;
                }
            }
            if (callbacks.teleport_finish) if (auto destination=callbacks.teleport_finish()) {
                if (teleport && teleport_sent) {
                    if (callbacks.handoff) callbacks.handoff(std::move(*destination));
                    handed_off_or_closed=true;
                    if (is_primary() && callbacks.counters) callbacks.counters(traffic);
                    co_return CircuitResult::teleported;
                }
            }
            if (callbacks.teleport_failed) if (auto reason=callbacks.teleport_failed(); reason && teleport) {
                finish_teleport(std::move(*reason));
            }
            if (teleport && now-teleport_started>=(teleport_sent ? timing.teleport_timeout : timing.lookup_timeout)) {
                if (teleport_sent && !send_packet(teleport_cancel(identity))) co_return CircuitResult::network;
                finish_teleport(teleport_sent ? "The teleport timed out. Please try again." : "The destination region could not be found.");
            }
        }
        if(held_touch && now-last_touch>=750ms && !release_touch())co_return CircuitResult::network;
        if(primary && entered && !logging_out && !teleport && callbacks.outgoing_touch) {
            for(unsigned count=0;count<8 && reliable.pending()<96;++count) {
                const auto touch=callbacks.outgoing_touch();if(!touch)break;
                const auto object=known.find(touch->local_id);
                if(!valid(*touch) || object==known.end() || object->second.global!=touch->object)continue;
                if(touch->phase==Touch::Phase::begin) {if(!release_touch())co_return CircuitResult::network;}
                else if(!held_touch || held_touch->object!=touch->object || held_touch->local_id!=touch->local_id)continue;
                const auto packet=object_touch(identity,*touch);
                if(!packet || !send_packet(*packet))co_return CircuitResult::network;
                if(touch->phase==Touch::Phase::end)held_touch.reset();else held_touch=*touch;
                last_touch=now;
            }
        }
        if(primary && entered && !logging_out && !teleport && callbacks.outgoing_edit)
            for(unsigned count=0;count<8 && reliable.pending()<96;++count) {
                const auto edit=callbacks.outgoing_edit();if(!edit)break;
                if(edit->kind==ObjectEdit::Kind::create) {
                    if(edit->object.region!=region_handle)continue;
                    if(auto packet=object_add(identity,edit->create);packet && !send_packet(std::move(*packet)))co_return CircuitResult::network;
                    continue;
                }
                const auto object=known.find(edit->object.local);
                if(edit->object.region!=region_handle || object==known.end() || object->second.global!=edit->object.id)continue;
                std::optional<Packet> packet;
                if(edit->kind==ObjectEdit::Kind::transform)packet=object_transform(identity,*edit);
                else if(edit->kind==ObjectEdit::Kind::remove) {
                    Uuid transaction{};
                    if(BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)co_return CircuitResult::network;
                    const std::uint32_t roots[]{edit->object.local};
                    packet=object_derez(identity,roots,edit->destination,edit->folder,transaction);
                } else if(edit->kind==ObjectEdit::Kind::link || edit->kind==ObjectEdit::Kind::delink) {
                    // Every prim named must be one the circuit knows in this region.
                    if(std::all_of(edit->locals.begin(),edit->locals.end(),[&](std::uint32_t local){return known.contains(local);}))
                        packet=object_link(identity,edit->locals,edit->kind==ObjectEdit::Kind::link);
                } else if(edit->kind==ObjectEdit::Kind::duplicate) {
                    if(std::all_of(edit->locals.begin(),edit->locals.end(),[&](std::uint32_t local){return known.contains(local);}))
                        packet=object_duplicate(identity,edit->group,edit->position,edit->flags,edit->locals);
                } else if(edit->kind==ObjectEdit::Kind::duplicate_ray) {
                    if(std::all_of(edit->locals.begin(),edit->locals.end(),[&](std::uint32_t local){return known.contains(local);}))
                        packet=object_duplicate_on_ray(identity,*edit);
                } else if(edit->kind==ObjectEdit::Kind::property) {
                    // Everything but a click action is for the root alone; a click action is for each prim.
                    std::vector<std::uint32_t> locals{edit->object.local};
                    if(edit->property.field==PropertyChange::Field::click_action)
                        for(const auto& [local,record]:known)
                            if(record.parent==edit->object.local && !record.avatar && locals.size()<254)locals.push_back(local);
                    packet=object_property(identity,*edit,locals);
                } else {
                    // A linkset is selected with all of its prims, as the reference viewer does.
                    std::vector<std::uint32_t> locals{edit->object.local};
                    for(const auto& [local,record]:known)
                        if(record.parent==edit->object.local && !record.avatar && locals.size()<254)locals.push_back(local);
                    packet=object_selection(identity,locals,edit->kind==ObjectEdit::Kind::select);
                }
                if(packet && !send_packet(std::move(*packet)))co_return CircuitResult::network;
            }
        // Area Search: roots selected and let go in batches, by whichever circuit's region they are in.
        if(entered && !logging_out && !teleport && callbacks.outgoing_properties)
            for(unsigned count=0;count<4 && reliable.pending()<64;++count) {
                const auto request=callbacks.outgoing_properties(region_handle);if(!request)break;
                std::vector<std::uint32_t> roots;
                for(const auto local:request->roots)
                    if(const auto found=known.find(local);found!=known.end() && !found->second.avatar)roots.push_back(local);
                for(const bool select:{true,false}) {
                    std::vector<std::uint32_t> batch;
                    for(const auto local:roots) {
                        if(!select && std::find(request->keep.begin(),request->keep.end(),local)!=request->keep.end())continue;
                        batch.push_back(local);
                        if(batch.size()==254) {
                            if(auto packet=object_selection(identity,batch,select);packet && !send_packet(std::move(*packet)))co_return CircuitResult::network;
                            batch.clear();
                        }
                    }
                    if(!batch.empty())if(auto packet=object_selection(identity,batch,select);packet && !send_packet(std::move(*packet)))co_return CircuitResult::network;
                }
            }
        // A sit on a prim in a neighbouring region goes to that region's circuit, as the reference sends it; the agent's
        // own circuit sends its sits with its AgentUpdate below.
        if(!primary && entered && !logging_out && !teleport && callbacks.outgoing_seat && reliable.pending()<96)
            if(const auto seat=callbacks.outgoing_seat(region_handle,false,now>=sit_deadline);seat && now>=sit_deadline) {
                const auto target=known.find(seat->target.local);
                if(target!=known.end() && target->second.global==seat->target.id) {
                    if(!send_packet(request_sit(identity,seat->target.id)))co_return CircuitResult::network;
                    sit_deadline=now+3s;
                }
            }
        // The Build window's Contents tab: a prim's inventory, and its scripts' text and running state.
        if(primary && entered && !logging_out && !teleport && callbacks.outgoing_task)
            for(unsigned count=0;count<8 && reliable.pending()<96;++count) {
                const auto task=callbacks.outgoing_task();if(!task)break;
                const auto object=known.find(task->object.local);
                // A script in the agent's inventory is fetched from the agent's region: no prim to check.
                // So is the estate covenant.
                const bool agent_item=(task->kind==TaskRequest::Kind::script_text && task->object.id==Uuid{} && task->asset.object==Uuid{}) ||
                                      task->kind==TaskRequest::Kind::covenant;
                // A rez names only the region; the simulator places it.
                const bool rez=task->kind==TaskRequest::Kind::rez_object;
                if(rez && task->object.region!=region_handle)continue;
                if(!agent_item && !rez && (task->object.region!=region_handle || object==known.end() || object->second.global!=task->object.id)) {
                    if(callbacks.incoming_task && (task->kind==TaskRequest::Kind::contents || task->kind==TaskRequest::Kind::script_text))
                        callbacks.incoming_task(refused(*task));
                    continue;
                }
                Uuid transfer{};
                if(BCryptGenRandom(nullptr,transfer.data(),ULONG(transfer.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)co_return CircuitResult::network;
                for(auto& request:tasks.request(identity,*task,transfer,now))if(!send_packet(std::move(request)))co_return CircuitResult::network;
            }
        if(tasks.active()) {
            std::vector<TaskReply> replies;
            for(auto& abort:tasks.expire(now,replies))if(!send_packet(std::move(abort)))co_return CircuitResult::network;
            if(callbacks.incoming_task)for(auto& reply:replies)callbacks.incoming_task(std::move(reply));
        }
        if(primary && entered && !logging_out && callbacks.outgoing_group_names && reliable.pending()<96) {
            const auto groups=callbacks.outgoing_group_names();
            if(!groups.empty() && !send_packet(group_name_request(groups)))co_return CircuitResult::network;
        }
        if(primary && entered && !logging_out && callbacks.outgoing_avatar_names && reliable.pending()<96) {
            const auto people=callbacks.outgoing_avatar_names();
            if(!people.empty() && !send_packet(avatar_name_request(people)))co_return CircuitResult::network;
        }
        if(primary && entered && !logging_out && !teleport && callbacks.outgoing_commerce && reliable.pending()<96) {
            if(const auto command=callbacks.outgoing_commerce()) {
                const auto object=known.find(command->object.local);
                // Paying a person names no prim; anything else must be one the circuit knows in this region.
                if(command->kind==CommerceKind::pay_avatar || (command->object.region==region_handle && object!=known.end() && object->second.global==command->object.id))
                    if(auto request=object_commerce(identity,*command);request && !send_packet(std::move(*request)))
                        co_return CircuitResult::network;
            }
        }
        if (primary && entered && !logging_out && !teleport && callbacks.outgoing_inventory_move &&
            inventory_move_acks.empty() && reliable.pending()<96) {
            if (auto move=callbacks.outgoing_inventory_move()) {
                auto packets=inventory_move_packets(identity,*move);
                if (packets.empty() && callbacks.inventory_move_sent) callbacks.inventory_move_sent(false);
                for (auto& packet:packets) {
                    inventory_move_acks.insert(next_sequence);
                    if (!send_packet(std::move(packet))) co_return CircuitResult::network;
                }
            }
        }
        // Created and copied items come back as UpdateCreateInventoryItem or BulkUpdateInventory, which refresh their folders.
        if (primary && entered && !logging_out && !teleport && callbacks.outgoing_inventory_request && reliable.pending()<96)
            for (unsigned n=0;n<8;++n) {
                auto request=callbacks.outgoing_inventory_request(); if (!request) break;
                for (auto& packet:inventory_request_packets(identity,*request)) if (!send_packet(std::move(packet))) co_return CircuitResult::network;
            }
        if (primary && entered && !logging_out && callbacks.outgoing_chat && reliable.pending()<96) {
            if (auto text=callbacks.outgoing_chat()) {
                auto chat=chat_from_viewer(identity,*text);
                if (!chat || !send_packet(std::move(*chat))) co_return CircuitResult::network;
            }
        }
        if (primary && entered && !logging_out && callbacks.outgoing_typing && reliable.pending()<96)
            if (auto typing=callbacks.outgoing_typing())
                if (!send_packet(typing_from_viewer(identity,*typing))) co_return CircuitResult::network;
        if (primary && entered && !logging_out && reliable.pending()<96) {
            if (callbacks.outgoing_notification) if (auto response=callbacks.outgoing_notification()) {
                auto packet=notification_response(identity,*response,callbacks.notification_sender_name);
                const auto sequence=next_sequence;
                const bool sent=packet && send_packet(std::move(*packet));
                if (!sent) {if (callbacks.notification_sent) callbacks.notification_sent(response->token,false); co_return CircuitResult::network;}
                notification_acks.emplace(sequence,response->token);
            }
            if (callbacks.outgoing_dm) if (auto message=callbacks.outgoing_dm()) {
                // One that can't be written is dropped: it is no fault of the connection.
                auto packet=direct_message(identity,*message);
                if (!packet) std::fprintf(stderr,"Direct message dropped: kind %u, %zu-byte text, %zu-byte bucket could not be written\n",unsigned(message->kind),message->message.size(),message->bucket.size());
                else if (!send_packet(std::move(*packet))) co_return CircuitResult::network;
            }
            if (callbacks.outgoing_group_chat) if (auto command=callbacks.outgoing_group_chat())
                if (auto packet=group_chat_packet(identity,callbacks.notification_sender_name,*command)) if (!send_packet(std::move(*packet))) co_return CircuitResult::network;
            if (!teleport && callbacks.outgoing_friend_presence) if (auto peer=callbacks.outgoing_friend_presence())
                if (!send_packet(friend_presence_request(identity,*peer))) co_return CircuitResult::network;
            if (callbacks.outgoing_friend_rights) if (auto grant=callbacks.outgoing_friend_rights())
                if (!send_packet(grant_user_rights(identity,grant->first,grant->second))) co_return CircuitResult::network;
            if (callbacks.outgoing_unfriend) if (auto peer=callbacks.outgoing_unfriend())
                if (!send_packet(terminate_friendship(identity,*peer))) co_return CircuitResult::network;
            if (callbacks.outgoing_block) if (auto edit=callbacks.outgoing_block())
                if (auto packet=block_edit_packet(identity,*edit)) if (!send_packet(std::move(*packet))) co_return CircuitResult::network;
            if (block_download.expired(Clock::now()) && callbacks.block_list) callbacks.block_list(std::nullopt);
            if (callbacks.outgoing_avatar_search) if (auto search=callbacks.outgoing_avatar_search())
                if (auto packet=avatar_picker_request(identity,search->first,search->second)) if (!send_packet(std::move(*packet))) co_return CircuitResult::network;
            if (callbacks.outgoing_directory_query) if (auto query=callbacks.outgoing_directory_query())
                if (auto packet=directory_query(identity,*query)) if (!send_packet(std::move(*packet))) co_return CircuitResult::network;
            if (callbacks.outgoing_directory_detail) if (auto detail=callbacks.outgoing_directory_detail())
                if (!send_packet(directory_detail_request(identity,*detail))) co_return CircuitResult::network;
            if(callbacks.outgoing_pick)if(auto pick=callbacks.outgoing_pick())
                if(!send_packet(avatar_pick_request(identity,pick->first,pick->second)))co_return CircuitResult::network;
            if(callbacks.outgoing_pick_edit)if(auto edit=callbacks.outgoing_pick_edit()) {
                // A pick made here: the region's corner plus where the agent stands in it.
                if(edit->here)edit->global={double(region_handle>>32)+edit->local[0],double(region_handle&0xffffffffu)+edit->local[1],double(edit->local[2])};
                if(auto packet=pick_edit(identity,*edit))if(!send_packet(std::move(*packet)))co_return CircuitResult::network;
            }
            if(callbacks.outgoing_group_profile)if(auto group=callbacks.outgoing_group_profile())
                if(!send_packet(group_profile_request(identity,*group)))co_return CircuitResult::network;
            if(callbacks.outgoing_group_setting)if(auto setting=callbacks.outgoing_group_setting())
                if(!send_packet(group_setting(identity,*setting)))co_return CircuitResult::network;
            if(callbacks.outgoing_agent_data && callbacks.outgoing_agent_data() && !send_packet(agent_data_request(identity)))co_return CircuitResult::network;
            if(callbacks.outgoing_group_request)if(auto request=callbacks.outgoing_group_request())
                if(auto built=group_request(identity,*request))if(!send_packet(std::move(*built)))co_return CircuitResult::network;
            if (callbacks.outgoing_profile) if (auto avatar=callbacks.outgoing_profile())
                if (!send_packet(avatar_profile_request(identity,*avatar))) co_return CircuitResult::network;
            if (callbacks.outgoing_parcel_info) if (auto parcel=callbacks.outgoing_parcel_info())
                if (!send_packet(parcel_info_request(identity,*parcel))) co_return CircuitResult::network;
            if (callbacks.outgoing_parcel_request) if (auto request=callbacks.outgoing_parcel_request()) {
                if (request->kind==ParcelRequest::Kind::go_here) {
                    if (!send_packet(autopilot_request(identity,double(region_handle>>32)+request->point[0],double(region_handle&0xffffffffu)+request->point[1],
                                                       double(request->point[2])))) co_return CircuitResult::network;
                } else if (!send_packet(parcel_request(identity,*request))) co_return CircuitResult::network;
            }
            if (callbacks.outgoing_parcel_action) if (auto action=callbacks.outgoing_parcel_action())
                for (auto& built:parcel_action(identity,*action)) if (!send_packet(std::move(built))) co_return CircuitResult::network;
            if (!teleport && !landmark_pending && callbacks.outgoing_landmark) if (auto item=callbacks.outgoing_landmark()) {
                auto packet=create_landmark(identity,*item); if (!packet || !send_packet(std::move(*packet))) co_return CircuitResult::network;
                landmark_pending=std::pair{std::move(*item),now};
            }
        }
        if (landmark_pending && now-landmark_pending->second>=20s) {
            if (callbacks.landmark_result) callbacks.landmark_result(landmark_pending->first,false);
            landmark_pending.reset();
        }
        if (primary && entered && !logging_out && !teleport && !upload && callbacks.outgoing_asset_upload && reliable.pending()<96)
            if (auto asset=callbacks.outgoing_asset_upload()) {
                if (!send_packet(asset_upload_request(*asset))) co_return CircuitResult::network;
                upload=Upload{std::move(*asset),std::nullopt,0,now};
            }
        if (upload && now-upload->started>=60s) {
            if (callbacks.asset_uploaded) callbacks.asset_uploaded(upload->asset,std::nullopt);
            upload.reset();
        }
        if ((movement_ready || (entered && region_ready)) && !logging_out && callbacks.material_overrides) {
            for (auto& update:callbacks.material_overrides()) {
                update.region=region_handle; update.sequence.reset();
                if (callbacks.world) callbacks.world(std::move(update),0);
            }
        }
        if (primary && movement_ready && !teleport && !logging_out && callbacks.outgoing_attachment && reliable.pending()<96) {
            // What is asked for this turn: detaches go one message each, attaches together, four to a message.
            std::vector<AttachmentAction> attaching;
            for (unsigned taken=0;taken<20 && reliable.pending()<96;++taken) {
                auto action=callbacks.outgoing_attachment();if (!action) break;
                attachments.cancel(action->item.id);
                const auto pending=attachment_pending.find(action->item.id);
                if (pending!=attachment_pending.end() && pending->second.first.attach==action->attach) continue;
                bool already=false,unknown=false;
                if (self_local) for (const auto& [local,record]:known) if (record.parent==self_local) {
                    if (!record.item || *record.item==Uuid{}) unknown=true;
                    else if (*record.item==action->item.id) already=true;
                }
                if (self_local && ((action->attach && already) || (!action->attach && !already && !unknown))) {attachment_pending.erase(action->item.id);continue;}
                if (action->attach) {attaching.push_back(std::move(*action));continue;}
                auto packet=detach_attachment(identity,action->item.id);
                if (!packet || !send_packet(std::move(*packet))) co_return CircuitResult::network;
                attachment_pending.insert_or_assign(action->item.id,std::pair{std::move(*action),now});
            }
            if (!attaching.empty()) {
                Uuid transaction{};
                if (BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0) co_return CircuitResult::network;
                std::vector<AttachmentItem> items;for (const auto& action:attaching) items.push_back(action.item);
                for (std::size_t at=0;at<items.size();at+=4) {
                    const auto count=std::min<std::size_t>(4,items.size()-at);
                    auto packet=restore_attachments(identity,std::span(items).subspan(at,count),transaction,std::uint8_t(items.size()));
                    if (!packet || !send_packet(std::move(*packet))) co_return CircuitResult::network;
                }
                for (auto& action:attaching) {const auto id=action.item.id;attachment_pending.insert_or_assign(id,std::pair{std::move(action),now});}
            }
        }
        if (movement_ready && self_local && !attachment_pending.empty()) {
            std::set<Uuid> worn;bool unknown=false;
            for (const auto& [local,record]:known) if (record.parent==self_local) {
                if (record.item && *record.item!=Uuid{}) worn.insert(*record.item);else unknown=true;
            }
            for (auto it=attachment_pending.begin();it!=attachment_pending.end();) {
                const bool confirmed=it->second.first.attach ? worn.contains(it->first) : (!unknown && !worn.contains(it->first));
                if (confirmed) {
                    if (callbacks.attachment_confirmed) callbacks.attachment_confirmed(std::move(it->second.first));
                    it=attachment_pending.erase(it);
                } else if (now-it->second.second>30s) {
                    if (callbacks.attachment_failed) callbacks.attachment_failed();
                    it=attachment_pending.erase(it);
                }
                else ++it;
            }
        }
        // Detaches the simulator made, asked for here or by a script: the session takes the items' links out of the outfit
        // folder, as the reference viewer does on every detach (LLVOAvatarSelf::detachObject). Without it the login
        // restore put a detached item back on. Told together, once the last of them is 5 s old.
        if (!attachment_removed.empty()) {
            if (!primary || crossing || !movement_ready || !self_local || teleport || logging_out) attachment_removed.clear();
            else if (std::all_of(attachment_removed.begin(),attachment_removed.end(),[&](const auto& entry){return now-entry.second>=5s;})) {
                std::vector<Uuid> detached;
                for (const auto& [item,since]:attachment_removed) {
                    const auto asked=attachment_pending.find(item);
                    bool worn=asked!=attachment_pending.end() && asked->second.first.attach;
                    for (const auto& [local,record]:known) if (!worn && record.parent==self_local && record.item==item) worn=true;
                    if (!worn) detached.push_back(item);
                }
                attachment_removed.clear();
                traffic.attachment_detached+=unsigned(detached.size());
                if (!detached.empty() && callbacks.attachments_detached) callbacks.attachments_detached(std::move(detached));
            }
        }
        // Two objects on the avatar from one inventory item: the region rezzed it twice (asked for again while the first
        // was still on its way). The later one is taken off by object, as the reference viewer rejects it
        // (LLViewerJointAttachment::addObject); the item stays worn and linked.
        if (primary && !crossing && movement_ready && self_local && !teleport && !logging_out && twins_checked!=attachment_changed &&
            now-attachment_changed>=3s && reliable.pending()<96) {
            twins_checked=attachment_changed;
            std::map<Uuid,std::pair<std::uint32_t,std::uint64_t>> first;std::vector<std::uint32_t> extra;
            for (const auto& [local,record]:known) if (record.parent==self_local && record.item && *record.item!=Uuid{} && *record.item!=record.global) {
                const auto [at,fresh]=first.try_emplace(*record.item,local,record.order);
                if (fresh) continue;
                if (record.order<at->second.second) {extra.push_back(at->second.first);at->second={local,record.order};}
                else extra.push_back(local);
            }
            for (const auto local:extra) if (twins_detached.insert(local).second) {
                auto packet=detach_object(identity,local);
                if (!packet || !send_packet(std::move(*packet))) co_return CircuitResult::network;
                ++traffic.attachment_twins;
            }
        }
        if (primary && movement_ready && !logging_out && callbacks.outfit_attachments) {
            if (auto outfit=callbacks.outfit_attachments()) if (attachments.set(std::move(*outfit),now)) restore_since=now;
            if (attachments.due(now) && reliable.pending()<96) {
                std::vector<Uuid> worn;unsigned unknown=0;
                for (const auto& [local,record]:known) if (self_local && record.parent==self_local) {
                    if (record.item && *record.item!=Uuid{}) worn.push_back(*record.item);
                    else {
                        ++unknown;
                        if (attachment_probed.size()<64 && attachment_probed.insert(record.global).second && !queue_miss(local,record.description)) co_return protocol_failure(__LINE__);
                    }
                }
                traffic.attachment_unidentified=unknown;
                // An attachment whose inventory item never becomes known held the whole pass back for the session; after
                // 30 s it goes ahead with what is known, as the reference viewer does without waiting at all.
                if (auto item=attachments.next(now,worn,self_local && now-attachment_changed>=2s && (!unknown || now-restore_since>=30s))) {
                    Uuid transaction{};
                    if (BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0) co_return CircuitResult::network;
                    auto packet=restore_attachment(identity,*item,transaction);
                    if (!packet || !send_packet(std::move(*packet))) co_return CircuitResult::network;
                }
                traffic.attachment_requests=attachments.requested();traffic.attachment_existing=attachments.existing();
                traffic.attachment_retried=attachments.retried();traffic.attachment_missing=attachments.missing();
            }
            if (!restore_reported && attachments.finished()) {restore_reported=true;if (callbacks.outfit_restored) callbacks.outfit_restored();}
        }
        if (circuit_acked && (primary || crossing) && !movement_sent && !logging_out) {
            if (!send_packet(agent_throttle(identity)) || !send_packet(complete_movement(identity))) co_return CircuitResult::network;
            if (primary && !crossing && !send_packet(agent_data_request(identity))) co_return CircuitResult::network;
            movement_sent = true;
        }
        // The previous viewer sends an AgentUpdate at once when the controls change, and at up to 125 a second
        // while the body turns more than a few degrees; otherwise the update keeps its 50 ms beat. Waiting out
        // the beat delayed every change of direction by up to 50 ms before the simulator heard of it.
        bool input_changed=false;
        if (primary && movement_ready && !logging_out && !teleport && callbacks.input && now-last_camera>=8ms && now-last_camera<50ms)
            if (const auto input=callbacks.input()) {
                const auto& q=input->body_rotation;
                input_changed=input->controls!=sent_controls ||
                    std::abs(q[0]*sent_body[0]+q[1]*sent_body[1]+q[2]*sent_body[2]+q[3]*sent_body[3])<.9997f;
            }
        if (primary && movement_ready && !logging_out && (input_changed || now-last_camera >= 50ms)) {
            auto input = !teleport && callbacks.input ? callbacks.input() : std::nullopt;
            if(input) {sent_controls=input->controls;sent_body=input->body_rotation;}
            const auto view = !teleport && callbacks.camera ? callbacks.camera() : std::nullopt;
            const bool running=input && input->running;
            if((!sent_running || *sent_running!=running) && reliable.pending()<96) {
                if(!send_packet(set_always_run(identity,running))) co_return CircuitResult::network;
                sent_running=running;
            }
            if(entered && !teleport && callbacks.outgoing_gestures && reliable.pending()<64)
                if(const auto gestures=callbacks.outgoing_gestures()) {
                    for(std::size_t at=0;at<gestures->second.size();at+=64)
                        if(!send_packet(deactivate_gestures(identity,std::span(gestures->second).subspan(at,std::min<std::size_t>(64,gestures->second.size()-at))))) co_return CircuitResult::network;
                    for(std::size_t at=0;at<gestures->first.size();at+=64)
                        if(!send_packet(activate_gestures(identity,std::span(gestures->first).subspan(at,std::min<std::size_t>(64,gestures->first.size()-at))))) co_return CircuitResult::network;
                }
            if(entered && !teleport && callbacks.outgoing_sound)
                if(const auto sound=callbacks.outgoing_sound())
                    if(!send_packet(sound_trigger(region_handle,sound->first,sound->second))) co_return CircuitResult::network;
            if(entered && !teleport && callbacks.outgoing_animation_start && reliable.pending()<96) {
                if(const auto animation=callbacks.outgoing_animation_start())
                    if(!send_packet(start_animation(identity,*animation))) co_return CircuitResult::network;
            }
            bool stand=false,sit_ground=false;
            if(entered && !teleport && callbacks.outgoing_seat && reliable.pending()<96) {
                if(const auto seat=callbacks.outgoing_seat(region_handle,true,now>=sit_deadline);seat && seat->ground) {
                    // On the ground the simulator needs no target: a one-off control flag sits or stands the avatar.
                    if(seat->stand){stand=true;sit_deadline={};}else sit_ground=true;
                } else if(seat && seat->target.region==region_handle) {
                    const auto target=known.find(seat->target.local);
                    if(target!=known.end() && target->second.global==seat->target.id) {
                        if(seat->stand) {
                            stand=seat->target.local==self_local && target->second.parent!=0;
                            if(stand)sit_deadline={};
                        } else if(now>=sit_deadline) {
                            if(!send_packet(request_sit(identity,seat->target.id))) co_return CircuitResult::network;
                            sit_deadline=now+3s;
                        }
                    }
                }
            }
            bool finish_animation=false;
            if(entered && !teleport && callbacks.outgoing_animation_stop && reliable.pending()<96) {
                if(const auto animation=callbacks.outgoing_animation_stop()) {
                    if(!send_packet(stop_animation(identity,*animation))) co_return CircuitResult::network;
                    finish_animation=animation_finishes_movement(*animation,input ? input->controls : 0,prejump_active);
                }
            }
            if(entered && !teleport && callbacks.outgoing_control_release && reliable.pending()<96 && callbacks.outgoing_control_release())
                if(!send_packet(release_script_controls(identity))) co_return CircuitResult::network;
            const bool stop_all=entered && !teleport && callbacks.outgoing_stop_all && reliable.pending()<64 && callbacks.outgoing_stop_all();
            if(stop_all)for(const auto& [animation,source]:self_playing)
                if(animation!=do_not_disturb && !avatar::is_ground_sit(animation))owe_stop(animation);
            while(entered && !teleport && !owed_stops.empty() && reliable.pending()<96) {
                if(!send_packet(stop_animation(identity,owed_stops.front()))) co_return CircuitResult::network;
                owed_stops.pop_front();
            }
            if(stop_all) {
                // A null stop clears scripted animation state overrides; revoking trigger and override permissions
                // stops scripts restarting them, and a seat's sit is among them, so stand up too.
                if(!send_packet(stop_animation(identity,Uuid{}))) co_return CircuitResult::network;
                const auto self=known.find(self_local);
                const bool seated=self!=known.end() && self->second.parent!=0;
                // An avatar that may not stand up (RLV) keeps its seat, and the seat its hold on the pose.
                const bool keep=seated && callbacks.keep_seat && callbacks.keep_seat();
                if(region_id && !keep && !send_packet(revoke_permissions(identity,*region_id,0x10u|0x8000u))) co_return CircuitResult::network;
                if(seated && !keep)stand=true;
                stand_after_stops=true;
            }
            // Re-assert standing once the stops are out; viewers treat an avatar with no animations as broken.
            if(stand_after_stops && owed_stops.empty() && reliable.pending()<96) {
                if(!send_packet(start_animation(identity,standing))) co_return CircuitResult::network;
                stand_after_stops=false;
            }
            if(!input) {input=AgentInput{};if(view)input->camera=*view;else input->camera.position=camera;}
            // Seated, the avatar is not on the ground; moving or flying, it is already awake.
            bool settle=false;
            if(settle_due && entered && !teleport && self_local && now>=*settle_due)
                if(const auto self=known.find(self_local);self!=known.end()) {
                    settle=self->second.parent==0 && !(input->controls&movement_controls);settle_due.reset();
                    if(settle)input->controls|=control_stop;
                }
            if(finish_animation)input->controls|=control_finish_animation;
            if(stand)input->controls|=control_stand_up;
            if(sit_ground)input->controls|=control_sit_on_ground;
            if(callbacks.away && callbacks.away())input->controls|=control_away;
            input->hide_title=callbacks.hide_group_title && callbacks.hide_group_title();
            // As the previous viewer does: an AgentUpdate goes out when something in it changes, and once a second
            // otherwise. A change of controls is sent twice, as the simulator can miss a motion's end without it.
            const bool one_off=finish_animation || stand || sit_ground || settle;
            if (one_off || agent_update_due(last_update,*input,update_follow_up) || now-last_update_sent>=1s) {
                update_follow_up=!last_update || input->controls!=last_update->controls;
                auto update=agent_update_input(identity,*input);
                update.reliable=one_off;
                if (!send_packet(std::move(update))) co_return CircuitResult::network;
                last_update=*input;last_update_sent=now;
            }
            last_camera = now;
        }
        if(entered && !logging_out && now-last_ping>=1s) {
            if(!send_packet(start_ping(++ping_id,reliable.oldest(next_sequence-1))))co_return CircuitResult::network;
            last_ping=now;if(is_primary())ping_sent=now;
        }
        for (auto& retry : reliable.due(now)) {
            if (!send_wire(retry)) co_return CircuitResult::network;
            ++traffic.retries;counters::add(counters::io.udp_resent,1);
        }
        if (reliable.failed()) continue;
        if (!logging_out && !replay_order.empty())
            for (auto room=callbacks.world_room();room && !replay_order.empty();) {
                const auto held=replays.find(replay_order.front());replay_order.pop_front();
                if (held==replays.end()) continue; // removed since
                const auto [probe,packet_sequence]=held->second;replays.erase(held);
                const auto previous=known.find(probe.local_id);
                if (previous!=known.end() && !world::newer(probe.sequence,previous->second.description)) continue; // described since
                if (cache_region) if (auto block=callbacks.object_cache->find(*cache_region,probe.local_id,probe.crc)) {
                    block->update_flags=probe.update_flags;
                    if (auto cached=world::decode_cached(probe.region,probe.sequence,*block)) {
                        ++traffic.object_cache_hits;--room;
                        if (!deliver(Buffered{packet_sequence,std::move(*cached)})) co_return protocol_failure(__LINE__);
                        continue;
                    }
                }
                ++traffic.object_cache_misses;
                if (!queue_miss(probe.local_id,probe.sequence)) co_return protocol_failure(__LINE__);
            }
        // RequestMultipleObjects carries up to 255 IDs; cache misses arrive in bursts on region entry.
        if (!logging_out && !requests.empty() && reliable.pending() < 96 && now-last_request >= 50ms) {
            std::array<std::uint32_t,255> batch{}; std::size_t count = 0;
            const auto examined = std::min<std::size_t>(requests.size(),1024);
            for (std::size_t i = 0; i < examined; ++i) {
                auto request = requests.front(); requests.pop_front();
                const auto live = misses.find(request.id);
                if (live == misses.end() || live->second.token != request.token) continue;
                if (request.due <= now && count < batch.size()) {
                    batch[count++] = request.id; request.due = now+2s;
                }
                requests.push_back(request);
            }
            if (count && !send_packet(world::request_objects(identity,std::span(batch).first(count)))) co_return CircuitResult::network;
            last_request = now;
        }
        // RLV's answers to scripts: last, and with a small share of the window, so that one that asks for thousands holds up
        // nothing the person does. Where the rest fills the window (arriving in a region) they still go, ten a second. One
        // that can't be sent is left out.
        if (primary && entered && !logging_out && callbacks.outgoing_script_reply)
            for (unsigned n=0;n<4 && (reliable.pending()<32 || (reliable.pending()<96 && now-last_script_reply>=100ms));++n) {
                const auto reply=callbacks.outgoing_script_reply(); if (!reply) break;
                last_script_reply=now;
                if (auto chat=chat_from_viewer(identity,*reply); chat && !send_packet(std::move(*chat))) co_return CircuitResult::network;
            }
        if (callbacks.object_cache && now-last_cache_flush >= 30s) {
            last_cache_flush=now;
            try {callbacks.object_cache->flush();} catch (...) {}
        }
        if (now-last_counters >= 1s) {
            traffic.pending_misses=std::uint32_t(misses.size()); traffic.known_objects=std::uint32_t(known.size());
            if (is_primary() && callbacks.counters) callbacks.counters(traffic);
            last_counters = now;
        }
        if (io.packet.empty()) continue;
        auto packet=decode_packet(io.packet);
        if (!packet) { ++traffic.malformed; continue; }
        ++traffic.packets_in; last_in = Clock::now(); io.last_in=last_in; ++io.packets_in; io.last_message=packet->message;
        if(primary && callbacks.received) callbacks.received();
        for (auto sequence : packet->acknowledgements) acknowledge(sequence);
        if (auto acks = read_packet_ack(*packet)) for (auto sequence : *acks) acknowledge(sequence);
        if (packet->reliable) {
            const std::uint32_t sequence = packet->sequence;
            if (!send_packet(packet_ack(std::span(&sequence,1)))) co_return CircuitResult::network;
            if (!reliable.first_receipt(sequence)) continue;
        }
        if (logging_out) {
            if (read_logout(*packet,identity)) {++traffic.logout_replies; co_return completion;}
            if (auto reason=read_kick(*packet,identity)) {if (callbacks.kicked) callbacks.kicked(std::move(*reason)); co_return completion;}
            continue;
        }
        if (auto ping = read_ping(*packet)) {
            if (!send_packet(complete_ping(*ping))) co_return CircuitResult::network;
        } else if (const auto answered=read_complete_ping(*packet)) {
            if(*answered==ping_id && ping_sent!=Clock::time_point{} && is_primary())
                counters::io.ping_ms.store(float(std::chrono::duration<double,std::milli>(Clock::now()-ping_sent).count()),std::memory_order_relaxed);
            ping_sent={};
        } else if (packet->message==MessageId{Frequency::low,140}) {
            if(is_primary())read_sim_stats(*packet);
        } else if (upload && packet->message==MessageId{Frequency::low,156}) {
            // RequestXfer for the upload's data (by its asset id; one upload runs at a time, so its type will do).
            const auto request=read_xfer_request(*packet);
            if (!request) {++traffic.malformed;continue;}
            if (!upload->xfer && (request->file==upload->asset.asset || request->type==upload->asset.type)) {
                // 1000-byte pieces whatever the request says: the receiver takes any size, and bigger ones would pass the MTU.
                auto piece=xfer_upload_packet(request->id,upload->asset.data,0,1000);
                if (!piece) continue;
                upload->xfer=request->id;upload->sent=0;
                if (!send_packet(std::move(*piece))) co_return CircuitResult::network;
            }
        } else if (upload && packet->message==MessageId{Frequency::high,19}) {
            const auto confirm=read_confirm_xfer(*packet);
            if (!confirm) {++traffic.malformed;continue;}
            if (upload->xfer==confirm->first && (confirm->second&0x7fffffffu)==upload->sent)
                if (auto piece=xfer_upload_packet(confirm->first,upload->asset.data,upload->sent+1,1000)) {
                    if (!send_packet(std::move(*piece))) co_return CircuitResult::network;
                    ++upload->sent;
                }
        } else if (upload && packet->message==MessageId{Frequency::low,334}) {
            const auto complete=read_asset_upload_complete(*packet);
            if (!complete) {++traffic.malformed;continue;}
            if (complete->asset==upload->asset.asset || complete->type==upload->asset.type) {
                if (callbacks.asset_uploaded) callbacks.asset_uploaded(upload->asset,complete->success ? std::optional<Uuid>{complete->asset} : std::nullopt);
                upload.reset();
            }
        } else if (upload && upload->xfer && packet->message==MessageId{Frequency::low,157} && read_abort_xfer(*packet) && read_abort_xfer(*packet)->first==*upload->xfer) {
            if (callbacks.asset_uploaded) callbacks.asset_uploaded(upload->asset,std::nullopt);
            upload.reset();
        } else if (auto file=read_block_list_update(*packet,identity)) {
            // The block list is in a file: fetch it by Xfer.
            std::uint64_t xfer=0;
            if (callbacks.block_list) {
                if (BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&xfer),ULONG(sizeof xfer),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0) co_return CircuitResult::network;
                if (!send_packet(block_download.start(xfer,*file,Clock::now()))) co_return CircuitResult::network;
            }
        } else if (read_block_list_cached(*packet,identity)) {
            if (callbacks.block_list) callbacks.block_list(std::vector<BlockEntry>{});
        } else if (block_download.owns(*packet)) {
            std::optional<std::optional<std::vector<BlockEntry>>> done;
            for (auto& answer:block_download.receive(*packet,done)) if (!send_packet(std::move(answer))) co_return CircuitResult::network;
            if (done && callbacks.block_list) callbacks.block_list(std::move(*done));
        } else if (task_message(packet->message)) {
            // A new Xfer's id, for a prim's inventory file.
            std::uint64_t xfer=0;
            if(packet->message==MessageId{Frequency::low,290} &&
               BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&xfer),ULONG(sizeof xfer),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)co_return CircuitResult::network;
            std::vector<TaskReply> replies;
            for(auto& answer:tasks.receive(*packet,xfer,replies,Clock::now()))if(!send_packet(std::move(answer)))co_return CircuitResult::network;
            if(callbacks.incoming_task)for(auto& reply:replies)callbacks.incoming_task(std::move(reply));
        } else if (packet->message == MessageId{Frequency::high,21}) {
            auto sit=read_sit_response(*packet);
            if(!sit) {++traffic.malformed;continue;}
            // The circuit that asked confirms: the agent's, or a neighbour's for a prim in its region.
            const bool sit_asked=entered && !teleport && Clock::now()<sit_deadline;
            if((primary || sit_asked) && callbacks.incoming_sit_response) callbacks.incoming_sit_response(std::move(*sit));
            if(sit_asked) {
                sit_deadline={};
                // shortcut: rely on simulator reach checks until Prism can walk to a sit target.
                if(!send_packet(confirm_sit(identity))) co_return CircuitResult::network;
            }
        } else if (packet->message == MessageId{Frequency::low,189}) {
            auto changes=read_script_control_change(*packet);
            if(!changes) {++traffic.malformed;continue;}
            if(primary && callbacks.incoming_script_controls) callbacks.incoming_script_controls(std::move(*changes));
        } else if (packet->message == MessageId{Frequency::low,159} || packet->message == MessageId{Frequency::low,160}) {
            auto change=read_follow_cam(*packet);
            if(!change) {++traffic.malformed;continue;}
            if(primary && callbacks.incoming_follow_cam) callbacks.incoming_follow_cam(std::move(*change));
        } else if (primary && packet->message == MessageId{Frequency::low,256}) {
            auto found=read_find_agent(*packet,identity);
            if (!found) { ++traffic.malformed; continue; }
            if (callbacks.incoming_find_agent) callbacks.incoming_find_agent(*found);
        } else if (primary && packet->message == MessageId{Frequency::low,411}) {
            auto items=read_map_items(*packet,identity);
            if (!items) { ++traffic.malformed; continue; }
            if (callbacks.incoming_map_items) callbacks.incoming_map_items(std::move(*items));
        } else if (primary && packet->message == MessageId{Frequency::low,409}) {
            auto regions=read_map_blocks(*packet,identity);
            if (!regions) { ++traffic.malformed; continue; }
            if (callbacks.incoming_regions) callbacks.incoming_regions(*regions);
            if (teleport && !teleport_sent && !logging_out) for (const auto& region:*regions) {
                if (!same_region_name(region.name,teleport->region)) continue;
                if (region.access==255 || region.access==254) finish_teleport("The destination region is unavailable.");
                else if (auto refused=callbacks.teleport_refused ? callbacks.teleport_refused(region.handle,teleport->position) : std::string{}; !refused.empty()) finish_teleport(std::move(refused));
                else {
                    if (!send_packet(teleport_location_request(identity,region.handle,teleport->position,teleport->look_at))) co_return CircuitResult::network;
                    teleport_sent=true; teleport_started=Clock::now();
                }
                break;
            }
        } else if (primary && packet->message == MessageId{Frequency::low,74}) {
            auto reason=read_teleport_failed(*packet,identity);
            if (!reason) { ++traffic.malformed; continue; }
            if (teleport && !logging_out) finish_teleport(std::move(*reason));
        } else if (primary && packet->message == MessageId{Frequency::low,64}) {
            auto movement=read_teleport_local(*packet,identity,region_handle);
            if (!movement) { ++traffic.malformed; continue; }
            if (movement_ready && !logging_out) {
                camera=movement->position; camera[2]+=2.f;
                if (callbacks.world) callbacks.world(std::move(*movement),packet->sequence);
                finish_teleport({});settle_due=Clock::now()+2s;
                if (!send_packet(agent_update(identity,camera,callbacks.hide_group_title && callbacks.hide_group_title()))) co_return CircuitResult::network;
            }
        } else if (primary && packet->message == MessageId{Frequency::low,267} || packet->message == MessageId{Frequency::low,281}) {
            auto update=read_inventory_update(*packet,identity);
            if (!update) {++traffic.malformed;continue;}
            if (callbacks.inventory_updated) callbacks.inventory_updated(*update);
            if (landmark_pending && packet->message.number==267) for (const auto& item:update->items) if (
                item.type==3 && item.inventory_type==3 && item.asset!=Uuid{} &&
                item.callback==landmark_pending->first.callback && item.parent==landmark_pending->first.folder) {
                if (callbacks.landmark_result) callbacks.landmark_result(landmark_pending->first,true);
                landmark_pending.reset(); break;
            }
        } else if (primary && packet->message == MessageId{Frequency::low,322} || packet->message == MessageId{Frequency::low,323}) {
            auto presence=read_friend_presence(*packet);
            if (!presence) { ++traffic.malformed; continue; }
            if (callbacks.friend_presence) callbacks.friend_presence(std::move(*presence));
        } else if (primary && packet->message == MessageId{Frequency::low,321}) {
            auto rights=read_user_rights(*packet);
            if (!rights) { ++traffic.malformed; continue; }
            if (callbacks.friend_rights) callbacks.friend_rights(std::move(*rights));
        } else if (primary && packet->message == MessageId{Frequency::low,300}) {
            auto other=read_terminate_friendship(*packet);
            if (!other) { ++traffic.malformed; continue; }
            if (callbacks.unfriended) callbacks.unfriended(*other);
        } else if (primary && packet->message == MessageId{Frequency::low,28}) {
            auto reply=read_avatar_picker_reply(*packet,identity);
            if (!reply) { ++traffic.malformed; continue; }
            if (callbacks.avatar_search_reply) callbacks.avatar_search_reply(std::move(*reply));
        } else if (primary && packet->message.frequency==Frequency::low && (packet->message.number==35 || packet->message.number==36 || packet->message.number==37 ||
                                                                          packet->message.number==38 || packet->message.number==41 || packet->message.number==50)) {
            auto reply=read_directory_reply(*packet,identity);
            if (!reply) { ++traffic.malformed; continue; }
            if (callbacks.directory_reply) callbacks.directory_reply(std::move(*reply));
        } else if (primary && packet->message == MessageId{Frequency::low,180}) {
            if (auto info=read_event_info(*packet,identity); info && callbacks.incoming_directory_detail) callbacks.incoming_directory_detail(std::move(*info));
            else if (!info) ++traffic.malformed;
        } else if (primary && packet->message == MessageId{Frequency::low,44}) {
            if (auto info=read_classified_info(*packet,identity); info && callbacks.incoming_directory_detail) callbacks.incoming_directory_detail(std::move(*info));
            else if (!info) ++traffic.malformed;
        } else if (primary && packet->message == MessageId{Frequency::low,314}) {
            auto balance=read_money_balance(*packet,identity);
            if (!balance) { ++traffic.malformed; continue; }
            if (callbacks.money_balance && (!balance_sequence || world::newer(packet->sequence,*balance_sequence))) {
                balance_sequence=packet->sequence;
                callbacks.money_balance(balance->balance);
            }
            if (balance->money && callbacks.money_transaction) callbacks.money_transaction(std::move(*balance->money));
            if (balance->transaction && callbacks.incoming_notification)
                callbacks.incoming_notification(std::move(*balance->transaction));
        } else if (primary && packet->message == MessageId{Frequency::low,134} || packet->message == MessageId{Frequency::low,135} || packet->message == MessageId{Frequency::low,188} || packet->message == MessageId{Frequency::low,190} || packet->message == MessageId{Frequency::low,194} || packet->message == MessageId{Frequency::low,195} || packet->message == MessageId{Frequency::low,300} || packet->message == MessageId{Frequency::low,301} || packet->message == MessageId{Frequency::low,302} || packet->message == MessageId{Frequency::low,303} || packet->message == MessageId{Frequency::low,344} || packet->message == MessageId{Frequency::low,346} || packet->message == MessageId{Frequency::low,348}) {
            if (auto notification=read_notification(*packet,identity); notification && callbacks.incoming_notification) callbacks.incoming_notification(std::move(*notification));
        } else if(packet->message==MessageId{Frequency::medium,9}) {
            if(auto properties=read_object_properties(*packet);!properties.empty() && callbacks.incoming_properties)
                callbacks.incoming_properties(std::move(properties));
        } else if(packet->message==MessageId{Frequency::low,387}) {
            if(auto data=read_agent_data(*packet,identity);data && callbacks.incoming_agent_data)callbacks.incoming_agent_data(std::move(*data));
        } else if(packet->message==MessageId{Frequency::low,236}) {
            if(auto names=read_avatar_names(*packet);!names.empty() && callbacks.incoming_avatar_names)
                callbacks.incoming_avatar_names(std::move(names));
        } else if(packet->message==MessageId{Frequency::low,238}) {
            if(auto names=read_group_names(*packet);!names.empty() && callbacks.incoming_group_names)
                callbacks.incoming_group_names(std::move(names));
        } else if(packet->message==MessageId{Frequency::low,196}) {
            if(auto chunk=read_parcel_overlay(*packet);chunk && region_handle && callbacks.incoming_parcel_overlay)callbacks.incoming_parcel_overlay(region_handle,std::move(*chunk));
            else if(!chunk)++traffic.malformed;
        } else if(packet->message==MessageId{Frequency::medium,10} || packet->message==MessageId{Frequency::low,162}) {
            if(auto quote=read_commerce_quote(*packet,region_handle);quote && callbacks.incoming_commerce)
                callbacks.incoming_commerce(std::move(*quote));
        } else if (primary && packet->message == MessageId{Frequency::low,254}) {
            if (auto said=read_group_chat_message(*packet); said && callbacks.incoming_group_chat) callbacks.incoming_group_chat(std::move(*said));
            else if (auto message=read_direct_message(*packet,identity); message && callbacks.incoming_dm) callbacks.incoming_dm(std::move(*message));
            else if (auto notification=read_notification(*packet,identity); notification && callbacks.incoming_notification) callbacks.incoming_notification(std::move(*notification));
        } else if (primary && packet->message == MessageId{Frequency::low,352}) {
            if(auto group=read_group_profile(*packet,identity);group && callbacks.incoming_group_profile)callbacks.incoming_group_profile(*group);
        } else if (primary && (packet->message == MessageId{Frequency::low,372} || packet->message == MessageId{Frequency::low,374} ||
                               packet->message == MessageId{Frequency::low,376} || packet->message == MessageId{Frequency::low,59})) {
            if(auto reply=read_group_reply(*packet,identity);reply && callbacks.incoming_group_reply)callbacks.incoming_group_reply(std::move(*reply));
        } else if (primary && packet->message == MessageId{Frequency::low,184}) {
            if(auto pick=read_avatar_pick(*packet,identity);pick && callbacks.incoming_pick)callbacks.incoming_pick(std::move(*pick));
        } else if (primary && (packet->message == MessageId{Frequency::low,219} || packet->message == MessageId{Frequency::low,204} ||
                               packet->message == MessageId{Frequency::low,216} || packet->message == MessageId{Frequency::low,205})) {
            if (auto reply=read_parcel_reply(*packet,identity); reply && callbacks.incoming_parcel_reply) callbacks.incoming_parcel_reply(std::move(*reply));
            else if (!reply) ++traffic.malformed;
        } else if (primary && packet->message == MessageId{Frequency::low,55}) {
            if (auto parcel=read_parcel_info(*packet,identity); parcel && callbacks.incoming_parcel_info) callbacks.incoming_parcel_info(std::move(*parcel));
        } else if (primary && packet->message == MessageId{Frequency::low,171}) {
            if (auto profile=read_avatar_profile(*packet,identity); profile && callbacks.incoming_profile) callbacks.incoming_profile(*profile);
        } else if (primary && packet->message == MessageId{Frequency::low,139}) {
            auto chat=read_chat_from_simulator(*packet);
            if (!chat) { ++traffic.malformed; continue; }
            if ((chat->type == 4 || chat->type == 5) && chat->source_type == 1 && callbacks.incoming_typing)
                callbacks.incoming_typing(std::move(*chat));
            else if (callbacks.incoming_chat && chat->audible != 255 && chat->type != 4 && chat->type != 5)
                callbacks.incoming_chat(std::move(*chat));
        } else if (packet->message == MessageId{Frequency::high,29} || packet->message == MessageId{Frequency::medium,13} ||
                   packet->message == MessageId{Frequency::medium,14}) {
            auto sound=world::decode_sound(*packet);
            if (!sound) { ++traffic.malformed; continue; }
            if (callbacks.incoming_sound) callbacks.incoming_sound(std::move(*sound));
        } else if (packet->message == MessageId{Frequency::low,148}) {
            traffic.region_packet_bytes=packet->payload.size();
            auto region = read_region(*packet,&traffic.region_rejected_at);
            if (!region) { ++traffic.malformed; if (is_primary() && callbacks.counters) callbacks.counters(traffic); continue; }
            // With a populated cache, ask for ObjectUpdateCached probes; otherwise full objects.
            cache_region.reset();
            if (callbacks.object_cache && region->id!=Uuid{}) cache_region=region->id;
            if (region->id!=Uuid{}) region_id=region->id;
            const bool probes=cache_region && callbacks.object_cache->populated(*cache_region);
            if (!send_packet(region_reply(identity,probes ? 0u : 2u))) co_return CircuitResult::network;
            region_ready = true;
            traffic.entry_flags|=2;
            region_name=region->name;
            if (callbacks.world) callbacks.world(std::move(*region),packet->sequence);
        } else if (packet->message == MessageId{Frequency::low,250}) {
            auto movement = read_movement(*packet,identity);
            if (!movement || !movement_sent || (!primary && !crossing) ||
                ((known_region || entered) && movement->region_handle!=region_handle)) { ++traffic.malformed; continue; }
            if (!movement_ready) {
                if (crossing && (!callbacks.accept_crossing || !callbacks.accept_crossing())) continue;
                movement->crossing=crossing;
                camera = movement->position; camera[2] += 2.f;
                region_handle = movement->region_handle;
                movement_ready = true;
                traffic.entry_flags|=4;
                if (!crossing && !send_packet(agent_update(identity,camera,callbacks.hide_group_title && callbacks.hide_group_title()))) co_return CircuitResult::network;
                last_camera = Clock::now()-50ms;last_update.reset();
                if (callbacks.world) {
                    callbacks.world(std::move(*movement),packet->sequence);
                    if (crossing && child_self) {
                        const auto sequence=child_self->sequence;
                        callbacks.world(std::move(*child_self),sequence);
                    }
                }
                child_self.reset();
                for (auto& held : before_movement) if (!deliver(std::move(held))) co_return protocol_failure(__LINE__);
                before_movement.clear();
            }
        } else if (packet->message == MessageId{Frequency::low,253}) {
            ++traffic.malformed;
        } else if (packet->message == MessageId{Frequency::low,163}) {
            if (auto reason=read_kick(*packet,identity)) {if (is_primary() && callbacks.kicked) callbacks.kicked(std::move(*reason)); handed_off_or_closed=true; co_return CircuitResult::disconnected;}
            ++traffic.malformed;
        } else if (packet->message == MessageId{Frequency::low,152}) {
            if (packet->payload.empty()) {handed_off_or_closed=true; io.ended="DisableSimulator"; co_return CircuitResult::simulator_disabled;}
            ++traffic.malformed;
        } else if (packet->message == MessageId{Frequency::high,11}) {
            const auto& p = packet->payload;
            if (p.size() < 3 || p[0] != 'L' || (std::size_t(p[1]) | (std::size_t(p[2]) << 8)) != p.size()-3) continue;
            auto patches = prism::decode_terrain(std::span(p).subspan(3));
            if (!patches) { ++traffic.malformed; continue; }
            for (auto& patch : *patches) { ++traffic.terrain_patches; if (callbacks.world) callbacks.world(std::move(patch),packet->sequence); }
        } else if (packet->message.frequency == Frequency::high && packet->message.number >= 12 && packet->message.number <= 15) {
            ++traffic.object_messages;
            std::vector<world::CachedBlock> cacheable;
            auto updates = world::decode_objects(*packet,cache_region ? &cacheable : nullptr);
            if (!updates) { ++traffic.malformed; continue; }
            for (auto& block:cacheable) callbacks.object_cache->store(*cache_region,std::move(block));
            for (auto& update : *updates) {
                const bool accepted = std::visit([&](auto& value) { return receive(Buffered{packet->sequence,std::move(value)}); },update);
                if (!accepted) co_return protocol_failure(__LINE__);
            }
        } else if (packet->message == MessageId{Frequency::low,158}) {
            auto appearance=avatar::decode_appearance(*packet);
            if (!appearance) { ++traffic.malformed; continue; }
            ++traffic.avatar_appearances;
            if (!receive(Buffered{packet->sequence,std::move(*appearance)})) co_return protocol_failure(__LINE__);
        } else if (packet->message == MessageId{Frequency::high,20}) {
            auto animations=avatar::decode_animations(*packet);
            if (!animations) { ++traffic.malformed; continue; }
            ++traffic.avatar_animations;
            if (!receive(Buffered{packet->sequence,std::move(*animations)})) co_return protocol_failure(__LINE__);
        } else if (packet->message == MessageId{Frequency::high,30}) {
            auto animations=avatar::decode_object_animations(*packet);
            if (!animations) { ++traffic.malformed; continue; }
            ++traffic.object_animations;
            if (!receive(Buffered{packet->sequence,std::move(*animations)})) co_return protocol_failure(__LINE__);
        } else if(packet->message==MessageId{Frequency::medium,17}) {
            auto looks=avatar::decode_look_at(*packet);
            if(!looks) {++traffic.malformed;continue;}
            for(auto& look:*looks)if(!receive(Buffered{packet->sequence,std::move(look)}))co_return protocol_failure(__LINE__);
        } else if (packet->message == MessageId{Frequency::high,31}) {
            const auto& payload=packet->payload;
            if (payload.size()<4) { ++traffic.malformed; continue; }
            const auto method=std::uint16_t(payload[0]|(std::uint16_t(payload[1])<<8));
            const auto size=std::uint16_t(payload[2]|(std::uint16_t(payload[3])<<8));
            if (std::size_t(size)!=payload.size()-4) { ++traffic.malformed; continue; }
            if (method==0x4175) {
                const std::string_view notation(reinterpret_cast<const char*>(payload.data()+4),size);
                auto update=material::parse_override(notation);
                if (!update) { ++traffic.malformed; continue; }
                if (!receive(Buffered{packet->sequence,std::move(*update)})) co_return protocol_failure(__LINE__);
                ++traffic.material_overrides;
            }
        } else if (packet->message == MessageId{Frequency::high,16}) {
            const auto& p = packet->payload;
            if (p.empty() || p.size() != 1+std::size_t(p[0])*4) { ++traffic.malformed; continue; }
            for (std::size_t i = 0; i < p[0]; ++i) {
                const auto j = 1+i*4;
                const auto id = std::uint32_t(p[j]) | (std::uint32_t(p[j+1]) << 8) | (std::uint32_t(p[j+2]) << 16) |
                                (std::uint32_t(p[j+3]) << 24);
                ++traffic.removed_objects;
                if (!receive(Buffered{packet->sequence,RemovedObject{id}})) co_return protocol_failure(__LINE__);
            }
        }
        if (!entered && circuit_acked && region_ready && (known_region || movement_ready)) {
            entered = true;
            if (is_primary()) settle_due=Clock::now()+2s;
            if (is_primary() && callbacks.money_balance && !send_packet(money_balance_request(identity))) co_return CircuitResult::network;
            if (is_primary() && callbacks.incoming_dm && !send_packet(retrieve_direct_messages(identity))) co_return CircuitResult::network;
            if (is_primary() && callbacks.entered) callbacks.entered();
        }
    }
    if (is_primary() && callbacks.counters) callbacks.counters(traffic);
    co_return CircuitResult::cancelled;
}

}

CircuitResult run_circuit(const CircuitIdentity& identity,std::string_view address,std::uint16_t port,
                          std::stop_token stop,const std::atomic_bool& logout,const CircuitCallbacks& callbacks,
                          CircuitTiming timing) {
    SimulatorCallbacks events;
    events.world=[&](WorldEvent value,std::uint32_t sequence,std::optional<std::uint64_t>,bool) {
        if (callbacks.world) callbacks.world(std::move(value),sequence);
    };
    events.overrides=[&](std::uint64_t) {
        return callbacks.material_overrides ? callbacks.material_overrides() : std::deque<material::OverrideUpdate>{};
    };
    const auto result=run_simulators(identity,address,port,stop,logout,callbacks,events,timing);
    return result==CircuitResult::simulator_disabled ? CircuitResult::disconnected : result;
}

CircuitResult run_simulators(const CircuitIdentity& identity,std::string_view address,std::uint16_t port,
                             std::stop_token stop,const std::atomic_bool& logout,const CircuitCallbacks& callbacks,
                             const SimulatorCallbacks& events,CircuitTiming timing) {
    struct Peer {
        TeleportFinish endpoint;
        std::optional<std::uint64_t> handle;
        CircuitCallbacks callbacks;
        CircuitIo io;
        std::optional<Region> region;
        std::uint32_t region_sequence=0;
        std::optional<Circuit> circuit;
    };
    if (stop.stop_requested()) return CircuitResult::cancelled;
    if (address.empty() || address.size()>15 || !port) return CircuitResult::protocol;
    Winsock winsock;
    if (!winsock.ready) return CircuitResult::network;
    Socket socket_handle{socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP)};
    u_long nonblocking=1;
    if (socket_handle.value==INVALID_SOCKET || ioctlsocket(socket_handle.value,FIONBIO,&nonblocking)==SOCKET_ERROR)
        return CircuitResult::network;
    const int receive_bytes=2*1024*1024;
    setsockopt(socket_handle.value,SOL_SOCKET,SO_RCVBUF,reinterpret_cast<const char*>(&receive_bytes),sizeof(receive_bytes));
    constexpr std::size_t peer_limit=32;
    std::uint64_t primary=0, next_peer=1;
    std::map<std::uint64_t,Peer> peers;
    std::optional<std::uint64_t> origin, target;
    Clock::time_point crossing_deadline;
    std::optional<Clock::time_point> primary_disabled;
    std::deque<TeleportFinish> early_seeds;
    const auto offset=[&](const Peer& peer) -> Vec3 {
        return origin && peer.handle ? region_offset(*peer.handle,*origin) : Vec3{};
    };
    const auto add_peer=[&](std::uint64_t id,TeleportFinish endpoint,std::optional<std::uint64_t> handle) {
        sockaddr_in remote{};
        remote.sin_family=AF_INET;remote.sin_port=htons(endpoint.port);
        if (InetPtonA(AF_INET,endpoint.address.c_str(),&remote.sin_addr)!=1) return false;
        auto& peer=peers.try_emplace(id).first->second;
        peer.io={socket_handle.value,remote};
        peer.endpoint=std::move(endpoint);
        peer.handle=handle;
        peer.callbacks=callbacks;
        peer.callbacks.primary=[&,id]{return id==primary;};
        peer.callbacks.crossing_requested=[&,id]{return target==id && id!=primary;};
        peer.callbacks.accept_crossing=[&,id] {
            if (target!=id || logout || Clock::now()>=crossing_deadline) return false;
            primary=id;
            primary_disabled.reset();
            target.reset();
            if (events.promoted) events.promoted(id);
            if (events.world && peer.region) events.world(*peer.region,peer.region_sequence,peer.handle,true);
            return true;
        };
        peer.callbacks.world=[&,id](WorldEvent value,std::uint32_t sequence) {
            if (const auto* movement=std::get_if<Movement>(&value)) {
                peer.handle=movement->region_handle;
                if (!origin) origin=peer.handle;
            }
            if (const auto* region=std::get_if<Region>(&value);region && (!peer.region || world::newer(sequence,peer.region_sequence))) {
                peer.region=*region;peer.region_sequence=sequence;
            }
            if (events.world) events.world(std::move(value),sequence,peer.handle,id==primary);
        };
        peer.callbacks.camera=[&]() -> std::optional<CameraView> {
            auto view=callbacks.camera ? callbacks.camera() : std::nullopt;
            if (view) {const auto delta=offset(peer);view->position[0]-=delta[0];view->position[1]-=delta[1];}
            return view;
        };
        peer.callbacks.input=[&]() -> std::optional<AgentInput> {
            auto input=callbacks.input ? callbacks.input() : std::nullopt;
            if (input) {const auto delta=offset(peer);input->camera.position[0]-=delta[0];input->camera.position[1]-=delta[1];}
            return input;
        };
        peer.callbacks.material_overrides=[&,id] {
            if (events.overrides) return events.overrides(id);
            return std::deque<material::OverrideUpdate>{};
        };
        peer.circuit.emplace(poll_circuit(identity,peer.endpoint.address,peer.endpoint.port,stop,logout,peer.callbacks,timing,peer.io,handle));
        return true;
    };
    if (!add_peer(0,{std::string(address),{},port,0},std::nullopt)) return CircuitResult::network;
    const auto same_host=[](const TeleportFinish& a,const TeleportFinish& b) {return a.address==b.address && a.port==b.port;};
    std::array<std::uint8_t,65535> buffer{};
    // What reached the socket at all, so a silent circuit can be told apart from packets that arrived and were dropped.
    std::uint64_t socket_in=0,strangers=0,resets=0,http_at_last=0; Clock::time_point socket_last{}; sockaddr_in stranger{};
    // Child circuits that already ended, newest last, so a report still shows them.
    struct Ended { std::uint64_t id; std::string name; std::optional<std::uint64_t> handle; CircuitIo io; CircuitResult result; Clock::time_point at; };
    std::deque<Ended> ended;
    const auto report=[&](std::string why) {
        const auto now=Clock::now();
        const auto ago=[&](Clock::time_point at) {
            if (at==Clock::time_point{}) return std::string("never");
            char text[32]; std::snprintf(text,sizeof text,"%.1f s ago",std::chrono::duration<double>(now-at).count()); return std::string(text);
        };
        const auto where=[](const sockaddr_in& at) {char text[INET_ADDRSTRLEN]{};InetNtopA(AF_INET,&at.sin_addr,text,sizeof text);return std::string(text)+':'+std::to_string(ntohs(at.sin_port));};
        const auto message=[](MessageId id) {return std::string(id.frequency==Frequency::high ? "High " : id.frequency==Frequency::medium ? "Medium " : "Low ")+std::to_string(id.number);};
        constexpr const char* results[]{"cancelled","logged out","disconnected","simulator disabled","network","timeout","protocol","teleported"};
        std::string out=std::move(why)+"; socket: "+std::to_string(socket_in)+" packets, last "+ago(socket_last)+", "+std::to_string(strangers)+" from unknown senders";
        if (strangers) out+=" (last "+where(stranger)+')';
        out+=", "+std::to_string(resets)+" port unreachable, "+std::to_string(counters::io.http_in.load()-http_at_last)+" HTTP bytes received since the last packet";
        if (target) out+="; crossing to circuit "+std::to_string(*target)+" pending";
        const auto describe=[&](std::string label,std::uint64_t id,const std::string& name,std::optional<std::uint64_t> handle,const CircuitIo& io,std::optional<CircuitResult> result) {
            out+="; "+label+" circuit "+std::to_string(id);
            if (!name.empty()) out+=" "+name;
            if (handle) out+=" ("+std::to_string((*handle>>32)/256)+','+std::to_string((*handle&0xffffffffu)/256)+')';
            out+=" at "+where(io.remote)+": "+std::to_string(io.packets_in)+" in, last "+ago(io.last_in);
            if (io.packets_in) out+=" ("+message(io.last_message)+')';
            if (result) out+=", ended "+std::string(results[std::size_t(*result)]);
            if (*io.ended) out+=", "+std::string(io.ended);
            if (io.logout_unanswered) out+=", logout unanswered";
        };
        for (const auto& [id,peer]:peers)
            describe(id==primary ? "agent" : "child",id,peer.region ? peer.region->name : std::string{},peer.handle,peer.io,peer.circuit->done() ? std::optional(peer.circuit->result()) : std::nullopt);
        for (const auto& gone:ended) describe("child (closed "+ago(gone.at)+")",gone.id,gone.name,gone.handle,gone.io,gone.result);
        if (events.ended) events.ended(std::move(out));
    };
    while (!stop.stop_requested()) {
        if (target && (Clock::now()>=crossing_deadline || logout)) target.reset();
        if (events.notices && !logout) for (auto& notice:events.notices()) {
            const auto source=peers.find(notice.source);
            if (source==peers.end() || (source->second.circuit->done() &&
                (notice.source!=primary || source->second.circuit->result()!=CircuitResult::simulator_disabled))) continue;
            auto& endpoint=notice.endpoint;
            const bool seed_only=notice.kind==SimulatorNotice::Kind::seed;
            const bool crossing=notice.kind==SimulatorNotice::Kind::cross;
            if (crossing && notice.source!=primary) continue;
            auto found=std::find_if(peers.begin(),peers.end(),[&](const auto& entry){return same_host(entry.second.endpoint,endpoint);});
            if (found!=peers.end() && !seed_only && found->second.handle && *found->second.handle!=endpoint.handle) continue;
            if (found==peers.end()) {
                if (seed_only) {
                    if (early_seeds.size()==peer_limit) early_seeds.pop_front();
                    early_seeds.push_back(std::move(endpoint));
                    continue;
                }
                if (peers.size()>=peer_limit || std::any_of(peers.begin(),peers.end(),[&](const auto& entry){return entry.second.handle==endpoint.handle;})) continue;
                const auto id=next_peer++;
                if (!add_peer(id,endpoint,endpoint.handle)) continue;
                found=peers.find(id);
                auto early=std::find_if(early_seeds.begin(),early_seeds.end(),[&](const auto& seed){return same_host(seed,endpoint);});
                if (early!=early_seeds.end()) {
                    if (endpoint.seed.empty()) endpoint.seed=std::move(early->seed);
                    early_seeds.erase(early);
                }
            }
            if (found->first==primary) continue;
            if (events.seed && !endpoint.seed.empty() && found->second.handle) {
                endpoint.handle=*found->second.handle;
                events.seed(found->first,endpoint);
            }
            if (crossing && target!=found->first) {
                target=found->first;
                crossing_deadline=Clock::now()+timing.entry_timeout;
            }
        }
        for (auto it=peers.begin();it!=peers.end();) {
            const auto id=it->first;
            auto& peer=it->second;
            if (!peer.circuit->done()) peer.circuit->step();
            if (!peer.circuit->done()) {++it;continue;}
            if (id==primary) {
                const auto result=peer.circuit->result();
                if (result==CircuitResult::simulator_disabled && events.notices && !primary_disabled)
                    primary_disabled=Clock::now();
                const bool awaiting_notice=primary_disabled && Clock::now()-*primary_disabled<2s;
                if ((!target && !awaiting_notice) || result==CircuitResult::teleported || logout) {
                    if (result!=CircuitResult::teleported && result!=CircuitResult::logged_out && !logout) report("agent circuit ended");
                    return result;
                }
                ++it;continue;
            }
            if (target==id) target.reset();
            if (ended.size()>=16) ended.pop_front();
            ended.push_back({id,peer.region ? peer.region->name : std::string{},peer.handle,peer.io,peer.circuit->result(),Clock::now()});
            if (events.left) events.left(id);
            if (events.world && peer.handle) events.world(SimulatorLeft{},0,peer.handle,false);
            it=peers.erase(it);
        }
        fd_set readable; FD_ZERO(&readable);FD_SET(socket_handle.value,&readable);
        timeval wait{0,10000};
        if (select(0,&readable,nullptr,nullptr,&wait)==SOCKET_ERROR) {report("select failed, error "+std::to_string(WSAGetLastError()));return CircuitResult::network;}
        if (!FD_ISSET(socket_handle.value,&readable)) continue;
        for (unsigned count=0;count<256 && !stop.stop_requested();++count) {
            sockaddr_in sender{};int sender_size=sizeof(sender);
            const auto size=recvfrom(socket_handle.value,reinterpret_cast<char*>(buffer.data()),int(buffer.size()),0,
                                     reinterpret_cast<sockaddr*>(&sender),&sender_size);
            if (size==SOCKET_ERROR) {
                const auto error=WSAGetLastError();
                if (error==WSAEWOULDBLOCK) break;
                if (error==WSAECONNRESET) {++resets;continue;}
                report("receive failed, error "+std::to_string(error));
                return CircuitResult::network;
            }
            if (!size) continue;
            ++socket_in; socket_last=Clock::now(); http_at_last=counters::io.http_in.load(std::memory_order_relaxed);
            counters::add(counters::io.udp_packets_in,1);counters::add(counters::io.udp_in,std::uint64_t(size));
            const auto found=std::find_if(peers.begin(),peers.end(),[&](const auto& entry) {
                const auto& remote=entry.second.io.remote;
                return sender.sin_port==remote.sin_port && sender.sin_addr.s_addr==remote.sin_addr.s_addr;
            });
            if (found==peers.end()) {++strangers;stranger=sender;continue;}
            if (found->second.circuit->done()) continue;
            auto& peer=found->second;
            peer.io.packet=std::span(buffer).first(std::size_t(size));
            peer.circuit->step();
            peer.io.packet={};
        }
    }
    return CircuitResult::cancelled;
}

}
