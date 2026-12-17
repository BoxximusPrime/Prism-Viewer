#pragma once
#include "asset_streamer.h"
#include "world.h"
#include <variant>

namespace prism::avatar {
struct ContentStats {
    std::size_t avatars=0, attachments=0, total=0, pending=0, ready=0, failed=0;
    std::size_t meshes=0, rigged=0, animations=0, baked=0, textures=0, materials=0;
    bool limit=false, needs_poll=false;
};
// World-owned interests. Refresh after topology/appearance/animation changes and
// while dependencies load; no pose work, disk access or graphics calls occur here.
class AssetInterests {
public:
    explicit AssetInterests(std::size_t limit=0) : explicit_limit_(limit) {}
    ContentStats refresh(const world::World&,const streaming::AssetClient&);
    void reset() {entries_.clear();generation_=0;memory_.usage(0);}
private:
    enum class Kind { mesh, animation, texture, baked, pbr, legacy };
    struct Key {
        Kind kind; session::Uuid image{},avatar{}; BakeSlot slot=BakeSlot::head;
        std::uint64_t region=0; // legacy materials: the region of the object that carries it
        auto operator<=>(const Key&) const=default;
    };
    using Request=std::variant<streaming::Handle<mesh::Asset>,streaming::Handle<animation::Asset>,streaming::Handle<texture::Asset>,
                               streaming::Handle<material::Asset>,streaming::Handle<legacy::Asset>>;
    struct Entry {
        Request request;
        streaming::Status status;
        bool terminal=false,rigged=false;
        std::shared_ptr<const material::Pbr> pbr;
        std::shared_ptr<const legacy::Material> legacy;
    };
    static void observe(Entry&);
    std::map<Key,Entry> entries_;
    memory::Account memory_{memory::Pool::world};
    std::size_t explicit_limit_=0;
    std::uint64_t generation_=0;
};
}
