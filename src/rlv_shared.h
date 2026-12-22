#pragma once
// The #RLV folder as scripts see it (doc/rlv.md): a tree of folders and items copied out of the inventory, its paths and
// names, the worn digits of @getinvworn, which locks a folder is under, the attachment point an item means, and what each
// forced wear or removal picks. Pure: made from a copy, holds no inventory and takes no lock. rlv_wardrobe.h makes the copy
// and uses it. Main thread only, like the engine.
//
// How to use it:
//   auto tree=std::make_shared<const SharedTree>(source);      when the inventory's revision changed
//   Outfit outfit;outfit.add(...);outfit.item_of=...;          when what is worn changed
//   FolderLocks locks(tree,outfit,engine.entries());           when either did, or Engine::revision()
//   on_query(each of SharedTree::queries,tree->answer(call,outfit))
//   on_add(each of the eight folder behaviours,tree->check(entry))
//   on_force(each of wear_commands(),tree->select(command,call,outfit,picked)); then leave out what a lock forbids, item by
//   item, and add displaced(...) to what comes off.
//
// Names. Case is ignored (ASCII, as the engine lowers it). Siblings are in the order of their names, folders before links;
// "first" below means in that order, parents before what is in them. A folder is
//   hidden   when its name begins with "." : in no list and no path answered, chosen only by its exact name
//   folded   when it is ".(<point>)" or ".(nostrip)" : hidden, and what is in it counts as its parent's own
//   given    when it begins with "~" : listed, but found by no search and by no part of its name
//   adding   when it or a folder above it begins with "+" : wearing from it adds where it would replace
//   unusable when its name is empty or has a "/" : no path leads to it. What is in it is still in #RLV
// Items lying directly in #RLV are shared, and locked with all of #RLV, but are no outfit: they are in no digit and no path,
// and "the folder of" one of them is none.
//
// Links. An item's link counts as the item, in the folder the link is in. A folder's link counts as a folder of that name
// with the target's contents, for wearing, taking off and locks; lists, paths, searches and digits leave it out.
#include "rlv.h"
#include <memory>

namespace prism::rlv {
// What is copied and kept. The rest is left out, deepest and last first; linked folders have their own allowance, so that
// links to links crowd out no real folder.
inline constexpr std::size_t max_shared_depth=32,max_shared_folders=8192,max_shared_linked=1024,max_shared_items=32768,max_selected=256;

enum class ItemKind : std::uint8_t { object, clothing, body_part, gesture }; // nothing else in #RLV matters
struct SharedSource {
    struct Folder { std::string id,parent,name; };
    struct Item {
        std::string id,folder,name;  // of a link: the target's id and name, and the folder the link is in
        ItemKind kind{};
        std::uint8_t layer=0;        // clothing and body parts: the wearable type
        bool no_modify=false;        // the target's
        bool link=false;
    };
    struct FolderLink { std::string folder,target,name; }; // the folder it is in, the folder it points at, its own name
    std::string root;                // #RLV's id; empty when there is none
    std::vector<Folder> folders;     // everything below the root, and the linked folders elsewhere with all below them
    std::vector<Item> items;
    std::vector<FolderLink> links;
};

// Something the agent wears, in #RLV or not.
struct Worn {
    std::string item;                // never a link's id
    ItemKind kind{};
    std::uint8_t place=0;            // an object's attachment point, else the wearable type
    bool nostrip=false;              // nostrip() of its name and the folder it is really in; #RLV's folders are looked at here
};
class Outfit {
public:
    void add(Worn);                                      // the first of an item counts
    const Worn* find(std::string_view item) const;
    const std::vector<Worn>& all() const {return worn_;} // in the order added
    // The item an attachment is worn from, by the id of any of its prims; empty when it is not worn or not known. Unset
    // answers nothing.
    std::function<std::string(const Uuid& object)> item_of;
private:
    std::vector<Worn> worn_;
    std::map<std::string,std::size_t,std::less<>> places_;
};

// ---- Names
// The attachment point a name gives between parentheses, "cuff (l forearm)": the last one there, the longest where several
// end together ("alt left ear"). Whole words only. 0 for none.
std::uint8_t point_in_name(std::string_view name);
// The point an object means: its own name's, else its folder's; for one that can't be renamed the folder's comes first.
// 0 for none: it goes where it was last worn. @defaultwear leaves alone what gives one.
std::uint8_t point_for(std::string_view item,bool no_modify,std::string_view folder);
// Whether a script may not take it off: "nostrip" is in its name or its folder's.
bool nostrip(std::string_view item,std::string_view folder);

// ---- Forced wearing and removal
struct WearCommand {
    enum class Action : std::uint8_t { replace, add, remove };
    enum class Of : std::uint8_t {
        path,  // a folder by its path
        worn,  // the folder of something worn: the asking object, or what is on a point or a layer, or an attachment's id
        any    // @detach: a point, an attachment's id, a path, a group of points, or every attachment
    };
    std::string_view name;
    Action action{};
    bool below=false;                // with the folders below
    Of of{};
};
// attach..., addoutfit..., detach..., remattach: every forced action that picks a folder. @remoutfit and @detachme are not here.
std::span<const WearCommand> wear_commands();

struct Picked {
    struct Wear {
        std::string item;
        ItemKind kind{};
        std::uint8_t place=0;        // an object's point (0: where it was last worn), else the wearable type
        bool replace=false;          // what was worn there before the command goes: see displaced(). Never with point 0
        bool worn=false;             // it is on already; `place` is then where it is
    };
    std::vector<Wear> wear;
    std::vector<std::string> take_off; // worn, not a body part and not nostrip. Locks are not looked at
    std::vector<std::string> gestures; // to switch on when wearing, off when taking off
};
class SharedTree {
public:
    SharedTree()=default; // no #RLV: every path fails
    explicit SharedTree(const SharedSource&);

