#pragma once
#include <nvrhi/nvrhi.h>
#include <DirectXMath.h>
#include <array>
#include <algorithm>
#include <bit>
#include <span>
#include <vector>

namespace prism {
// Scratch and readback belong to the same completed frame slot as the scene tables.
class GpuVisibility {
public:
    static constexpr unsigned group_size=256, view_count=7, counter_bytes=64;
    // Power-of-two dispatches must fit D3D12's 65,535 groups; argument byte offsets remain 32-bit.
    static constexpr unsigned max_records=1u<<23, key_bytes=32;
    // Conservative three-slot draw/object/material/order/visibility/center storage, plus index IDs.
    static constexpr std::uint64_t bytes_per_record=3072;
    static unsigned capacity_for_budget(std::uint64_t bytes) {
        return unsigned(std::bit_floor(std::min<std::uint64_t>(max_records,bytes>(1u<<20) ? (bytes-(1u<<20))/bytes_per_record : 0)));
    }
    struct Slot {
        nvrhi::BufferHandle keys,scratch,groups,arguments,counts,readback,centers,views;
        nvrhi::BindingSetHandle binding;
        nvrhi::BufferHandle draws,objects;
        unsigned capacity=0,draw_count=0,center_capacity=0,view_capacity=0,pending=0,dispatches=0;
        // What `views` holds, so a frame whose views match it uploads nothing; bytes written this frame.
        std::vector<std::uint32_t> uploaded_views;
        std::uint64_t view_upload_bytes=0;
    };
    explicit GpuVisibility(nvrhi::IDevice* device);
    // `views` holds, for each object record, a bit per view that draws it this frame.
    Slot& prepare(nvrhi::ICommandList*,unsigned frame,nvrhi::IBuffer* draws,nvrhi::IBuffer* objects,
                  unsigned draw_count,std::span<const DirectX::XMFLOAT3> centers,std::span<const std::uint32_t> views);
    // With split, the main view's blended faces flagged single-sided (DrawRecord index_data.z bit 5) are a third list,
    // drawn apart with back faces culled. With nearest_first the main view's blended faces come nearest object first, as
    // exact transparency's layers keep the first that reach a pixel (Renderer::Transparency); otherwise farthest first.
    // blend_skip is the diagnostic that leaves classes of the main view's blended faces out (TransparencySettings:
    // x skip_classes, y skip_range).
    void build(nvrhi::ICommandList*,Slot&,unsigned view,DirectX::FXMMATRIX camera_view,
               const DirectX::XMFLOAT3& probe_direction,bool merge,bool readback,bool split=false,bool nearest_first=false,
               DirectX::XMFLOAT2 blend_skip={});
    std::array<Slot,3> slots;
private:
    nvrhi::IDevice* device_;
    nvrhi::BindingLayoutHandle layout_;
    std::array<nvrhi::ComputePipelineHandle,6> pipelines_;
};
}
