#pragma once
#include "memory_budget.h"

#include "scene.h"
#include "mesh_decode.h"
#include "mesh_capture.h"
#include "material.h"
#include "legacy_material.h"
#include "session_messages.h"
#include "texture_decode.h"
#include "animation_capture.h"
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace prism::capture {
// A terrain identity requires either an image or a PBR payload, determined when its asset resolves.
enum class Kind : unsigned { identity=0, mesh=1, texture=2, legacy_material=4, pbr_material=8, unknown=16, animation=32, terrain=64 };
struct BundleStats {
    std::uint64_t queued_bytes=0, inflight_bytes=0, reserved_bytes=0, rejected=0;
    std::size_t saved=0, missing=0, overflow=0, unsupported=0;
    std::size_t failed_mesh_saved=0, failed_mesh_overflow=0;
    std::size_t failed_pbr_saved=0, failed_pbr_overflow=0, failed_pbr_blocked=0;
    bool good=false, finished=false, complete=false;
};

// Optional local diagnostic bundle. Filenames, manifest and decoded material
// bindings use replay pseudonyms. Rejected raw asset payloads may contain
// source identities or other metadata and must be kept local/reviewed.
class BundleWriter {
public:
    explicit BundleWriter(std::filesystem::path directory);
    ~BundleWriter();
    BundleWriter(const BundleWriter&) = delete;
    BundleWriter& operator=(const BundleWriter&) = delete;
    bool good() const;
    void add_identity(const session::Uuid& id,std::uint32_t pseudo,Kind kind);
    std::uint32_t assign_identity(const session::Uuid& id,Kind kind);
    void add_mesh(const session::Uuid& id,std::shared_ptr<const MeshData> mesh,unsigned lod,
                  std::shared_ptr<const mesh::Skin> skin={},std::shared_ptr<const std::vector<mesh::Influence>> influences={});
    void add_animation(const session::Uuid& id,std::shared_ptr<const animation::Clip> clip);
    void add_failed_mesh(const session::Uuid& id,std::shared_ptr<const mesh::DecodeFailure> failure);
    void add_failed_pbr(const session::Uuid& id,std::span<const std::uint8_t> body,const material::ParseDiagnostics& diagnostics);
    void add_texture(const session::Uuid& id,std::shared_ptr<const texture::Image> image);
    void add_pbr(const session::Uuid& id,std::shared_ptr<const material::Pbr> value);
    void add_legacy(const session::Uuid& id,std::shared_ptr<const legacy::Material> value);
    void finish(bool replay_complete = false);
    void fail();
    bool finished() const;
    BundleStats stats() const;
private:
    enum class Status { missing, queued, saved, overflow, error, blocked };
    struct State { Status status=Status::missing; std::uint64_t bytes=0; std::string sha256; };
    struct Entry { std::uint32_t pseudo=0; unsigned kinds=0; State mesh, texture, pbr, legacy, animation, mesh_failure, pbr_failure;
                   unsigned failure_stage=0, failure_error=0, failure_lod=0; material::ParseDiagnostics pbr_diagnostics; };
    struct Job {
        session::Uuid id{}; std::uint32_t pseudo=0; Kind kind=Kind::mesh; unsigned lod=0;
        std::size_t bytes=0,retained_bytes=0; std::shared_ptr<const MeshData> mesh; std::shared_ptr<const texture::Image> image;
        std::shared_ptr<const mesh::Skin> skin;
        std::shared_ptr<const std::vector<mesh::Influence>> influences;
        std::shared_ptr<const mesh::DecodeFailure> failure;
        std::shared_ptr<const material::Pbr> pbr;
        std::shared_ptr<const legacy::Material> legacy;
        std::shared_ptr<const animation::Clip> animation;
        std::shared_ptr<const std::vector<std::uint8_t>> pbr_failure;
        material::ParseDiagnostics pbr_diagnostics;
    };
    void enqueue(Job job);
    void run();
    std::filesystem::path directory_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::map<session::Uuid,Entry> entries_;
    std::map<std::uint32_t,session::Uuid> assigned_;
    std::deque<Job> queue_;
    std::uint64_t queued_bytes_=0, inflight_bytes_=0, reserved_bytes_=0, rejected_=0;
    memory::Account queue_memory_{memory::Pool::capture};
    std::uint64_t failure_bytes_reserved_=0;
    std::size_t failures_reserved_=0;
    std::uint64_t pbr_failure_bytes_reserved_=0;
    std::size_t pbr_failures_reserved_=0;
    std::uint32_t next_pseudo_=1;
    bool good_=false, finishing_=false, finished_=false, replay_complete_=false;
    std::thread worker_;
};

// These readers accept only pseudonymous IDs and enforce all file bounds.
struct Mesh { unsigned lod=0; std::shared_ptr<const MeshData> data;
              std::shared_ptr<const mesh::Skin> skin; std::shared_ptr<const std::vector<mesh::Influence>> influences; };
std::optional<Mesh> read_mesh(const std::filesystem::path& directory,const session::Uuid& pseudo);
std::shared_ptr<const animation::Clip> read_animation(const std::filesystem::path& directory,const session::Uuid& pseudo);
std::shared_ptr<const texture::Image> read_texture(const std::filesystem::path& directory,const session::Uuid& pseudo);
std::shared_ptr<const material::Pbr> read_pbr(const std::filesystem::path& directory,const session::Uuid& pseudo);
std::shared_ptr<const legacy::Material> read_legacy(const std::filesystem::path& directory,const session::Uuid& pseudo);
}