    bool exists() const {return !nodes_.empty();}
    // The folder a path names, "" being #RLV: each part is a name as it stands, else the first folder with the part in its
    // name. "//" counts as "/". None when a part is not found, without trying another folder further up.
    std::optional<std::string> folder(std::string_view path) const;
    bool has_folder(std::string_view id) const {return std::ranges::any_of(nodes_,[&](const Node& n) {return n.id==id;});}
    // The item is in #RLV, by itself or by a link: @sharedwear and its kin.
    bool shared(std::string_view item) const {return places_.contains(item);}
    // It or a folder it is in here is nostrip. For one that is worn, Worn::nostrip counts too.
    bool nostrip(std::string_view item) const;

    // The answer to one of these; none for an option that can't be read, a path that is not there and nothing found (an
    // empty line is then sent). May be longer than a reply, which the engine cuts, but not by more than a path.
    static constexpr std::string_view queries[]={"getinv","getinvworn","findfolder","findfolders","getpath","getpathnew"};
    std::optional<std::string> answer(const Call&,const Outfit&) const;

    // For on_add of @attachthis, @detachthis, their "all" and their "_except" forms: Result::option for a path that is not
    // there. One without an option passes, also when the object is not worn yet.
    Result check(const Entry&) const;

    // What a command picks. Result::option for an option that can't be read or a path that is not there (also for "": a
    // script can't put on or take off all of #RLV that way); Result::failed for a form that means the asking object when that
    // is not known to be worn, which may come later. ok with nothing picked for an item not in #RLV or an empty point.
    Result select(const WearCommand&,const Call&,const Outfit&,Picked&) const;
private:
    friend class FolderLocks;
    using Index=std::uint32_t;
    static constexpr Index none=~Index(0);
    struct Node {
        std::string id,name,lower;
        Index parent=none;
        std::uint8_t depth=0;
        bool hidden=false,folded=false,given=false,adding=false,unusable=false; // `hidden` is its own name's
        bool linked=false; // it or one above it is a folder's link
        std::vector<Index> children,items;
    };
    struct Thing { std::string id,lower; ItemKind kind{}; std::uint8_t place=0; bool nostrip=false,link=false; Index node=none; };
    struct Digits;
    Index find(std::string_view path) const;
    std::string path(Index) const;
    Index home(Index node) const;                          // the folder what is in it counts for; none for #RLV itself
    std::vector<Index> homes(std::string_view item) const; // its own folder first, then those its links are in
    void own(Digits&,Index,const Outfit&) const;
    Digits below(Index,const Outfit&) const;
    bool tellable(Index) const;                            // a script may be given its path
    void pick(Index,const WearCommand&,const Outfit&,Picked&,std::vector<bool>& seen) const;
    void pick_items(Index,const WearCommand&,const Outfit&,Picked&) const;
    void take_off(const Worn&,Picked&) const;
    std::vector<Node> nodes_;  // parents before children; [0] is #RLV
    std::vector<Thing> things_;
    std::map<std::string,std::vector<Index>,std::less<>> places_; // item id: where it is in things_
    mutable std::map<std::string,Index,std::less<>> found_;       // paths looked up lately
};

// What goes to make room for `wear`: what is worn at each point or layer to be replaced, but nothing of `wear` itself, no
// nostrip item and nothing `may_go` refuses (the locks). Items of one command, or of several in one message put together,
// so never push each other out. Body parts are not listed: wearing one always replaces the one before.
std::vector<std::string> displaced(std::span<const Picked::Wear> wear,const SharedTree&,const Outfit&,const std::function<bool(const Worn&)>& may_go);

// Which items and folders @attachthis, @detachthis, their "all" and "_except" forms hold, for one state of the tree, of
// what is worn and of the engine. Each object's entries are judged by themselves, from the item's folder upwards: the
// nearest entry decides, and above the item's own folder only "all" forms count. In one folder a lock on its path comes
// before an exception, and an exception before a lock by point, layer or own folder. An exception so frees only from its
// own object's locks. An item in several folders is held when one of them is.
// By point, layer or own folder it is the folders of what is worn now. An object's own locks count for what it forces too,
// so hand it Engine::entries(), not of(): `@detachallthis:x=y,detachall:x=force` is how a script does it.
class FolderLocks {
public:
    FolderLocks()=default;
    FolderLocks(std::shared_ptr<const SharedTree>,const Outfit&,std::span<const Entry>);
    bool any() const {return !nodes_.empty();}
    bool attach_locked(std::string_view item) const {return locked(item,1);}  // may not be put on
    bool detach_locked(std::string_view item) const {return locked(item,2);}  // may not be taken off
    // What the person may not do to the folders themselves, by id; those not in it are free.
    //   above   a locked folder is below it: not renamed, moved or deleted, or the lock's path would lead nowhere
    //   locked  neither that, nor may what is in it be renamed, moved out or deleted, nor anything moved in; but moving from
    //           one locked folder to another is allowed
    enum class Hold : std::uint8_t { above, locked };
    std::map<std::string,Hold,std::less<>> folders() const;
private:
    bool locked(std::string_view item,std::uint8_t way) const;
    std::shared_ptr<const SharedTree> tree_;
    std::vector<std::uint8_t> nodes_; // for each folder: 1 for attaching, 2 for detaching; empty when nothing is locked
};
}
