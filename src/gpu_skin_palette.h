#pragma once
#include "scene.h"
#include <nvrhi/nvrhi.h>
#include <array>
#include <map>
#include <unordered_map>

namespace prism {
// Each frame slot owns its input buffers and immutable binding-table snapshot.
class GpuSkinPalette {
public:
    // A frame's palettes, and the bind matrices kept for every rigged mesh in use. The second ran out
    // at a million with 87 avatars drawn in full (about 14,000 rigged parts): add() then refused, and
    // the renderer formed 27 MB of palettes a frame on the processor instead, 12 ms of its recording.
    // The buffers are sized to what is in use, so the limit costs nothing until it is needed.
    static constexpr unsigned matrix_limit=4*1024*1024;
    struct Slot {
        nvrhi::BufferHandle joints,bindings,jobs,output;
        nvrhi::BindingSetHandle binding;
    };
    explicit GpuSkinPalette(nvrhi::IDevice*);
    // `collect`: also free the space of bindings that no longer exist (a walk of every cached binding).
    void begin(bool collect=true);
    bool add(const SkinPose&,unsigned destination);
    // What add() needs of a pose whose binding is already kept: its joints and where the binding lies. ready()
    // only reads, so the draw's pool asks it of every pose in view at once while nothing is being added, and the
    // render thread then adds each without reaching the pose, its binding or the table of bindings (one palette
    // for nearly every rigged part: 16,000 a frame in a crowd). Good until the next begin().
    struct Ready {const SkinJoints* joints=nullptr;unsigned first=0,count=0;};
    bool ready(const SkinPose&,Ready&) const;
    bool add(const Ready&,unsigned destination);
    // Returns upload-pool consumption including per-write alignment.
    std::uint64_t upload(nvrhi::ICommandList*,unsigned slot,nvrhi::IBuffer* output);
    void dispatch(nvrhi::ICommandList*,unsigned slot);
    unsigned job_count() const {return unsigned(jobs_.size());}
    unsigned joint_count() const {return unsigned(joints_.size());}
    unsigned matrices() const {return matrices_;}
    std::uint64_t binding_upload_bytes=0;
    std::array<Slot,3> slots;
private:
    struct Cached {std::weak_ptr<const SkinBinding> owner;unsigned first=0,count=0,joints=0;};
    nvrhi::IDevice* device_;
    nvrhi::BindingLayoutHandle layout_;
    nvrhi::ComputePipelineHandle pipeline_;
    std::unordered_map<const SkinBinding*,Cached> bindings_;
    std::vector<SkinBindJoint> binding_data_;
    struct Range {unsigned first,count;};
    std::map<unsigned,unsigned> free_bindings_; // first matrix -> contiguous free count
    void release(unsigned first,unsigned count);
    std::array<std::vector<Range>,3> dirty_bindings_;
    std::unordered_map<const SkinJoints*,unsigned> joint_offsets_;
    const SkinJoints* last_joints_=nullptr;
    unsigned last_joint_offset_=0;
    std::vector<DirectX::XMFLOAT4X4> joints_;
    std::vector<DirectX::XMUINT4> jobs_;
    unsigned matrices_=0;
};
}
