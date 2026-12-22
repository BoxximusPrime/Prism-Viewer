#pragma once
// RLV and RLVa: commands the agent's own scripted objects give the viewer with llOwnerSay("@..."). doc/rlv.md is the
// design and who enforces what; doc/rlv-reference.md and doc/rlva-reference.md say what each command means. Written
// from public documentation: no other viewer's source was read.
//
// This is the engine: it reads commands, keeps every object's restrictions, answers what is restricted, and calls the
// parts of the viewer that registered for a query or a forced action. It knows nothing of the session, the interface or
// the scene. Main thread only: no lock, never called from the circuit, the renderer or a worker (those are handed
// copies). A Host member, an AddCheck and a query handler may ask the engine anything but change nothing while they are
// asked. A forced action and a ChangeHandler may also give commands (message(), set_enabled(), reset()): the engine never
// walks a list across a call out.
#include "session_messages.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace prism::rlv {
using session::Uuid;
using session::Vec3;
using Clock=std::chrono::steady_clock;

// What Prism answers to @version and its kin: the protocol and RLVa versions whose behaviour it follows. The last two
// digits of the implementation number name the viewer; there is no public list of them, so Prism's are 00.
inline constexpr std::string_view protocol_version="3.4.3",rlva_version="2.4.2";
inline constexpr std::uint32_t protocol_number=3040300,rlva_number=2040200;
inline constexpr float default_reach=1.5f;       // metres: @sittp, @fartouch and @tplocal without a distance
inline constexpr float default_view_angle=1.0471976f; // 60 degrees: a zoom multiplier of 1
// What a script can make the engine keep. Commands past these are refused, or dropped and logged.
// max_announced is the lines @notify may cause in one message or one frame: each command makes one for every listener.
inline constexpr std::size_t max_message=4096,max_waiting=4096,max_waiting_each=512,max_entries=8192,max_entries_each=1024,
    max_objects=512,max_spheres=6,max_notify=64,max_notify_each=16,max_announced=1024;
inline constexpr std::size_t reply_bytes=1023,negative_reply_bytes=254; // what each kind of channel carries
// A query's answer for having nothing sent at all, not even the empty line (@getenv_preset).
inline const std::string silent(1,'\0');

// Every restriction, by its present name. Older names (touchfar, camunlock, camdistmax, camzoommin...) read as these;
// an entry keeps the name it was given, because only that name removes it.
enum class Behaviour : std::uint8_t {
    // Wearing (rlv_wardrobe)
    detach,addattach,remattach,addoutfit,remoutfit,defaultwear,unsharedwear,unsharedunwear,sharedwear,sharedunwear,
    attachthis,attachallthis,detachthis,detachallthis,attachthis_except,attachallthis_except,detachthis_except,detachallthis_except,
    acceptpermission,denypermission,
    // Talking (rlv_chat, and its glue in ui_rlv_chat)
    sendchat,chatshout,chatnormal,chatwhisper,redirchat,rediremote,emote,recvchat,recvchatfrom,recvemote,recvemotefrom,
    sendgesture,sendchannel,sendchannel_except,sendim,sendimto,recvim,recvimfrom,startim,startimto,share,
    // Going places and acting on the world (rlv_world)
    tplm,tploc,tplocal,tplure,accepttp,tprequest,accepttprequest,sittp,standtp,sit,unsit,fly,jump,temprun,alwaysrun,allowidle,
    edit,editobj,editworld,editattach,rez,buy,pay,
    fartouch,touchall,touchworld,touchattach,touchattachself,touchattachother,touchthis,touchhud,touchme,interact,setgroup,
    // What is shown (rlv_names)
    showinv,viewnote,viewscript,viewtexture,showworldmap,showminimap,showloc,shownames,shownametags,shownearby,
    showhovertextall,showhovertext,showhovertexthud,showhovertextworld,
    // Camera, sky and vision (rlv_view)
    showself,showselfhead,setdebug,setenv,setcam,setcam_avdistmin,setcam_avdistmax,setcam_origindistmin,setcam_origindistmax,
    setcam_fovmin,setcam_fovmax,setcam_avdist,setcam_textures,setcam_unlock,setcam_mouselook,setcam_eyeoffset,
    setcam_eyeoffsetscale,setcam_focusoffset,camdrawmin,camdrawmax,camdrawalphamin,camdrawalphamax,camdrawcolor,
    viewtransparent,viewwireframe,setoverlay,setoverlay_touch,setsphere,
    // The engine's own
    notify,permissive,
    count
};
std::string_view name(Behaviour); // as scripts write it

