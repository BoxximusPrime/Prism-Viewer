#include "gpu_visibility.h"
#include "runtime_paths.h"
#include "gpu_buffer_upload.h"
#include <algorithm>
#include <bit>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace prism {
namespace {
void check(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
struct alignas(16) Constants {
    DirectX::XMFLOAT4X4 view;
    DirectX::XMFLOAT4 probe_direction;
    DirectX::XMUINT4 limits,sort;
    DirectX::XMFLOAT4 blend_skip; // x classes, y range (visibility.hlsl, blendSkip)
};
static_assert(sizeof(Constants)==128); // nvrhi::c_MaxPushConstantSize
}
GpuVisibility::GpuVisibility(nvrhi::IDevice* device):device_(device) {
    auto desc=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute);
    for(unsigned i=0;i<4;++i)desc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(i));
    for(unsigned i=0;i<3;++i)desc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(i));
    for(unsigned i=3;i<5;++i)desc.addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(i));
    desc.addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(Constants)));
    layout_=device_->createBindingLayout(desc);check(bool(layout_),"GPU visibility layout unavailable");
    const char* names[]={"select","sort_global","sort_local","compact","prefix","emit"};
    for(unsigned i=0;i<pipelines_.size();++i) {
        std::ifstream file(std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/(std::string("visibility_")+names[i]+".dxil"),std::ios::binary);
        check(bool(file),"GPU visibility shader missing");
        const std::vector<char> bytes(std::istreambuf_iterator<char>{file},{});
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
        check(bool(shader),"GPU visibility shader unavailable");
        pipelines_[i]=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layout_));
        check(bool(pipelines_[i]),"GPU visibility pipeline unavailable");
    }
}
GpuVisibility::Slot& GpuVisibility::prepare(nvrhi::ICommandList* commands,unsigned frame,nvrhi::IBuffer* draws,nvrhi::IBuffer* objects,
                                           unsigned count,std::span<const DirectX::XMFLOAT3> centers,std::span<const std::uint32_t> views) {
    check(frame<slots.size() && count<=max_records && centers.size()<=max_records && views.size()<=max_records,"GPU visibility inputs exceed dispatch capacity");
    auto& slot=slots[frame];bool rebind=slot.draws!=draws || slot.objects!=objects;
    slot.draws=draws;slot.objects=objects;slot.draw_count=count;
    const auto buffer=[&](std::uint64_t bytes,unsigned stride,bool raw,bool args,const char* name) {
        auto result=device_->createBuffer(nvrhi::BufferDesc().setByteSize(bytes).setStructStride(stride)
            .setCanHaveRawViews(raw).setCanHaveUAVs(true).setIsDrawIndirectArgs(args).setDebugName(name)
            .enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
        check(bool(result),"GPU visibility buffer unavailable");return result;
    };
    if(slot.capacity<count || !slot.capacity) {
        slot.capacity=std::max(group_size,std::bit_ceil(count));rebind=true;
        slot.keys=buffer(std::uint64_t(slot.capacity)*key_bytes,key_bytes,false,false,"visibility sort keys");
        slot.scratch=buffer(slot.capacity*16,16,false,false,"visibility compact commands");
        slot.groups=buffer(slot.capacity/group_size*16,16,false,false,"visibility group prefixes");
        slot.arguments=buffer(std::uint64_t(slot.capacity)*4*36+16,0,true,true,"GPU constructed draw arguments");
    }
    if(slot.center_capacity<centers.size() || !slot.center_capacity) {
        slot.center_capacity=std::max(1u,std::bit_ceil(unsigned(centers.size())));rebind=true;
        slot.centers=buffer(slot.center_capacity*sizeof(DirectX::XMFLOAT3),sizeof(DirectX::XMFLOAT3),false,false,"visibility skin centers");
    }
    if(!centers.empty())write_buffer(commands,slot.centers,centers.data(),centers.size_bytes());
    if(slot.view_capacity<views.size() || !slot.view_capacity) {
        slot.view_capacity=std::max(1u,std::bit_ceil(unsigned(views.size())));rebind=true;
        slot.views=buffer(slot.view_capacity*sizeof(std::uint32_t),sizeof(std::uint32_t),false,false,"visibility object views");
        slot.uploaded_views.clear();
    }
    slot.view_upload_bytes=0;
    if(!views.empty() && !std::equal(views.begin(),views.end(),slot.uploaded_views.begin(),slot.uploaded_views.end())) {
        write_buffer(commands,slot.views,views.data(),views.size_bytes());
        slot.uploaded_views.assign(views.begin(),views.end());slot.view_upload_bytes=views.size_bytes();
    }
    if(!slot.counts) {
        slot.counts=buffer(counter_bytes,0,true,true,"GPU draw counts");
        slot.readback=device_->createBuffer(nvrhi::BufferDesc().setByteSize(view_count*counter_bytes).setCpuAccess(nvrhi::CpuAccessMode::Read)
            .setDebugName("GPU visibility readback").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
        check(bool(slot.readback),"GPU visibility readback unavailable");rebind=true;
    }
    if(rebind) {
        slot.binding=device_->createBindingSet(nvrhi::BindingSetDesc()
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,slot.draws)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,slot.objects))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,slot.centers)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(3,slot.views))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(0,slot.keys))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(1,slot.scratch)).addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(2,slot.groups))
            .addItem(nvrhi::BindingSetItem::RawBuffer_UAV(3,slot.arguments)).addItem(nvrhi::BindingSetItem::RawBuffer_UAV(4,slot.counts))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Constants))),layout_);
        check(bool(slot.binding),"GPU visibility bindings unavailable");
    }
    return slot;
}
void GpuVisibility::build(nvrhi::ICommandList* commands,Slot& slot,unsigned view,DirectX::FXMMATRIX camera_view,
                          const DirectX::XMFLOAT3& direction,bool merge,bool readback,bool split,bool nearest_first,DirectX::XMFLOAT2 blend_skip) {
    check(view<view_count,"GPU visibility view out of range");
    Constants constants{};DirectX::XMStoreFloat4x4(&constants.view,camera_view);
    constants.probe_direction={direction.x,direction.y,direction.z,0};
    constants.limits={slot.draw_count,slot.capacity,view,unsigned(merge)};
    constants.sort.z=unsigned(split);constants.sort.w=unsigned(nearest_first); // the sort passes set only x and y
    constants.blend_skip={blend_skip.x,blend_skip.y,0,0};
    commands->clearState();slot.dispatches=0;
    const auto dispatch=[&](unsigned pipeline,unsigned count) {
        // Reusing a binding set does not ask NVRHI to insert UAV dependencies again.
        if(pipeline>=1 && pipeline<=3)commands->setBufferState(slot.keys,nvrhi::ResourceStates::UnorderedAccess);
        if(pipeline==4 || pipeline==5)commands->setBufferState(slot.groups,nvrhi::ResourceStates::UnorderedAccess);
        if(pipeline==5) {
            commands->setBufferState(slot.scratch,nvrhi::ResourceStates::UnorderedAccess);
            commands->setBufferState(slot.counts,nvrhi::ResourceStates::UnorderedAccess);
        }
        commands->setComputeState(nvrhi::ComputeState().setPipeline(pipelines_[pipeline]).addBindingSet(slot.binding));
        commands->setPushConstants(&constants,sizeof(constants));
        commands->dispatch(count);++slot.dispatches;
    };
    const auto groups=slot.capacity/group_size;
    dispatch(0,groups);
    for(unsigned size=group_size*2;size<=slot.capacity;size*=2) {
        constants.sort.x=size;
        for(unsigned stride=size/2;stride>=group_size;stride/=2) {constants.sort.y=stride;dispatch(1,groups);}
        dispatch(2,groups);
    }
    dispatch(3,groups);dispatch(4,1);dispatch(5,groups);
    if(readback) {
        commands->copyBuffer(slot.readback,view*counter_bytes,slot.counts,0,counter_bytes);slot.pending|=1u<<view;
    }
}
}
