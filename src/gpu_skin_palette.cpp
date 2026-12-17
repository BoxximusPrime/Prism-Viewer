#include "gpu_skin_palette.h"
#include "runtime_paths.h"
#include "gpu_buffer_upload.h"
#include <algorithm>
#include <bit>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace prism {
namespace {
void check(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
}
GpuSkinPalette::GpuSkinPalette(nvrhi::IDevice* device):device_(device) {
    auto desc=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute);
    for(unsigned i=0;i<3;++i)desc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(i));
    desc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,16));
    layout_=device_->createBindingLayout(desc);check(bool(layout_),"skin expansion layout unavailable");
    std::ifstream file(PRISM_SKIN_PALETTE_PATH,std::ios::binary);check(bool(file),"skin expansion shader missing");
    const std::vector<char> bytes(std::istreambuf_iterator<char>{file},{});
    auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
    check(bool(shader),"skin expansion shader unavailable");
    pipeline_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layout_));
    check(bool(pipeline_),"skin expansion pipeline unavailable");
}
void GpuSkinPalette::release(unsigned first,unsigned count) {
    auto next=free_bindings_.lower_bound(first);
    if(next!=free_bindings_.begin()) {
        auto previous=std::prev(next);
        if(previous->first+previous->second==first) {first=previous->first;count+=previous->second;free_bindings_.erase(previous);}
    }
    if(next!=free_bindings_.end() && first+count==next->first) {count+=next->second;free_bindings_.erase(next);}
    free_bindings_.emplace(first,count);
}
void GpuSkinPalette::begin(bool collect) {
    jobs_.clear();joints_.clear();joint_offsets_.clear();last_joints_=nullptr;matrices_=0;binding_upload_bytes=0;
    // Walking every cached binding costs more than the stale ones are worth each frame; add()
    // recognises a stale entry on its own, so this only returns their space.
    if(collect)for(auto it=bindings_.begin();it!=bindings_.end();) {
        if(!it->second.owner.expired()) {++it;continue;}
        release(it->second.first,it->second.count);
        it=bindings_.erase(it);
    }
}
bool GpuSkinPalette::add(const SkinPose& skin,unsigned destination) {
    if(!skin.palette || !skin.palette_validation.source(skin.palette.get(),skin.palette_revision,skin.joints.get(),skin.binding.get()))return false;
    const auto& source=*skin.binding;
    if(source.joints.empty() || source.joints.size()!=skin.palette->size() || source.joints.size()>mesh::max_skin_joints ||
       destination>matrix_limit || source.joints.size()>matrix_limit-destination)return false;
    auto found=bindings_.find(skin.binding.get());
    // A binding that died and whose address was reused is a different binding.
    if(found!=bindings_.end() && found->second.owner.expired()) {
        release(found->second.first,found->second.count);bindings_.erase(found);found=bindings_.end();
    }
    if(found==bindings_.end()) {
        const auto count=unsigned(source.joints.size());
        const auto free=std::find_if(free_bindings_.begin(),free_bindings_.end(),[&](const auto& range){return range.second>=count;});
        if(free==free_bindings_.end() && count>matrix_limit-binding_data_.size())return false;
        unsigned required=0;
        for(const auto& joint:source.joints) {
            if(joint.joint.x>=skin.joints->world.size())return false;
            for(const auto& row:joint.left.m)for(auto value:row)if(!std::isfinite(value))return false;
            required=std::max(required,joint.joint.x+1);
        }
        unsigned first;
        if(free!=free_bindings_.end()) {
            first=free->first;const auto remaining=free->second-count;free_bindings_.erase(free);
            if(remaining)free_bindings_.emplace(first+count,remaining);
        } else {first=unsigned(binding_data_.size());binding_data_.resize(first+count);}
        std::copy(source.joints.begin(),source.joints.end(),binding_data_.begin()+first);
        found=bindings_.emplace(skin.binding.get(),Cached{skin.binding,first,count,required}).first;
        // Each frame consumes changes only after its fence; recycled ranges never mutate in-flight snapshots.
        for(auto& dirty:dirty_bindings_)dirty.push_back({first,count});
    }
    const auto& binding=found->second;
    if(binding.joints>skin.joints->world.size())return false;
    return add(Ready{skin.joints.get(),binding.first,binding.count},destination);
}
bool GpuSkinPalette::ready(const SkinPose& skin,Ready& out) const {
    if(!skin.palette || !skin.palette_validation.source(skin.palette.get(),skin.palette_revision,skin.joints.get(),skin.binding.get()))return false;
    const auto& source=*skin.binding;
    if(source.joints.empty() || source.joints.size()!=skin.palette->size() || source.joints.size()>mesh::max_skin_joints)return false;
    const auto found=bindings_.find(skin.binding.get());
    // A binding not kept yet, or one whose address has gone to another, is add()'s to deal with.
    if(found==bindings_.end() || found->second.owner.expired() || found->second.joints>skin.joints->world.size())return false;
    out={skin.joints.get(),found->second.first,found->second.count};
    return true;
}
bool GpuSkinPalette::add(const Ready& ready,unsigned destination) {
    if(destination>matrix_limit || ready.count>matrix_limit-destination)return false;
    // An avatar's parts arrive together and share one joint set: remember the last one.
    if(ready.joints!=last_joints_) {
        auto joint=joint_offsets_.find(ready.joints);
        if(joint==joint_offsets_.end()) {
            if(ready.joints->world.size()>matrix_limit-joints_.size())return false;
            joint=joint_offsets_.emplace(ready.joints,unsigned(joints_.size())).first;
            joints_.insert(joints_.end(),ready.joints->world.begin(),ready.joints->world.end());
        }
        last_joints_=ready.joints;last_joint_offset_=joint->second;
    }
    jobs_.push_back({ready.first,last_joint_offset_,destination,ready.count});matrices_+=ready.count;
    return true;
}
std::uint64_t GpuSkinPalette::upload(nvrhi::ICommandList* commands,unsigned index,nvrhi::IBuffer* output) {
    check(index<slots.size(),"skin expansion frame slot out of range");
    if(jobs_.empty())return 0;
    auto& slot=slots[index];bool changed=slot.output!=output;slot.output=output;
    const auto ensure=[&](nvrhi::BufferHandle& buffer,std::size_t count,unsigned stride,const char* name) {
        if(buffer && buffer->getDesc().byteSize>=count*stride)return false;
        buffer=device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::bit_ceil(count)*stride).setStructStride(stride)
            .setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(buffer),"skin expansion buffer unavailable");changed=true;return true;
    };
    ensure(slot.joints,joints_.size(),64,"published avatar joints");
    ensure(slot.jobs,jobs_.size(),16,"skin expansion jobs");
    // The table only grows, and the old buffer holds it as this slot last sent it: the GPU copies that across and
    // only the ranges changed since go up. Sending all of it was 42 MB a frame in a crowd, three frames running (a
    // buffer per slot), 20 to 40 ms of recording each (2026-11-28).
    const nvrhi::BufferHandle previous=slot.bindings;
    bool replaced=ensure(slot.bindings,binding_data_.size(),sizeof(SkinBindJoint),"retained skin bindings");
    if(replaced && previous) {
        commands->copyBuffer(slot.bindings,0,previous,0,previous->getDesc().byteSize);replaced=false;
        // Changed ranges overwrite what the copy wrote: a barrier keeps the two copies in order.
        commands->setBufferState(slot.bindings,nvrhi::ResourceStates::ShaderResource);commands->commitBarriers();
    }
    std::uint64_t uploaded=0;
    const auto write=[&](nvrhi::IBuffer* buffer,const void* data,std::uint64_t bytes) {
        write_buffer(commands,buffer,data,bytes);uploaded+=(bytes+255)&~std::uint64_t(255);
    };
    write(slot.joints,joints_.data(),joints_.size()*64);write(slot.jobs,jobs_.data(),jobs_.size()*16);
    auto& dirty=dirty_bindings_[index];
    if(replaced) {
        binding_upload_bytes=binding_data_.size()*sizeof(SkinBindJoint);
        write(slot.bindings,binding_data_.data(),binding_upload_bytes);
    } else {
        std::sort(dirty.begin(),dirty.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        for(std::size_t i=0;i<dirty.size();) {
            const auto first=dirty[i].first;auto end=first+dirty[i++].count;
            while(i<dirty.size() && dirty[i].first<=end) {end=std::max(end,dirty[i].first+dirty[i].count);++i;}
            const auto bytes=std::uint64_t(end-first)*sizeof(SkinBindJoint);
            write_buffer(commands,slot.bindings,binding_data_.data()+first,bytes,std::uint64_t(first)*sizeof(SkinBindJoint));
            binding_upload_bytes+=bytes;uploaded+=(bytes+255)&~std::uint64_t(255);
        }
    }
    dirty.clear();
    if(changed) {
        slot.binding=device_->createBindingSet(nvrhi::BindingSetDesc()
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,slot.joints))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,slot.bindings))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,slot.jobs))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(0,slot.output))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,16)),layout_);
        check(bool(slot.binding),"skin expansion binding unavailable");
    }
    return uploaded;
}
void GpuSkinPalette::dispatch(nvrhi::ICommandList* commands,unsigned index) {
    if(jobs_.empty())return;
    commands->clearState();
    commands->setBufferState(slots[index].output,nvrhi::ResourceStates::UnorderedAccess);
    commands->setComputeState(nvrhi::ComputeState().setPipeline(pipeline_).addBindingSet(slots[index].binding));
    for(unsigned first=0;first<jobs_.size();first+=65535) {
        const DirectX::XMUINT4 constants{first,0,0,0};commands->setPushConstants(&constants,sizeof(constants));
        commands->dispatch(std::min(65535u,unsigned(jobs_.size())-first));
    }
    commands->setBufferState(slots[index].output,nvrhi::ResourceStates::ShaderResource);
    commands->commitBarriers();commands->clearState();
}
}