// How an entry acts. A restriction, a value ("fartouch:3") and a target ("sendimto:<uuid>") each restrict; an
// exception ("recvim:<uuid>") only frees its target from a restriction and restricts nothing itself.
//   restriction  no option. The switches that only allow or listen (@emote, @acceptpermission, @denypermission,
//                @permissive) are held the same way, and so is @setsphere.
//   value        a number, a range, a vector or a texture: "fartouch:3", "sendim:0;20", "redirchat:5",
//                "setcam_textures:<uuid>", "notify:5;tp". A plain form with a default is one too (@fartouch=n is 1.5 m).
//   target       names what is blocked: a person, a prim, a channel, an attachment point, a layer or a folder. The plain
//                form of a behaviour that only blocks what it names (@startimto=n) is a target naming nothing.
//   exception    what a behaviour leaves alone; also @accepttp, @accepttprequest and @touchme, which only allow.
enum class Role : std::uint8_t { restriction, value, target, exception };
struct Entry {
    Uuid object{};                 // the prim that gave it
    Behaviour behaviour{};
    Role role=Role::restriction;
    bool secure=false;             // given with the _sec form
    std::string name,option;       // as given, lower case: what @getstatus lists and what removes it
    bool has_option=false;         // "@detachthis:=n" (all of #RLV) has an empty one, "@detachthis=n" (my folder) none
    Uuid target{};                 // an option that is an id
    std::optional<double> value;   // an option that is a number, or the default of a plain form that has one. The view
                                   // angle for camzoommin and camzoommax; the channel for notify and redirchat
    std::optional<double> value2;  // "<min>;<max>": the second
    std::uint64_t serial=0;        // grows in the order given
    bool operator==(const Entry&) const=default;
    std::string text() const {return has_option ? name+":"+option : name;} // "recvim:<uuid>"
    bool restricts() const {return role!=Role::exception;}
};

// Whether an object that gave commands is still about; `worn` when it is, as part of an attachment of the agent's.
enum class Presence : std::uint8_t { unknown, present, worn, absent };
// What the engine asks of the viewer. Unset members mean "not known" and do nothing.
struct Host {
    // Says text on a channel for a script to hear, without a trace in the person's chat. Any channel but 0. Text may be
    // empty and is already cut to what the channel carries. It must not lose a burst of a few hundred.
    std::function<void(std::int32_t channel,const std::string& text)> reply;
    // Each object's, in the order asked (sorted by id). All are asked at once, twice a second, so that one pass over the
    // scene can answer for them.
    std::function<std::vector<Presence>(std::span<const Uuid> objects)> presence;
    std::function<Uuid(const Uuid& object)> root;     // its linkset's root prim; itself when unknown
    std::function<bool(const Uuid& object)> worn;     // it is part of an attachment of the agent's
    // Metres to an avatar, height counted; infinity for one out of sight. Unset: all are out of sight.
    std::function<double(const Uuid& avatar)> distance;
    std::function<std::string()> viewer_version;      // "0.3.0"
    std::function<void(const std::string& line)> log; // commands and what came of them, when logging is on
};

