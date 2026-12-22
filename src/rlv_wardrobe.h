#pragma once
// RLV and what the agent wears (doc/rlv.md): locks on attachments, clothing and folders, what may be worn or taken off,
// forced wearing and its queries, over InventoryManager and the #RLV tree (rlv_shared.h). Main thread only.
//
// It works on copies, taken when a command, a window or a frame with something held needs them: the attachments the avatar
// shows, the outfit folder, and #RLV. Locks are worked out from those and from the engine's entries, again when either
// changes. Nothing is copied while nothing about wearing is held.
//
//   The person's changes  go through InventoryManager, which asks may_wear and may_take_off for each item.
//   Forced changes        are picked with the locks of that moment, collected, and handed to InventoryManager as one change
//                         at the end of the message; or before that when the same message changes a lock, so that
//                         "@attach:x=force,addoutfit=n" still wears x.
//   What the region does  is only seen: something put on against a lock is taken off, and something locked that came off
//                         is put back at its point (update).
#include "inventory_manager.h"
#include "rlv_shared.h"

namespace prism::rlv {
// What the wearing restrictions forbid, for one state of the engine, of #RLV and of what is worn. An object's own count too.
class WearLocks {
public:
    WearLocks()=default;
    WearLocks(std::shared_ptr<const SharedTree>,const Outfit&,std::span<const Entry>);
    // `place`: the attachment point (0: not known), or the layer.
    bool may_wear(std::string_view item,ItemKind,std::uint8_t place) const;
    bool may_take_off(std::string_view item,ItemKind,std::uint8_t place) const;
    bool may_take_off(const Worn& w) const {return may_take_off(w.item,w.kind,w.place);}
    bool open(ItemKind kind,std::uint8_t place) const {return !(kind==ItemKind::object ? points_on_ : layers_on_)[place&63];} // something could go there
    bool keeps() const {return keeps_;} // something could be locked onto the agent
    const FolderLocks& folders() const {return folders_;}
    bool fence() const {return shared_[0] || shared_[1] || shared_[2] || shared_[3];}
private:
    std::shared_ptr<const SharedTree> tree_;
    FolderLocks folders_;
    std::array<bool,64> points_on_{},points_off_{},layers_on_{},layers_off_{};
    std::array<bool,4> shared_{}; // in #RLV: not on, not off; outside it: not on, not off
    std::set<std::string,std::less<>> items_;
    bool keeps_=false;
};

class Wardrobe final : public WearGate {
public:
    struct Attached {
        Uuid object{};               // its root prim
        std::string item;            // empty when the region did not say
        std::uint8_t point=0;
        bool operator==(const Attached&) const=default;
    };
    // The stand-in of a viewer without a session (rlv_script.h).
    struct StandIn {
        std::shared_ptr<const SharedTree> tree; // none: no #RLV
        const Outfit* outfit=nullptr;
        std::function<void(std::string_view item,bool on,std::uint8_t place)> change;
        std::function<void(std::string_view item,bool on)> gesture;
    };
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
        std::function<InventoryManager*()> manager;
        std::function<std::optional<std::vector<Attached>>()> attachments; // none while the avatar is not there
        std::function<void(const std::string& item,const std::string& asset,bool on)> gesture;
        std::function<std::optional<StandIn>()> stand_in;
    };
    Wardrobe(Engine&,Access); // registers its queries, forced actions and checks
    Wardrobe(const Wardrobe&)=delete;
    Wardrobe& operator=(const Wardrobe&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login, or RLV switched off: whatever it has under way is dropped. The engine has told of every
    // entry before.
    void reset();

    // Whether commands may run: #RLV and the outfit are known, or the login took too long over them. Asked each frame once
    // the avatar has arrived, until it says yes. A person without a #RLV folder is given one, as RLVa does.
    bool folders_ready(Clock::time_point now);
    // The object is a locked attachment that came off and is being put back: it is not gone.
    bool returning(const Uuid& object) const;

    // ---- What the person may do, by item or link; true for everything while nothing is held. For menus and rows.
    bool may_wear(const std::string& item,std::uint8_t point=0,bool plain=true);
    bool may_take_off(const std::string& item);
    bool locked_on(const Uuid& object); // an attachment, by its root prim
    bool may_let_go(const std::string& item); // given, rezzed or put into an object: no when that would take it out of a lock
    // InventoryManager's questions.
    bool holds() const override;
    bool may_wear(const session::InventoryItem&,std::uint8_t point,const Asker&) override;
    bool may_take_off(const session::InventoryItem&,const Asker&) override;
    void sent(const std::string& item,bool on,std::uint8_t point,const Asker&) override;

    // An answer to an offer of inventory has gone out, or one that needs none was closed: a folder offered as
    // "#RLV/~name" goes into #RLV, and scripts that listen are told.
    void offer_answered(const session::Notification&,bool accepted);

    // For fixtures/rlv/: "may wear <item> [= <point>]", "may remove <item>" as the person, "offered <name> yes|no".
    std::optional<std::string> offline(std::string_view directive,std::string_view rest,const std::function<Uuid(std::string_view)>& object);
private:
    struct Later { Call call; const WearCommand* command=nullptr; Clock::time_point until{}; bool known=false; }; // known: which item asks
    struct Seen { std::uint8_t point=0; bool locked=false; Clock::time_point at{}; };
    struct Missing { std::uint8_t point=0; Clock::time_point due{}; bool over=false; }; // over: it stays off, locked as it is
    // How often it was put back, kept while it is on again: one that takes itself off each time, such as a box that unpacks
    // when worn, is not put on for ever.
    struct PutBack { unsigned tries=0; bool came=false; Clock::time_point on{}; };
    struct Going { Worn worn; Clock::time_point at{},over{}; }; // over: since when nothing is under way for it any more
    struct Sent { bool on=false; std::uint8_t point=0; Asker asker{}; Clock::time_point at{}; };
    struct Evicted { unsigned tries=0; Clock::time_point next{}; };
    struct Gift {
        std::string name,id,parent;       // as offered; the folder; where it goes, as far as that is found
        std::vector<std::string> path;    // from #RLV on, its new name last
        std::set<std::string> before;     // folders of that name that were there already
        std::uint64_t ticket=0;
        std::size_t at=0,asked=0;         // the part of the path looked for; the one last asked to be made, plus one
        unsigned step=0,looks=0;
        Clock::time_point until{},next{};
    };

    void look(bool command);
    void adopt(std::shared_ptr<const SharedTree>);
    const WearLocks& locks();
    std::shared_ptr<const WearLocks> locks_before(const Asker&);
    const WearLocks& locks_for(const Asker& asker) {if(asker.before)return *(asked_locks_=locks_before(asker));return locks();}
    Outfit planned() const;                       // what is worn once everything asked for is done
    std::string item_of(const Uuid& object) const; // also of one that came off and is still locked
    Result force(const WearCommand&,const Call&,bool wait);
    Result strip(const Call&);                    // @remoutfit
    Result detach_me(const Call&);
    void collect(Picked,bool wearing);
    void flush();                                 // what this message picked becomes part of out_
    void hand_over();                             // out_ to InventoryManager, when it is free
    std::optional<std::string> names(const Call&);
    void observe(Clock::time_point now);
    void bring_back(Clock::time_point now);
    void evict(const std::string& item,Clock::time_point now);
    void unlink(std::string item);
    void hold_folders();
    void settle(Clock::time_point now);           // what was asked for and is done, or came to nothing
    void gifts(Clock::time_point now);
    void tell(std::string_view what,std::string_view place) {if(!place.empty() && engine_.present(Behaviour::notify))engine_.announce("/"+std::string(what)+" "+std::string(place));}
    std::uint64_t next_serial() const {return engine_.entries().empty() ? 1 : engine_.entries().back().serial+1;}

    Engine& engine_;
    Access access_;
    Clock::time_point now_{};
    // The copies, and what they were made of.
    std::shared_ptr<const SharedTree> tree_=std::make_shared<const SharedTree>();
    bool tree_known_=true;                        // false while a stand-in has made no #RLV: paths are not checked
    std::vector<Attached> attached_;
    bool attached_known_=false;
    Outfit outfit_;
    std::set<std::string> links_,foreign_;        // the outfit folder's; worn and not in the inventory
    std::vector<Worn> clothes_;                   // kept while the outfit folder is fetched again
    std::weak_ptr<session::Inventory> inventory_;
    std::uint64_t inventory_revision_=0,looks_=1; // looks_ grows with every change to the copies
    Clock::time_point looked_{},next_look_{};
    Clock::duration look_cost_{};
    std::map<Uuid,std::string> objects_;          // which item an object that holds something was last worn from
    std::vector<Uuid> unknown_;                   // those of no known item when locks_ was made: rezzed, or not all here yet
    // Locks for that state.
    WearLocks locks_;
    std::shared_ptr<const WearLocks> asked_locks_;
    std::uint64_t locks_revision_=0,locks_looks_=0,asked_before_=0,asked_revision_=0,asked_looks_=0;
    // Forced changes.
    bool picking_=false;                          // this message has picked something: message_, under the locks it began with
    Picked message_;
    std::vector<std::pair<std::string,bool>> message_gestures_;
    std::shared_ptr<const WearLocks> message_locks_;
    std::uint64_t message_before_=0;
    struct Out { std::map<std::string,std::uint8_t> wear; std::set<std::string> take_off; std::uint64_t before=0; bool empty() const {return wear.empty() && take_off.empty();} } out_;
    Clock::time_point out_since_{};
    std::map<std::string,Going> going_on_,going_off_; // asked for and not on, or off, yet
    std::vector<Later> later_;
    std::uint64_t later_looks_=0;
    // What is worn, as last seen settled, and what is not as it should be.
    std::map<std::string,Seen> seen_;
    std::map<std::string,Worn> clothes_seen_;
    bool seen_any_=false,paused_=true,judging_=false; // judging_: something worn before the arrival has not shown yet
    std::uint64_t seen_looks_=0,seen_revision_=0;
    Clock::time_point arrived_{};
    std::map<std::string,Missing> missing_;
    std::map<std::string,PutBack> put_back_;
    std::map<std::string,Sent> sent_;
    std::map<std::string,Evicted> evicted_;
    std::map<std::string,Clock::time_point> off_; // the circuit saw it come off; whether its outfit link goes is not settled
    std::vector<Uuid> unlink_;
    bool holding_=false;                          // Session::hold_detached
    std::map<std::string,bool,std::less<>> held_folders_;
    bool fenced_=false;
    std::uint64_t folders_revision_=0,folders_looks_=0;
    bool changed_=false;                          // update has something to do, or to put away
    // The login.
    std::optional<Clock::time_point> asked_ready_;
    bool made_folder_=false;
    std::uint64_t ready_looks_=0;
    std::vector<Gift> gifts_;
};
}
