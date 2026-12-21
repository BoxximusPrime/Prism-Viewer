#include "gpu_buffer_upload.h"
#include "io_counters.h"
#include "texture_span.h"
#include "gpu_uploads.h"
#include "skin_thickness.h"
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace prism {
namespace {
void require(bool condition) { if(!condition) throw std::runtime_error("invalid upload resource"); }
}
GpuUploads::GpuUploads(nvrhi::DeviceHandle device):device_(std::move(device)),worker_([this](auto stop){counters::name_thread("GPU uploads");run(stop);}) {}
GpuUploads::~GpuUploads() { finish(); }
bool GpuUploads::submit(const std::shared_ptr<Request>& request) {
    std::lock_guard lock(mutex_);
    const auto limit=memory_.limit();
    if(closing_ || queue_.size()>=std::max<std::size_t>(1,limit/4096) || retained_>limit || request->bytes>limit-retained_) return false;
    request->queued=std::chrono::steady_clock::now();
    retained_+=request->bytes;
    if(request->urgent) {
        // Urgent requests stay FIFO among themselves, ahead of all ordinary work.
        const auto position=std::find_if(queue_.begin(),queue_.end(),[](const auto& item){return !item->urgent;});
        queue_.insert(position,request);
    } else queue_.push_back(request); changed_.notify_all(); return true;
}
void GpuUploads::finish() {
    {std::lock_guard lock(mutex_); closing_=true;}
    worker_.request_stop(); changed_.notify_all();
    if(worker_.joinable()) worker_.join();
}
void GpuUploads::prepare(Request& request,nvrhi::ICommandList* commands) {
    if(request.mesh) {
        const auto& mesh=*request.mesh;
        require(!mesh.vertices.empty() && !mesh.indices.empty());
        require(!mesh.morphs || (request.influences && valid_morph_data(*mesh.morphs,mesh.vertices.size())));
        auto lo=mesh.vertices.front().position,hi=lo;
        for(const auto& vertex:mesh.vertices) {
            const auto& p=vertex.position;
            require(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z));
            lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
            hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
        }
        request.bounds_center={(lo.x+hi.x)*.5f,(lo.y+hi.y)*.5f,(lo.z+hi.z)*.5f};
        const auto dx=hi.x-request.bounds_center.x,dy=hi.y-request.bounds_center.y,dz=hi.z-request.bounds_center.z;
        request.bounds_radius=std::sqrt(dx*dx+dy*dy+dz*dz);
        request.texture_span=texture_span(mesh);
        request.sections=mesh.sections;
        if(request.sections.empty()) request.sections.push_back({0,unsigned(mesh.vertices.size()),0,unsigned(mesh.indices.size())});
        for(const auto& section:request.sections) {
            require(section.first_vertex<=mesh.vertices.size() && section.vertex_count<=mesh.vertices.size()-section.first_vertex &&
                    section.first_index<=mesh.indices.size() && section.index_count<=mesh.indices.size()-section.first_index);
            DirectX::XMFLOAT3 a{},b{};
            if(section.vertex_count) {
                a=b=mesh.vertices[section.first_vertex].position;
                for(unsigned i=0;i<section.vertex_count;++i) {
                    const auto& p=mesh.vertices[section.first_vertex+i].position;
                    a={std::min(a.x,p.x),std::min(a.y,p.y),std::min(a.z,p.z)};
                    b={std::max(b.x,p.x),std::max(b.y,p.y),std::max(b.z,p.z)};
                }
            }
            request.section_centers.push_back({(a.x+b.x)*.5f,(a.y+b.y)*.5f,(a.z+b.z)*.5f});
        }
        for(auto index:mesh.indices) require(index<mesh.vertices.size());
        if(!request.influences && !mesh.morphs) request.occluders=occluder_triangles(mesh,request.sections);
        if(request.influences) {
            require(request.influences->size()==mesh.vertices.size());
            for(const auto& influence:*request.influences) {
                float total=0;
                for(unsigned i=0;i<4;++i) {
                    require(influence.joints[i]<mesh::max_skin_joints && std::isfinite(influence.weights[i]) && influence.weights[i]>=0);
                    total+=influence.weights[i];
                    // All lanes are fetched by the shader, including zero weights.
                    request.palette_size=std::max(request.palette_size,unsigned(influence.joints[i])+1);
                }
                require(std::abs(total-1.f)<1e-4f);
            }
            const auto weight_bytes=request.influences->size()*sizeof(mesh::Influence);
            // Thickness and how open each far side is follow the weights and morphs, as two halves
            // in one word per vertex, and the last word says where they start: zero when there are
            // none (shaders/scene.hlsl, skin_thickness).
            std::vector<std::uint32_t> thickness;
            if(request.skin_reach>0) {
                const auto depth=mesh::skin_depth(mesh,request.skin_reach);
                thickness.resize(depth.thickness.size());
                for(std::size_t i=0;i<thickness.size();++i)
                    thickness[i]=std::uint32_t(DirectX::PackedVector::XMConvertFloatToHalf(depth.thickness[i]))|
                        std::uint32_t(DirectX::PackedVector::XMConvertFloatToHalf(depth.open[i]))<<16;
            }
            const auto thickness_at=weight_bytes+(mesh.morphs ? mesh.morphs->bytes() : 0),thickness_bytes=thickness.size()*sizeof(std::uint32_t);
            const std::uint32_t thickness_word=thickness.empty() ? 0 : std::uint32_t(thickness_at);
            request.weights=device_->createBuffer(nvrhi::BufferDesc().setByteSize(thickness_at+thickness_bytes+sizeof(thickness_word))
                .setCanHaveRawViews(true).setDebugName("streamed skin weights").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
            require(bool(request.weights));
            write_buffer(commands,request.weights,request.influences->data(),weight_bytes);
            if(!thickness.empty())write_buffer(commands,request.weights,thickness.data(),thickness_bytes,thickness_at);
            write_buffer(commands,request.weights,&thickness_word,sizeof(thickness_word),thickness_at+thickness_bytes);
            if(mesh.morphs) {
                const auto range_bytes=mesh.morphs->ranges.size()*sizeof(MorphRange);
                write_buffer(commands,request.weights,mesh.morphs->ranges.data(),range_bytes,weight_bytes);
                write_buffer(commands,request.weights,mesh.morphs->deltas.data(),mesh.morphs->deltas.size()*sizeof(MorphDelta),weight_bytes+range_bytes);
            }
        }
        request.vertices=device_->createBuffer(nvrhi::BufferDesc().setByteSize(mesh.vertices.size()*sizeof(Vertex)).setIsVertexBuffer(true)
            .setCanHaveRawViews(request.raw_vertices)
            .setDebugName("streamed vertices").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
        request.indices=device_->createBuffer(nvrhi::BufferDesc().setByteSize(mesh.indices.size()*sizeof(std::uint32_t)).setIsIndexBuffer(true)
            .setDebugName("streamed indices").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
        require(request.vertices && request.indices);
        write_buffer(commands,request.vertices,mesh.vertices.data(),mesh.vertices.size()*sizeof(Vertex));
        write_buffer(commands,request.indices,mesh.indices.data(),mesh.indices.size()*sizeof(std::uint32_t));
    } else {
        require(bool(request.image));
        const auto& image=*request.image;
        require(image.width && image.height && image.width<=2048 && image.height<=2048 &&
                image.rgba.size()==std::uint64_t(image.width)*image.height*4);
        const auto blocks=image.blocks.empty() ? texture::Blocks::none : image.block_format;
        const bool compressed=blocks!=texture::Blocks::none;
        require(!compressed || (image.width%4==0 && image.height%4==0));
        request.texture=device_->createTexture(nvrhi::TextureDesc().setWidth(image.width).setHeight(image.height)
            .setMipLevels(unsigned(image.mips.size()+1))
            .setFormat(blocks==texture::Blocks::bc1 ? nvrhi::Format::BC1_UNORM : compressed ? nvrhi::Format::BC7_UNORM : nvrhi::Format::RGBA8_UNORM).setIsTypeless(true)
            .setDebugName("streamed texture").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
        require(bool(request.texture));
        request.allocation=device_->getTextureMemoryRequirements(request.texture).size;
        if(compressed) {
            // Levels are packed back to back; a BC row is one row of 4x4 blocks.
            std::size_t at=0; auto width=image.width,height=image.height;
            for(unsigned level=0;level<=image.mips.size();++level) {
                if(level) {
                    width=std::max(1u,width/2); height=std::max(1u,height/2);
                    require(image.mips[level-1].width==width && image.mips[level-1].height==height);
                }
                const auto bytes=texture::level_bytes(blocks,width,height);
                require(at+bytes<=image.blocks.size());
                commands->writeTexture(request.texture,0,level,image.blocks.data()+at,std::size_t((width+3)/4)*texture::block_bytes(blocks));
                at+=bytes;
            }
            require(at==image.blocks.size());
        } else {
            commands->writeTexture(request.texture,0,0,image.rgba.data(),std::size_t(image.width)*4);
            auto width=image.width,height=image.height;
            for(unsigned i=0;i<image.mips.size();++i) {
                width=std::max(1u,width/2); height=std::max(1u,height/2);
                const auto& mip=image.mips[i];
                require(mip.width==width && mip.height==height && mip.rgba.size()==std::uint64_t(width)*height*4);
                commands->writeTexture(request.texture,0,i+1,mip.rgba.data(),std::size_t(width)*4);
            }
        }
    }
}
void GpuUploads::run(std::stop_token stop) {
    struct Slot { nvrhi::CommandListHandle commands; nvrhi::EventQueryHandle done; std::shared_ptr<Request> request;
        std::uint64_t peak=0;std::chrono::steady_clock::time_point trim_at{}; };
    std::array<Slot,3> slots;
    auto release=[&](std::shared_ptr<Request>& r,State state) {
        r->mesh.reset(); r->image.reset(); r->influences.reset();
        r->state.store(r->cancelled.load() ? State::cancelled : state,std::memory_order_release);
        {std::lock_guard lock(mutex_); retained_-=r->bytes;}
        r.reset();
    };
    nvrhi::CommandListLifetimeTrackerHandle lifetime;
    try {
        lifetime=device_->createCommandListLifetimeTracker(nvrhi::CommandQueue::Copy);
        for(auto& slot:slots) {
            slot.commands=upload_commands(device_,nvrhi::CommandListParameters().setEnableImmediateExecution(false).setQueueType(nvrhi::CommandQueue::Copy)
                .setLifetimeTracker(lifetime));
            slot.done=device_->createEventQuery(); require(slot.commands && slot.done);
        }
        while(!stop.stop_requested()) {
            bool active=false;
            for(auto& slot:slots) {
                if(slot.request) {
                    if(!device_->pollEventQuery(slot.done)) {active=true; continue;}
                    device_->resetEventQuery(slot.done); uploaded_+=slot.request->bytes;
                    release(slot.request,State::ready);
                }
                {std::lock_guard lock(mutex_); if(!queue_.empty()) {slot.request=std::move(queue_.front());queue_.pop_front();}}
                const auto now=std::chrono::steady_clock::now();
                if(now>=slot.trim_at) {
                    const auto keep=upload_retention(std::max(slot.peak,slot.request ? slot.request->bytes : 0),memory_.limit()/slots.size());
                    if(slot.commands->getInternalMemoryUsage().uploadBytes>keep)
                        slot.commands=upload_commands(device_,nvrhi::CommandListParameters().setEnableImmediateExecution(false)
                            .setQueueType(nvrhi::CommandQueue::Copy).setLifetimeTracker(lifetime));
                    require(bool(slot.commands));slot.peak=0;slot.trim_at=now+std::chrono::seconds(5);
                }
                if(!slot.request) continue;
                slot.peak=std::max(slot.peak,slot.request->bytes);
                if(slot.request->cancelled) {release(slot.request,State::cancelled);continue;}
                const bool profile=profiling_.load();
                const auto begin=profile ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                if(profile) queue_us_+=std::chrono::duration_cast<std::chrono::microseconds>(begin-slot.request->queued).count();
                slot.commands->open();
                // Copy queues use COMMON layouts; graphics transitions after the copy fence.
                slot.commands->setEnableAutomaticBarriers(false);
                prepare(*slot.request,slot.commands); slot.commands->close();
                const auto submit=profile ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                if(profile) prepare_us_+=std::chrono::duration_cast<std::chrono::microseconds>(submit-begin).count();
                slot.request->copy_instance=device_->executeCommandList(slot.commands,nvrhi::CommandQueue::Copy);
                device_->setEventQuery(slot.done,nvrhi::CommandQueue::Copy); active=true;
                if(profile) submit_us_+=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-submit).count();
            }
            lifetime->runGarbageCollection();
            std::uint64_t staging=0;
            for(const auto& slot:slots) staging+=slot.commands->getInternalMemoryUsage().uploadBytes;
            staging_=staging;memory_.usage(staging);peak_staging_=std::max(peak_staging_.load(),staging);
            std::unique_lock lock(mutex_);
            if(active) changed_.wait_for(lock,stop,std::chrono::milliseconds(1),[]{return false;});
            else changed_.wait_for(lock,stop,std::chrono::seconds(5),[&]{return !queue_.empty();});
        }
    } catch(const std::exception& error) {
        // Nothing more loads from here on: say so, for the frame's own error that usually follows.
        std::cerr << "GPU uploads stopped: " << error.what() << std::endl;
        std::lock_guard lock(mutex_); closing_=true;
    } catch(...) {
        std::cerr << "GPU uploads stopped" << std::endl;
        std::lock_guard lock(mutex_); closing_=true;
    }
    // Submitted copies own their resources until their fence completes, including cancellation.
    for(auto& slot:slots) if(slot.request) {
        if(slot.request->copy_instance) device_->waitEventQuery(slot.done);
        release(slot.request,stop.stop_requested() ? State::cancelled : State::failed);
    }
    std::deque<std::shared_ptr<Request>> abandoned;
    {std::lock_guard lock(mutex_); abandoned.swap(queue_);}
    for(auto& request:abandoned) release(request,stop.stop_requested() ? State::cancelled : State::failed);
    staging_=0;memory_.usage(0);
}
}