enum class Result : std::uint8_t {
    ok,
    unknown,   // no such command
    option,    // the option is missing, not wanted, or can't be read
    parameter, // not n, y, add, rem, force or a channel that can be answered on
    refused,   // a restriction forbids it, only one object may hold it and one does, or a limit is reached
    unheld,    // =y for something this object did not hold (harmless)
    failed     // understood and allowed, and could not be done
};
std::string_view name(Result);
struct Call {
    Uuid object{};             // who asked; the prim, not the root
    std::string name,option;   // lower case; the option without its colon. The name is whole: "setenv_daytime"
    bool has_option=false;     // "@detachthis:=n" gives an empty one, "@detachthis=n" gives none
    std::string raw_option;    // the option as sent, for names whose case matters
};
using ForceHandler=std::function<Result(const Call&)>;
// The answer, or none for an option it can't answer: an empty line is then sent, so that a script does not wait. `silent`
// has nothing sent.
using QueryHandler=std::function<std::optional<std::string>(const Call&)>;
// Told of each entry after it is added or removed, when the engine already answers for the new state. A clear, an object
// that went away, a reset and switching off tell of each one (after all of them are gone).
struct Change { Entry entry; bool added=false; };
using ChangeHandler=std::function<void(const Change&)>;
// Asked before an entry is added, also one the object already holds: anything but ok refuses it (a folder that is not there).
using AddCheck=std::function<Result(const Entry&)>;

class Engine {
public:
    Engine(); // registers the engine's own checks: one holder for @setcam, @setenv and @setdebug, six spheres, how many listen
    Engine(const Engine&)=delete;
    Engine& operator=(const Engine&)=delete;
    void set_host(Host host) {host_=std::move(host);}

    // ---- Registering (each part once, at start; the names are what @getcommand lists)
    // A name that is unlisted works and is not listed: setrot, and the modifiers of setsphere and setoverlay. A synonym is
    // registered as a name of its own. The handler runs inside Acting for the object that asked: held() then leaves that
    // object's own restrictions out. Ask held_by() as well where its own count too (@sit).
    void on_force(std::string_view name,ForceHandler,bool listed=true);
    void on_query(std::string_view name,QueryHandler,bool listed=true);
    // Every name that begins with `prefix` and was not registered by itself: "setenv_", "getdebug_". Never listed.
    void on_force_family(std::string_view prefix,ForceHandler);
    void on_query_family(std::string_view prefix,QueryHandler);
    // Several checks of one behaviour must all say ok.
    void on_add(Behaviour,AddCheck);
    void on_change(ChangeHandler);
    // Called at the end of each message, once its commands have run: forced wearing and sky changes are applied together.
    void on_message_end(std::function<void()>);
    // For what an object forced and is to end with it, though it holds nothing: while kept, it is looked for as those that
    // hold something are. on_gone is told of each object that is gone or that the person blocked, which ends the keeping;
    // not at a reset or when switched off.
    void keep(const Uuid& object,bool kept);
    void on_gone(std::function<void(const Uuid&)>);

    // ---- On and off. Off drops everything held (telling on_change) and ignores commands. Off is how it starts.
    void set_enabled(bool);
    bool enabled() const {return enabled_;}
    // Forgets everything without a word to any script, telling on_change: a logout, or a new login. Enabled stays as it is;
    // ready is off again and presence paused.
    void reset();
    // Commands wait until the viewer can act on them (login, inventory's folders), and run in the order they came.
    // @version and its kin, @getblacklist and @getcommand are answered at once. Region changes do not need this. What waited
    // runs for `limit` at most (one message always): where that is not all of it, it is not ready yet; ask again next frame.
    void set_ready(bool,Clock::duration limit=Clock::duration::max());
    bool ready() const {return ready_;}

    // ---- Commands
    static bool is_command(std::string_view text) {return text.size()>1 && text.front()=='@';}
    // One owner-say line as it was said, with its "@": blanks count, also at its ends. False when switched off (the line is
    // then ordinary chat) or not a command.
    bool message(const Uuid& object,std::string_view name,std::string_view text);
    // Once a frame, also while minimised: collects objects that are gone. One that was seen goes after 10 s out of sight
    // and silent (a command shows that it is there); one never seen, 3 minutes after it last spoke, since attachments can
    // take that long to arrive at login. After a pause, what was worn counts as not seen yet.
    void update(Clock::time_point now);
    // While set, nothing is collected: teleporting, crossing, or just arrived.
    void set_presence_paused(bool paused) {presence_paused_=paused;}
    bool presence_paused() const {return presence_paused_;}
    // Lets go of what the objects `which` picks hold and have waiting, as if each had gone away: the person blocked them.
    // `which` is asked of every object that holds something or waits, with the name it last spoke with.
    void forget(const std::function<bool(const Uuid& object,const std::string& name)>& which);
    // A line to every object that asked with @notify and whose filter it passes; text starts with "/". For what is no change
    // of a restriction ("/attached legally chest"): the engine announces those itself.
    void announce(std::string_view text) {announce(text,text);}

