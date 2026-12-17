#pragma once

#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace prism::avatar {
constexpr unsigned max_joints = 32, max_bindings = 2, max_sections = 4;

struct Joint { int parent; DirectX::XMFLOAT3 offset; };
struct Binding {
    std::string name;
    std::array<unsigned,max_joints> joints{};
    std::array<DirectX::XMFLOAT4X4,max_joints> inverse_bind{};
};
struct Vertex {
    DirectX::XMFLOAT3 position, normal;
    std::array<std::uint32_t,4> joints{};
    std::array<float,4> weights{};
    std::uint32_t binding = 0;
};
struct Section {
    std::string name;
    unsigned binding = 0, anchor = 0, first_index = 0, index_count = 0;
};
struct JointBounds {
    DirectX::XMFLOAT3 minimum{}, maximum{};
    bool valid = false;
};
struct Rig {
    std::vector<Joint> joints;
    std::vector<Binding> bindings;
    std::vector<Section> sections;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::array<JointBounds,max_joints*max_bindings> joint_bounds{};
};
struct Input {
    std::uint32_t id = 0, generation = 0, variant = 0;
    float phase = 0.f;
};
struct Pose {
    std::uint32_t id = 0, generation = 0;
    std::array<DirectX::XMFLOAT4X4,max_joints> global{};
    std::array<DirectX::XMFLOAT4X4,max_joints*max_bindings> palette{};
    std::array<DirectX::XMFLOAT4X4,max_sections> attachments{};
    DirectX::XMFLOAT3 bounds_min{}, bounds_max{};
};
struct Deformed { DirectX::XMFLOAT3 position, normal; };
struct WorkStats { double dispatch_ms = 0, wait_ms = 0, worker_ms = 0; unsigned jobs = 0; double coordinator_ms = 0; bool cancelled=false; unsigned workers=0; };
struct PoseJob {
    void* state=nullptr;
    void (*run)(void*,std::stop_token)=nullptr;
};

Rig load_rig(const std::filesystem::path& path);
void evaluate(const Rig& rig, const Input& input, Pose& output);
Deformed deform(const Vertex& vertex, const Pose& pose);
bool publish(const Pose& candidate, std::uint32_t current_id, std::uint32_t current_generation, Pose& destination);

class Pool {
public:
    // name: what the resource monitor lists the workers as.
    explicit Pool(unsigned workers,const char* name="Avatar workers");
    ~Pool();
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    // Rigs and inputs remain alive and immutable; outputs remain exclusive until wait() or destruction.
    bool begin(std::span<const Rig> rigs, std::span<const Input> inputs, std::span<Pose> outputs);
    // Each job owns one avatar's mutable evaluation state until wait() returns.
    // Jobs and their inputs stay alive; cancellation is cooperative and still requires joining.
    bool begin(std::span<const PoseJob> jobs,unsigned active_workers=0);
    void cancel();
    WorkStats wait(bool assist=false);
    // Collect a completed batch without waiting or executing jobs on the caller.
    std::optional<WorkStats> try_wait();
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
