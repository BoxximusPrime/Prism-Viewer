#pragma once
// Local composites of the avatar's texture layers (texture_compositor.h), kept off the frame.
//
// Two uses, one machinery:
//
// 1. The own avatar's unbaked preview. set_worn() is told what the agent wears whenever that is known. When it
//    changes (an item worn, taken off, replaced or moved in its layer order), every bake slot that those
//    wearable types draw into is composited from the worn set and offered through previews() until the
//    baking service's appearance for that outfit arrives; then the slot goes back to the server's bake. The
//    first set seen is the baseline and previews nothing: what the server already baked is shown as it is.
//    Nothing made here is sent anywhere, and when bakes are requested is not this class's business.
//
// 2. Candidates, for comparing items that are not worn: request() composites one bake slot as if a given
//    set of wearables were worn, without touching what is worn or previewed. A caller typically takes
//    worn(), swaps or adds the item it is considering and requests the slots it wants to show.
//
//        auto set=composites.worn();                        // what is worn, innermost first within a type
//        set.push_back({asset_of_the_tattoo,14});           // ... as if this tattoo were on top
//        const auto handle=composites.request(set,avatar::BakeSlot::upper,512);
//        ...each frame: const auto c=composites.poll(handle);
//        if(c.image && c.revision!=shown) show(c.image);    // may improve while textures arrive
//        ...when done: composites.release(handle);
//
//    A handle keeps its image until release(). At most `candidate_limit` handles are live: request() returns
//    0 beyond that, so release what is no longer on screen. Equal requests share one composite.
//
// Threading: every method is for the thread that owns the object (the main thread). Wearable assets are
// fetched and composites are drawn on one worker thread owned here; textures come from the asset streamer
// like any other. Nothing blocks: a wearable or texture that is not here yet leaves its layers out, the
// composite is published without them after a short wait and made again when they arrive; one that fails
// stays left out.
//
// Memory: a composite is size*size*4 bytes (4 MB at 1024). Previews exist only for slots being previewed and
// are dropped when their bake arrives; candidates are bounded by candidate_limit; the static layer images
// (about 15 MB decoded) are dropped by the worker once nothing has been composited for a while.
#include "asset_streamer.h"
#include "session_http.h"
#include "texture_compositor.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <memory>

namespace prism::avatar {
class LayerComposites {
public:
    // One worn wearable: its asset and its type (0 shape ... 16 universal).
    struct WornItem {
        session::Uuid asset{};
        unsigned type=0;
        bool operator==(const WornItem&) const=default;
    };
    using Fetch=std::function<session::HttpResult(const session::Uuid& asset,bool bodypart,std::stop_token)>;
    using Handle=std::uint64_t;
    static constexpr std::size_t candidate_limit=24;
    struct Candidate {
        enum class State { pending, ready, failed } state=State::pending; // failed: no such handle or no layer set
        std::shared_ptr<const texture::Image> image; // the best so far; null until the first composite
        unsigned missing=0;      // wearables or textures left out of `image`
        bool invisible=false;    // an alpha wearable hides the whole region
        bool final=false;        // nothing more will arrive
        std::uint64_t revision=0;// changes with `image`
    };
    // What the server last said of the own avatar, and what the inventory says of the outfit.
    struct Self {
        session::Uuid avatar{};
        std::array<session::Uuid,11> bakes{}; // baked image per slot, zero where there is none
        std::int32_t appearance_cof=-1;       // the outfit version the appearance was baked from, -1 unknown
        std::int64_t outfit_cof=-1;           // the Current Outfit folder's version, -1 unknown
    };
    struct Preview {
        session::Uuid id{};  // preview_id(slot) while the slot is previewed, zero otherwise
        std::shared_ptr<const texture::Image> image;
        std::uint64_t revision=0;
    };
    // `content`: the directory of avatar_lad.xml's layer images. `fetch` is called on the worker thread.
    LayerComposites(std::shared_ptr<const AvatarDefinition>,std::filesystem::path content,Fetch fetch);
    ~LayerComposites();
    LayerComposites(const LayerComposites&)=delete;
    LayerComposites& operator=(const LayerComposites&)=delete;

    // The own avatar's worn wearables, innermost first within a type; call whenever they are known.
    void set_worn(std::vector<WornItem>);
    const std::vector<WornItem>& worn() const {return worn_;}
    // Forgets what is worn and previewed (logout); candidates stay.
    void reset();
    // Moves fetches, texture loads and composites along. Cheap when nothing is being previewed or requested.
    void update(const Self&,const streaming::AssetClient&,std::chrono::steady_clock::time_point now);
    // The slots being previewed. revision() changes whenever any entry does.
    const std::array<Preview,11>& previews() const {return previews_;}
    std::uint64_t revision() const {return revision_;}
    // The image id a previewed slot is published under: local to this viewer, never an asset.
    static session::Uuid preview_id(BakeSlot);

    Handle request(std::vector<WornItem> worn,BakeSlot slot,unsigned size=512);
    Candidate poll(Handle) const;
    void release(Handle);

    // The wearable editor: a worn wearable as edited and not yet saved. Each bake slot its type draws into is
    // composited with `value` in place of the worn asset `asset` and previewed for as long as the edit is set.
    struct Edit { session::Uuid asset{}; unsigned type=0; WornWearable value; };
    void set_edit(Edit);
    // Ends the edit. Saved: its preview stays until the server's bake of the saved outfit takes over, as after an
    // outfit change. Not saved: the preview goes at once and the server's bake shows again.
    void end_edit(bool saved);
    // A worn wearable's parameters and textures for an editor, fetched and kept as for compositing.
    struct Lookup { enum class State { pending, ready, failed } state=State::pending; WornWearable value; };
    Lookup wearable(const WornItem&);
private:
    struct State;
    std::unique_ptr<State> state_;
    std::vector<WornItem> worn_;
    bool worn_known_=false;
    std::uint32_t changed_types_=0;
    std::array<Preview,11> previews_{};
    std::uint64_t revision_=0;
};
}