    // ---- What is restricted. All are cheap (a counter test when nothing of the kind is held) and may be asked every frame.
    // Two rules hold for all of them but held_by, held_by_other and entries(): inside Acting, the acting object's own
    // restrictions are left out and its exceptions still count; and while an object holds @setcam, only its setcam_* entries
    // count (the others' come back when it lets go).
    bool any() const {return enabled_ && !entries_.empty();}
    // Anything of the behaviour is there, exceptions included: the test before any work.
    bool present(Behaviour behaviour) const {return enabled_ && !index_[std::size_t(behaviour)].empty();}
    // It restricts by itself: a plain form or a value. A target is not enough (ask targeted), nor an exception.
    bool held(Behaviour) const;
    bool held_by(Behaviour,const Uuid& object) const;
    bool held_by_other(Behaviour,const Uuid& object) const;
    // Whether the behaviour's plain restriction leaves `target` alone: nothing plain is held, or the exceptions that count
    // (any object's; for _sec or @permissive, those of every object holding it) name it. Forms with an option of their own
    // ("sendim:0;20", "shownametags:10") are not considered: read them with of() or lowest().
    bool allowed(Behaviour,const Uuid& target) const;
    // The same for an exception named by a number or text (@sendchannel:5).
    bool allowed(Behaviour,std::string_view option) const;
    // A target entry names it (@sendimto, @recvimfrom, @editobj, @touchthis, @sendchannel_except by its option). Exceptions
    // of the general command do not lift it.
    bool targeted(Behaviour,const Uuid& target) const;
    bool targeted(Behaviour,std::string_view option) const;
    // An exception that stands alone: @accepttp and @accepttprequest with this target or with none (anyone). For @touchme
    // the target is a prim, and any prim of the linkset that asked passes.
    bool granted(Behaviour,const Uuid& target) const;
    // The effective value among value entries; none when nothing holds one.
    std::optional<double> lowest(Behaviour) const;
    std::optional<double> highest(Behaviour) const;
    // Every entry of a behaviour that counts, oldest first, exceptions included. The pointers last until the next command.
    std::vector<const Entry*> of(Behaviour) const;
    const std::vector<Entry>& entries() const {return entries_;} // in the order given; empty when off
    // Every object that holds something, in the order they first gave it, and the name each last spoke with.
    std::vector<Uuid> objects() const;
    std::string object_name(const Uuid&) const;
    // Grows with every change to what is held: a window or a drawn list compares it.
    std::uint64_t revision() const {return revision_;}

    // While one lives, an object acts through the viewer: held(), allowed(), lowest() and the rest leave out its own
    // restrictions, as RLVa exempts a forced action from its sender's. Checks deep in the session then need no argument. The
    // engine makes one round every force handler; for something done later, keep the object's id and make another then.
    class Acting {
    public:
        Acting(Engine& engine,const Uuid& object):engine_(engine),before_(engine.acting_) {engine.acting_=object;}
        ~Acting() {engine_.acting_=before_;}
        Acting(const Acting&)=delete;
        Acting& operator=(const Acting&)=delete;
    private:
        Engine& engine_;
        std::optional<Uuid> before_;
    };
    std::optional<Uuid> acting() const {return acting_;}
    // What @version ("RestrainedLife") and @versionnew ("RestrainedLove") answer.
    std::string version(std::string_view brand) const;

