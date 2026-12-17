#pragma once

#include "session.h"
#include "asset_bundle.h"
#include "terrain_geometry.h"
#include "world.h"
#include <set>
#include <filesystem>
#include <fstream>
#include <map>

namespace prism::world {
inline constexpr std::size_t max_replay_records = 65536, max_replay_bytes = 64*1024*1024;
// The saved format admits only typed geometry, transforms, local numeric IDs
// and caller-chosen synthetic global pseudonyms; it has no raw packet fields.
std::optional<std::vector<session::Event>> load_replay(const std::filesystem::path& path);

// Events remain owned by the caller. A bounded drain preserves equal-time wire order.
class ReplayPlayback {
public:
    explicit ReplayPlayback(std::span<const session::Event> events);
    std::span<const session::Event> take(std::uint64_t time_us,std::size_t budget);
    std::size_t position() const {return position_;}
private:
    std::span<const session::Event> events_;
    std::size_t position_=0;
    std::uint64_t time_=0;
};

class ReplayRecorder {
public:
    explicit ReplayRecorder(const std::filesystem::path& path, std::shared_ptr<capture::BundleWriter> bundle = {});
    bool camera(const session::Movement& movement, std::uint32_t sequence, std::optional<std::uint64_t> time_us = {});
    bool append(const session::WorldEvent& event, std::uint32_t sequence, std::optional<std::uint64_t> time_us = {});
    bool finish(const World& live, const Terrain& terrain);
    bool good() const { return good_; }
    std::size_t records() const { return records_; }
private:
    bool write(std::string line);
    std::uint32_t object_pseudonym(const session::Uuid& id);
    std::uint64_t timestamp(std::optional<std::uint64_t> time_us);
    std::uint32_t asset_pseudonym(const session::Uuid& id, capture::Kind kind);
    bool write_appearance(std::ostream& row, const std::optional<TextureEntry>& appearance, bool invalid,bool hidden=false);
    bool write_override(std::ostream& row,const material::OverrideUpdate& update,bool hidden=false);
    std::filesystem::path path_;
    std::ofstream output_;
    std::map<session::Uuid,std::uint32_t> pseudonyms_;
    std::map<session::Uuid,std::uint32_t> asset_pseudonyms_;
    std::shared_ptr<capture::BundleWriter> bundle_;
    std::set<std::uint32_t> probe_objects_;
    std::size_t bytes_ = 0, records_ = 0;
    bool good_ = false, camera_ = false;
    std::optional<std::uint64_t> origin_us_;
    std::uint64_t last_time_us_ = 0;
};
}
