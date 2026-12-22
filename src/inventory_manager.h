#pragma once
// Everything that puts things on the agent's avatar or takes them off goes through here: the Inventory window, the
// Outfits window (outfits, collection sets, the Wearing tab), the object menu's Detach, Compare Items and Open's
// "Copy and add to outfit". As the reference viewer does it (LLAppearanceMgr, LLAttachmentsMgr):
//
//   1. A change is worked out against what is worn now: links to add to and remove from the Current Outfit folder
//      (a body part replaces the one of its type; clothing goes on top of its type), objects to attach and detach.
//   2. The folder is changed in one go (session::Session::outfit_links); the outfit is baked once changes stop coming.
//   3. Then the objects are detached and attached (attaches batched, four to a message), and followed until the
//      avatar shows them; an attach that has not come is asked for once more.
//   4. What a script or the region attaches or detaches is followed too, so the folder stays what is worn: a detach
//      the circuit reports has its links removed (CircuitCallbacks::attachments_detached), and an attachment the
//      folder does not list is linked (link_worn). A link left behind put the item back on at the next login.
//
// Changes run one at a time, in the order asked. Main thread only.
//
// Under RLV something worn may hold items, points, layers and folders (WearGate, rlv_wardrobe.h). It is asked for each
// item as a change is worked out, and again when an attach or detach that waited is sent: what it refuses stays as it
// is and the rest of the change goes on.
#include "inventory.h"
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace prism::session { class Session; }

namespace prism {
class WearGate {
public:
    struct Asker {
        std::uint64_t before=0;  // an object's command: only what was held before this one binds it (rlv::Entry::serial); 0 the person
        bool returning=false;    // a locked attachment that came off, put back: nothing forbids it
        bool plain=false;        // the person's plain Wear, whose point nobody chose (@defaultwear)
    };
    virtual ~WearGate()=default;
    virtual bool holds() const=0; // anything about wearing is held; asked first
    // `point` 0 is where it was last worn, which is not known. A body part also needs the one it replaces to be free.
    virtual bool may_wear(const session::InventoryItem&,std::uint8_t point,const Asker&)=0;
    virtual bool may_take_off(const session::InventoryItem&,const Asker&)=0;
    // What it let through has been asked of the region.
    virtual void sent(const std::string& item,bool on,std::uint8_t point,const Asker&)=0;
};

class InventoryManager {
public:
    using Clock=std::chrono::steady_clock;
    struct Change {
        std::vector<std::string> wear,take_off; // inventory items or links to them
        std::string outfit;                     // a My Outfits folder that is now the outfit worn, or empty
        std::map<std::string,std::uint8_t> points; // objects in `wear` attached at this point (Attach To), not their saved one
        WearGate::Asker asker{};
    };
    void set_gate(WearGate* gate) {gate_=gate;}
    bool apply(Change);
    bool wear(std::vector<std::string> items) {return apply({std::move(items),{},{},{},{.plain=true}});}
    bool take_off(std::vector<std::string> items) {return apply({{},std::move(items),{},{}});}
    // An object attached at an attachment point of the avatar or the HUD (avatar_lad.xml id), added to what is there.
    bool wear_at(const std::string& item,std::uint8_t point) {Change change;change.wear={item};change.points[item]=point;return apply(std::move(change));}
    // A folder's wearables (an outfit, a collection set, any folder): added to what is worn, or, replacing, made the whole
    // outfit (the body parts worn stay unless the folder has its own).
    bool wear_folder(const std::string& folder,bool add);
    bool take_off_folder(const std::string& folder);

    // Something asked for and not yet shown on the avatar (an item, or a link to it).
    bool pending(const std::string& item) const;
    bool busy() const {return active_ || !queue_.empty();}
    // Body parts and clothing being put on (true) or taken off (false): the unbaked preview draws them at once.
    const std::map<std::string,bool>& wearables() const {return wearables_;}
    // Changes whenever pending() or busy() may answer differently.
    std::uint64_t revision() const {return revision_;}
    // What went wrong, once.
    std::string take_notice() {std::string out;out.swap(notice_);return out;}

    void update(session::Session*,std::shared_ptr<session::Inventory>,const std::set<std::string>& attached,bool attachments_ready,Clock::time_point now);
    void reset();
private:
    struct Waiting { bool on=false,object=false,sent=false,retried=false; std::string name; session::AttachmentItem item; Clock::time_point since{},deadline{}; WearGate::Asker asker{}; };
    struct Active { std::uint64_t ticket=0; WearGate::Asker asker{}; std::vector<session::AttachmentAction> attach,detach; std::map<std::string,bool> wearables; Clock::time_point since{}; };
    bool start(const Change&,Clock::time_point now);
    void send_attachments(Active&,Clock::time_point now);
    // Asks the gate again about one that waited; refused, its link goes back to what the avatar shows.
    bool still_allowed(const session::AttachmentAction&,const WearGate::Asker&);
    // Attachments the avatar has on that the outfit folder does not list (something a script attached, a link that was
    // lost) are linked into it, as the reference viewer links every attachment that arrives
    // (LLAttachmentsMgr::linkRecentlyArrivedAttachments). Looked at once the attachments have stopped changing and
    // nothing asked for here is on its way. The other direction, a detach, is the circuit's (attachments_detached).
    void link_worn(Clock::time_point now);
    Clock::time_point attached_changed_{},link_due_{},queue_wait_{}; // queue_wait_: since a change began waiting for the folder
    bool link_check_=false;
    unsigned link_looks_=0;
    std::map<std::string,unsigned> link_asked_; // by item: times its link was asked for since it was put on
    WearGate* gate_=nullptr;
    session::Session* session_=nullptr;
    std::shared_ptr<session::Inventory> inventory_;
    std::set<std::string> attached_;
    bool attachments_ready_=false;
    std::deque<Change> queue_;
    std::optional<Active> active_;
    std::map<std::string,Waiting> waiting_; // by item
    std::map<std::string,bool> wearables_;
    std::uint64_t next_ticket_=1,revision_=1;
    std::string notice_;
};
}