    const Host& host() const {return host_;}
private:
    friend class Acting;
    struct Waiting { Uuid object{}; std::string name,text; };
    struct Speaker {
        std::string name;
        bool seen=false,worn=false; // since the last pause, when it is worn; as it was when last seen
        std::optional<Clock::time_point> heard,missing; // when it last spoke; since when it is out of sight
    };
    struct Command { std::string name,option,raw_option,parameter; bool has_option=false,has_parameter=false; };
    static Command parse(std::string_view command);
    static bool early(const Command&); // answered before the viewer is ready
    void run_message(const Uuid& object,const std::string& text);
    Result run(const Uuid& object,const Command&);
    Result add(const Uuid& object,const Command&);
    Result remove(const Uuid& object,const Command&);
    void drop(const std::function<bool(const Entry&)>& gone,bool tell_scripts);
    void changed(const Entry&,bool added);
    void announce(std::string_view text,std::string_view matched);
    void index();
    void forget_silent(); // those of spoke_ that hold nothing and are not kept
    void leave(const std::vector<Uuid>& objects,std::string_view why);
    std::optional<std::string> own_query(const Call&,bool& known) const;
    std::string commands(std::string_view option,bool& read) const; // @getcommand
    std::string status(const Uuid* object,std::string_view option) const; // @getstatus, @getstatusall
    void reply(std::int32_t channel,std::string text);
    bool counts(const Entry&) const;
    bool strict(const Entry&) const; // the exceptions of its own object are the ones that count
    template<class Names> bool excepted(Behaviour,const Names&) const;
    template<class Names> bool blocked(Behaviour,const Names&) const;
    void log(const std::string& line) const {if(host_.log)host_.log(line);}
    struct Force { ForceHandler handler; bool listed=true; };
    struct Query { QueryHandler handler; bool listed=true; };
    Host host_;
    std::map<std::string,Force,std::less<>> force_,force_families_;
    std::map<std::string,Query,std::less<>> query_,query_families_;
    std::multimap<Behaviour,AddCheck> checks_;
    std::vector<ChangeHandler> listeners_;
    std::vector<std::function<void()>> message_ends_;
    std::vector<Entry> entries_;                                                        // in the order given
    std::array<std::vector<std::uint32_t>,std::size_t(Behaviour::count)> index_{};      // each behaviour's places in it
    std::map<Uuid,Speaker> speakers_;                                                   // who holds something, or is kept
    std::vector<Uuid> kept_;
    std::vector<std::function<void(const Uuid&)>> gone_;
    std::vector<Uuid> spoke_;                                                           // since the outermost message began
    std::vector<Waiting> waiting_;
    std::optional<Uuid> acting_;
    std::optional<Clock::time_point> now_;
    Clock::time_point next_collect_{};
    std::uint64_t revision_=1,next_serial_=1,epoch_=0; // epoch_ grows when everything is forgotten: a message under way stops
    unsigned depth_=0;
    std::size_t announced_=0; // lines to listeners since the outermost message or the frame began
    bool enabled_=false,ready_=false,presence_paused_=true;
};

// ---- Reading options, shared by the parts
std::string lower(std::string_view);                               // ASCII
std::vector<std::string_view> split(std::string_view,char separator); // keeps empty fields
std::optional<double> number(std::string_view);                    // the number text begins with ("5abc" is 5); finite only
std::optional<double> whole_number(std::string_view);              // text that is a number and nothing else
std::optional<Vec3> vector(std::string_view,char separator='/');   // exactly three
std::string_view cut_utf8(std::string_view,std::size_t bytes);     // at most that many bytes, no character split
// An attachment point by its RLV name ("chest", "center 2"): its number, 1 to 55. Whole names only.
std::optional<std::uint8_t> attachment_point(std::string_view name);
std::string_view attachment_point_name(std::uint8_t point);        // empty for none
// A point group: head, torso, arms, legs, hud. Empty when it is not one. Points 1 to 40 are grouped as in Linden's
// data/avatar/avatar_lad.xml; the later ones, which that file puts in no such group, by where they are on the body.
std::span<const std::uint8_t> attachment_group(std::string_view name);
// A clothing layer or body part by its RLV name ("shirt", "skin"): its wearable type.
std::optional<std::uint8_t> clothing_layer(std::string_view name);
std::string_view clothing_layer_name(std::uint8_t wearable);
}
