#include "shader_reload.h"
// NVRHI's D3D12 objects: a reloaded shader's bytecode and a rebuilt pipeline's state object are
// replaced inside the existing objects, which the public interface has no way to do.
#include "d3d12/d3d12-backend.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
std::size_t hash_bytes(const void* data,std::size_t size) {return std::hash<std::string_view>{}(std::string_view(static_cast<const char*>(data),size));}
std::optional<std::vector<char>> read_file(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary); if(!file) return std::nullopt;
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
    if(file.bad()) return std::nullopt;
    return bytes;
}
std::wstring widen(std::string_view text) {return std::wstring(text.begin(),text.end());}
// What NVRHI keys its root signature cache on: the layouts, and whether there is an input layout.
std::size_t signature_key(const nvrhi::BindingLayoutVector& layouts,bool input) {
    std::size_t key=input ? 1 : 0;
    for(const auto& layout:layouts) key=key*1099511628211ull^std::hash<const void*>{}(layout.Get());
    return key;
}
// Many readers or one writer; a waiting writer goes before new readers, so the main thread making a
// pipeline of its own waits for the ones being built, not for the whole build.
struct CacheLock {
    std::mutex mutex; std::condition_variable wake; unsigned readers=0,writers_waiting=0; bool writer=false;
    void lock_shared() {std::unique_lock lock(mutex);wake.wait(lock,[&]{return !writer && !writers_waiting;});++readers;}
    void unlock_shared() {std::unique_lock lock(mutex);if(--readers==0)wake.notify_all();}
    void lock() {std::unique_lock lock(mutex);++writers_waiting;wake.wait(lock,[&]{return !writer && !readers;});--writers_waiting;writer=true;}
    void unlock() {std::unique_lock lock(mutex);writer=false;wake.notify_all();}
};
}

// The device everything is created through. It forwards every call, and remembers the shaders and
// pipelines it made so a reload can find the ones built from a changed file.
struct ShaderReload::Device : nvrhi::RefCounter<nvrhi::IDevice> {
    struct Shader {nvrhi::ShaderHandle handle; std::size_t hash=0;};
    struct File {std::filesystem::file_time_type time; std::size_t hash=0;};
    struct Change {std::size_t old_hash=0; std::vector<char> bytes; std::filesystem::path path;};
    nvrhi::DeviceHandle inner;
    std::mutex mutex;
    std::vector<Shader> shaders;
    std::vector<nvrhi::GraphicsPipelineHandle> graphics;
    std::vector<nvrhi::ComputePipelineHandle> compute;
    std::size_t created=0;
    // Pipelines holding replaced state objects, released once the work recorded before the swap is done.
    std::deque<std::pair<nvrhi::EventQueryHandle,std::vector<nvrhi::RefCountPtr<nvrhi::IResource>>>> retired;
    std::filesystem::path binaries;
    std::map<std::filesystem::path,File> files;  // main thread only
    // Building on the workers. A job is a pipeline handed out and the one a worker made for it.
    struct Job {nvrhi::GraphicsPipelineHandle graphics,made_graphics; nvrhi::ComputePipelineHandle compute,made_compute; std::size_t key=0;};
    CacheLock cache;
    mutable std::mutex build_mutex; std::condition_variable_any build_wake,build_done;
    std::deque<Job> jobs;  // a deque: workers hold jobs while more are added
    std::size_t next=0,done=0,failed=0;
    std::unordered_set<std::size_t> cached_keys;  // root signatures a finished job of this build holds in NVRHI's cache
    std::atomic<bool> deferring=false; bool rebuilding=false;
    bool held=false;  // workers take no job yet (hold_build); build_mutex
    Clock::time_point build_started;
    std::vector<std::jthread> workers;

    Device(nvrhi::IDevice* device,std::filesystem::path directory):inner(device),binaries(std::move(directory)) {if(!binaries.empty())scan();}
    ~Device() {for(auto& worker:workers)worker.request_stop();build_wake.notify_all();workers.clear();}

    // build_mutex held.
    void queue(Job job) {
        if(jobs.empty()) build_started=Clock::now();
        jobs.push_back(std::move(job));
        if(workers.empty()) {
            const unsigned count=std::clamp(std::thread::hardware_concurrency(),2u,17u)-1;
            for(unsigned i=0;i<count;++i) workers.emplace_back([this](std::stop_token stop){work(stop);});
        }
        build_wake.notify_one();
    }
    void work(std::stop_token stop) {
        for(;;) {
            Job* job=nullptr;
            {
                std::unique_lock lock(build_mutex);
                if(!build_wake.wait(lock,stop,[&]{return !held && next<jobs.size();})) return;
                job=&jobs[next++];
            }
            bool known; {std::scoped_lock lock(build_mutex);known=cached_keys.contains(job->key);}
            if(known) {std::shared_lock lock(cache);make(*job);}
            else {std::scoped_lock lock(cache);make(*job);}
            const bool made=job->made_graphics || job->made_compute;
            {std::scoped_lock lock(build_mutex);++done;if(!made)++failed;else cached_keys.insert(job->key);}
            build_done.notify_all();
        }
    }
    void make(Job& job) {
        if(job.graphics) job.made_graphics=inner->createGraphicsPipeline(job.graphics->getDesc(),job.graphics->getFramebufferInfo());
        else job.made_compute=inner->createComputePipeline(job.compute->getDesc());
    }
    bool rebuild() {
        std::scoped_lock lock(mutex); prune();
        std::scoped_lock building(build_mutex);
        if(!jobs.empty()) return false;
        rebuilding=true;
        for(const auto& pipeline:graphics) queue({.graphics=pipeline,.key=signature_key(pipeline->getDesc().bindingLayouts,pipeline->getDesc().inputLayout!=nullptr)});
        for(const auto& pipeline:compute) queue({.compute=pipeline,.key=signature_key(pipeline->getDesc().bindingLayouts,false)});
        build_wake.notify_all();
        return true;
    }
    std::optional<Built> finish(bool wait) {
        std::unique_lock lock(build_mutex);
        if(jobs.empty()) return std::nullopt;
        if(wait) build_done.wait(lock,[&]{return !deferring && done==jobs.size();});
        if(deferring || done<jobs.size()) return std::nullopt;
        Built built{.pipelines=jobs.size(),.failed=failed,.seconds=std::chrono::duration<double>(Clock::now()-build_started).count(),
                    .threads=unsigned(workers.size()),.rebuild=rebuilding};
        auto finished=std::move(jobs); jobs.clear(); next=done=failed=0; cached_keys.clear(); rebuilding=false;
        lock.unlock();
        if(built.failed && built.rebuild) return built;
        // The made pipelines take the old state objects (none, for one handed out unbuilt) and go once the
        // work recorded with those is done.
        std::vector<nvrhi::RefCountPtr<nvrhi::IResource>> replaced;
        for(auto& job:finished) {
            if(job.made_graphics) {
                auto* old=static_cast<nvrhi::d3d12::GraphicsPipeline*>(job.graphics.Get()); auto* made=static_cast<nvrhi::d3d12::GraphicsPipeline*>(job.made_graphics.Get());
                std::swap(old->pipelineState,made->pipelineState);std::swap(old->rootSignature,made->rootSignature);std::swap(old->requiresBlendFactor,made->requiresBlendFactor);
                if(made->pipelineState) replaced.emplace_back(made);
            } else if(job.made_compute) {
                auto* old=static_cast<nvrhi::d3d12::ComputePipeline*>(job.compute.Get()); auto* made=static_cast<nvrhi::d3d12::ComputePipeline*>(job.made_compute.Get());
                std::swap(old->pipelineState,made->pipelineState);std::swap(old->rootSignature,made->rootSignature);
                if(made->pipelineState) replaced.emplace_back(made);
            }
        }
        if(!replaced.empty()) {
            auto query=inner->createEventQuery(); inner->setEventQuery(query,nvrhi::CommandQueue::Graphics);
            std::scoped_lock retiring(mutex); retired.emplace_back(std::move(query),std::move(replaced));
        }
        return built;
    }
    std::optional<Progress> progress() const {
        std::scoped_lock lock(build_mutex);
        if(jobs.empty()) return std::nullopt;
        return Progress{done,jobs.size()};
    }

    // Records that nothing else holds are dropped now and then; the lock is held.
    void prune() {
        std::erase_if(shaders,[](const Shader& shader){return shader.handle->GetRefCount()==1;});
        std::erase_if(graphics,[](const auto& pipeline){return pipeline->GetRefCount()==1;});
        std::erase_if(compute,[](const auto& pipeline){return pipeline->GetRefCount()==1;});
    }
    // Not while a build runs: a pipeline let go here may take the last hold on a root signature, which leaves NVRHI's cache.
    void noted() {if(++created%256==0 && building_idle()) prune();}
    bool building_idle() const {std::scoped_lock lock(build_mutex);return jobs.empty();}

    // The .dxil files whose bytes changed since the last scan.
    std::vector<Change> scan() {
        std::vector<Change> changes; std::error_code error;
        for(auto it=std::filesystem::directory_iterator(binaries,error);!error && it!=std::filesystem::directory_iterator();it.increment(error)) {
            if(it->path().extension()!=".dxil") continue;
            std::error_code time_error; const auto time=it->last_write_time(time_error); if(time_error) continue;
            const auto known=files.find(it->path());
            if(known!=files.end() && known->second.time==time) continue;
            auto bytes=read_file(it->path()); if(!bytes) continue;  // still being written; the next scan sees it
            const auto hash=hash_bytes(bytes->data(),bytes->size());
            if(known!=files.end() && known->second.hash!=hash) changes.push_back({known->second.hash,std::move(*bytes),it->path()});
            files[it->path()]={time,hash};
        }
        return changes;
    }

    // Gives the shaders created from changed files their new bytecode and rebuilds the pipelines using them.
    void update(const std::vector<Change>& changes,Report& report) {
        std::scoped_lock lock(mutex); prune();
        // Two files with identical old bytes are indistinguishable here; the shaders made from either take the change.
        std::unordered_map<std::size_t,const Change*> by_hash;
        for(const auto& change:changes) by_hash.emplace(change.old_hash,&change);
        struct Swapped {nvrhi::d3d12::Shader* shader; std::vector<char> bytecode; Shader* record; std::size_t hash;};
        std::vector<Swapped> swapped; std::unordered_set<nvrhi::IShader*> changed;
        for(auto& record:shaders) if(const auto found=by_hash.find(record.hash);found!=by_hash.end()) {
            auto* shader=static_cast<nvrhi::d3d12::Shader*>(record.handle.Get());
            swapped.push_back({shader,std::move(shader->bytecode),&record,record.hash});
            shader->bytecode=found->second->bytes; record.hash=hash_bytes(shader->bytecode.data(),shader->bytecode.size());
            changed.insert(shader);
        }
        report.shaders=swapped.size();
        if(swapped.empty()) return;
        const auto uses=[&](nvrhi::IShader* shader){return shader && changed.contains(shader);};
        std::vector<std::pair<nvrhi::IGraphicsPipeline*,nvrhi::GraphicsPipelineHandle>> new_graphics;
        std::vector<std::pair<nvrhi::IComputePipeline*,nvrhi::ComputePipelineHandle>> new_compute;
        bool rejected=false;
        std::unique_lock building(cache);
        for(const auto& pipeline:graphics) {
            const auto& desc=pipeline->getDesc();
            if(!(uses(desc.VS)||uses(desc.HS)||uses(desc.DS)||uses(desc.GS)||uses(desc.PS))) continue;
            auto fresh=inner->createGraphicsPipeline(desc,pipeline->getFramebufferInfo());
            if(!fresh) {rejected=true;break;}
            new_graphics.emplace_back(pipeline.Get(),std::move(fresh));
        }
        for(const auto& pipeline:compute) {
            if(rejected) break;
            if(!uses(pipeline->getDesc().CS)) continue;
            auto fresh=inner->createComputePipeline(pipeline->getDesc());
            if(!fresh) {rejected=true;break;}
            new_compute.emplace_back(pipeline.Get(),std::move(fresh));
        }
        building.unlock();
        if(rejected) {
            for(auto& swap:swapped) {swap.shader->bytecode=std::move(swap.bytecode);swap.record->hash=swap.hash;}
            // The shaders still hold the old bytes, so the next scan compares with those, not the refused ones,
            // and reads every one of these files again: a fix to one must not leave the others behind.
            for(const auto& change:changes) files[change.path]={std::filesystem::file_time_type::min(),change.old_hash};
            report.rejected=true;report.shaders=0;
            return;
        }
        std::vector<nvrhi::RefCountPtr<nvrhi::IResource>> replaced;
        for(auto& [pipeline,fresh]:new_graphics) {
            auto* old=static_cast<nvrhi::d3d12::GraphicsPipeline*>(pipeline); auto* made=static_cast<nvrhi::d3d12::GraphicsPipeline*>(fresh.Get());
            std::swap(old->pipelineState,made->pipelineState);std::swap(old->rootSignature,made->rootSignature);std::swap(old->requiresBlendFactor,made->requiresBlendFactor);
            replaced.emplace_back(fresh.Get());
        }
        for(auto& [pipeline,fresh]:new_compute) {
            auto* old=static_cast<nvrhi::d3d12::ComputePipeline*>(pipeline); auto* made=static_cast<nvrhi::d3d12::ComputePipeline*>(fresh.Get());
            std::swap(old->pipelineState,made->pipelineState);std::swap(old->rootSignature,made->rootSignature);
            replaced.emplace_back(fresh.Get());
        }
        report.pipelines=replaced.size();
        auto query=inner->createEventQuery(); inner->setEventQuery(query,nvrhi::CommandQueue::Graphics);
        retired.emplace_back(std::move(query),std::move(replaced));
    }
    void collect() {while(!retired.empty() && inner->pollEventQuery(retired.front().first)) retired.pop_front();}

    // Recording.
    nvrhi::ShaderHandle createShader(const nvrhi::ShaderDesc& d,const void* binary,size_t binarySize) override {
        auto shader=inner->createShader(d,binary,binarySize);
        if(shader) {std::scoped_lock lock(mutex);shaders.push_back({shader,hash_bytes(binary,binarySize)});noted();}
        return shader;
    }
    nvrhi::GraphicsPipelineHandle createGraphicsPipeline(const nvrhi::GraphicsPipelineDesc& desc,nvrhi::FramebufferInfo const& fbinfo) override {
        nvrhi::GraphicsPipelineHandle pipeline;
        if(deferring) {
            auto* unbuilt=new nvrhi::d3d12::GraphicsPipeline(); unbuilt->desc=desc; unbuilt->framebufferInfo=fbinfo;
            pipeline=nvrhi::GraphicsPipelineHandle::Create(unbuilt);
            std::scoped_lock lock(build_mutex); queue({.graphics=pipeline,.key=signature_key(desc.bindingLayouts,desc.inputLayout!=nullptr)});
        } else {std::scoped_lock lock(cache);pipeline=inner->createGraphicsPipeline(desc,fbinfo);}
        if(pipeline) {std::scoped_lock lock(mutex);graphics.push_back(pipeline);noted();}
        return pipeline;
    }
    nvrhi::GraphicsPipelineHandle createGraphicsPipeline(const nvrhi::GraphicsPipelineDesc& desc,nvrhi::IFramebuffer* fb) override {
        return fb ? createGraphicsPipeline(desc,fb->getFramebufferInfo()) : nullptr;
    }
    nvrhi::ComputePipelineHandle createComputePipeline(const nvrhi::ComputePipelineDesc& desc) override {
        nvrhi::ComputePipelineHandle pipeline;
        if(deferring) {
            auto* unbuilt=new nvrhi::d3d12::ComputePipeline(); unbuilt->desc=desc;
            pipeline=nvrhi::ComputePipelineHandle::Create(unbuilt);
            std::scoped_lock lock(build_mutex); queue({.compute=pipeline,.key=signature_key(desc.bindingLayouts,false)});
        } else {std::scoped_lock lock(cache);pipeline=inner->createComputePipeline(desc);}
        if(pipeline) {std::scoped_lock lock(mutex);compute.push_back(pipeline);noted();}
        return pipeline;
    }
    nvrhi::MeshletPipelineHandle createMeshletPipeline(const nvrhi::MeshletPipelineDesc& desc,nvrhi::IFramebuffer* fb) override {
        return fb ? createMeshletPipeline(desc,fb->getFramebufferInfo()) : nullptr;
    }

    // Everything else is passed straight through.
    nvrhi::Object getNativeObject(nvrhi::ObjectType objectType) override {return inner->getNativeObject(objectType);}
    nvrhi::HeapHandle createHeap(const nvrhi::HeapDesc& d) override {return inner->createHeap(d);}
    bool queryTopLevelAccelStructPrebuildInfo(const nvrhi::rt::AccelStructDesc& desc,uint32_t instanceCount,nvrhi::rt::AccelStructPrebuildInfo& outInfo) override {return inner->queryTopLevelAccelStructPrebuildInfo(desc,instanceCount,outInfo);}
    nvrhi::TextureHandle createTexture(const nvrhi::TextureDesc& d) override {return inner->createTexture(d);}
    nvrhi::MemoryRequirements getTextureMemoryRequirements(nvrhi::ITexture* texture) override {return inner->getTextureMemoryRequirements(texture);}
    bool bindTextureMemory(nvrhi::ITexture* texture,nvrhi::IHeap* heap,uint64_t offset) override {return inner->bindTextureMemory(texture,heap,offset);}
    nvrhi::TextureHandle createHandleForNativeTexture(nvrhi::ObjectType objectType,nvrhi::Object texture,const nvrhi::TextureDesc& desc) override {return inner->createHandleForNativeTexture(objectType,texture,desc);}
    nvrhi::StagingTextureHandle createStagingTexture(const nvrhi::TextureDesc& d,nvrhi::CpuAccessMode cpuAccess) override {return inner->createStagingTexture(d,cpuAccess);}
    void* mapStagingTexture(nvrhi::IStagingTexture* tex,const nvrhi::TextureSlice& slice,nvrhi::CpuAccessMode cpuAccess,size_t* outRowPitch) override {return inner->mapStagingTexture(tex,slice,cpuAccess,outRowPitch);}
    void unmapStagingTexture(nvrhi::IStagingTexture* tex) override {inner->unmapStagingTexture(tex);}
    void getTextureTiling(nvrhi::ITexture* texture,uint32_t* numTiles,nvrhi::PackedMipDesc* desc,nvrhi::TileShape* tileShape,uint32_t* subresourceTilingsNum,nvrhi::SubresourceTiling* subresourceTilings) override {inner->getTextureTiling(texture,numTiles,desc,tileShape,subresourceTilingsNum,subresourceTilings);}
    void updateTextureTileMappings(nvrhi::ITexture* texture,const nvrhi::TextureTilesMapping* tileMappings,uint32_t numTileMappings,nvrhi::CommandQueue executionQueue) override {inner->updateTextureTileMappings(texture,tileMappings,numTileMappings,executionQueue);}
    nvrhi::SamplerFeedbackTextureHandle createSamplerFeedbackTexture(nvrhi::ITexture* pairedTexture,const nvrhi::SamplerFeedbackTextureDesc& desc) override {return inner->createSamplerFeedbackTexture(pairedTexture,desc);}
    nvrhi::SamplerFeedbackTextureHandle createSamplerFeedbackForNativeTexture(nvrhi::ObjectType objectType,nvrhi::Object texture,nvrhi::ITexture* pairedTexture) override {return inner->createSamplerFeedbackForNativeTexture(objectType,texture,pairedTexture);}
    nvrhi::BufferHandle createBuffer(const nvrhi::BufferDesc& d) override {return inner->createBuffer(d);}
    void* mapBuffer(nvrhi::IBuffer* buffer,nvrhi::CpuAccessMode cpuAccess) override {return inner->mapBuffer(buffer,cpuAccess);}
    void unmapBuffer(nvrhi::IBuffer* buffer) override {inner->unmapBuffer(buffer);}
    nvrhi::MemoryRequirements getBufferMemoryRequirements(nvrhi::IBuffer* buffer) override {return inner->getBufferMemoryRequirements(buffer);}
    bool bindBufferMemory(nvrhi::IBuffer* buffer,nvrhi::IHeap* heap,uint64_t offset) override {return inner->bindBufferMemory(buffer,heap,offset);}
    nvrhi::BufferHandle createHandleForNativeBuffer(nvrhi::ObjectType objectType,nvrhi::Object buffer,const nvrhi::BufferDesc& desc) override {return inner->createHandleForNativeBuffer(objectType,buffer,desc);}
    nvrhi::ShaderHandle createShaderSpecialization(nvrhi::IShader* baseShader,const nvrhi::ShaderSpecialization* constants,uint32_t numConstants) override {return inner->createShaderSpecialization(baseShader,constants,numConstants);}
    nvrhi::ShaderLibraryHandle createShaderLibrary(const void* binary,size_t binarySize) override {return inner->createShaderLibrary(binary,binarySize);}
    nvrhi::SamplerHandle createSampler(const nvrhi::SamplerDesc& d) override {return inner->createSampler(d);}
    nvrhi::InputLayoutHandle createInputLayout(const nvrhi::VertexAttributeDesc* d,uint32_t attributeCount,nvrhi::IShader* vertexShader) override {return inner->createInputLayout(d,attributeCount,vertexShader);}
    nvrhi::EventQueryHandle createEventQuery() override {return inner->createEventQuery();}
    void setEventQuery(nvrhi::IEventQuery* query,nvrhi::CommandQueue queue) override {inner->setEventQuery(query,queue);}
    bool pollEventQuery(nvrhi::IEventQuery* query) override {return inner->pollEventQuery(query);}
    void waitEventQuery(nvrhi::IEventQuery* query) override {inner->waitEventQuery(query);}
    void resetEventQuery(nvrhi::IEventQuery* query) override {inner->resetEventQuery(query);}
    nvrhi::TimerQueryHandle createTimerQuery() override {return inner->createTimerQuery();}
    bool pollTimerQuery(nvrhi::ITimerQuery* query) override {return inner->pollTimerQuery(query);}
    float getTimerQueryTime(nvrhi::ITimerQuery* query) override {return inner->getTimerQueryTime(query);}
    void resetTimerQuery(nvrhi::ITimerQuery* query) override {inner->resetTimerQuery(query);}
    nvrhi::GraphicsAPI getGraphicsAPI() override {return inner->getGraphicsAPI();}
    nvrhi::FramebufferHandle createFramebuffer(const nvrhi::FramebufferDesc& desc) override {return inner->createFramebuffer(desc);}
    nvrhi::MeshletPipelineHandle createMeshletPipeline(const nvrhi::MeshletPipelineDesc& desc,nvrhi::FramebufferInfo const& fbinfo) override {std::scoped_lock lock(cache);return inner->createMeshletPipeline(desc,fbinfo);}
    nvrhi::rt::PipelineHandle createRayTracingPipeline(const nvrhi::rt::PipelineDesc& desc) override {return inner->createRayTracingPipeline(desc);}
    nvrhi::BindingLayoutHandle createBindingLayout(const nvrhi::BindingLayoutDesc& desc) override {return inner->createBindingLayout(desc);}
    nvrhi::BindingLayoutHandle createBindlessLayout(const nvrhi::BindlessLayoutDesc& desc) override {return inner->createBindlessLayout(desc);}
    nvrhi::BindingSetHandle createBindingSet(const nvrhi::BindingSetDesc& desc,nvrhi::IBindingLayout* layout) override {return inner->createBindingSet(desc,layout);}
    nvrhi::DescriptorTableHandle createDescriptorTable(nvrhi::IBindingLayout* layout) override {return inner->createDescriptorTable(layout);}
    void resizeDescriptorTable(nvrhi::IDescriptorTable* descriptorTable,uint32_t newSize,bool keepContents) override {inner->resizeDescriptorTable(descriptorTable,newSize,keepContents);}
    bool writeDescriptorTable(nvrhi::IDescriptorTable* descriptorTable,const nvrhi::BindingSetItem& item) override {return inner->writeDescriptorTable(descriptorTable,item);}
    nvrhi::rt::OpacityMicromapHandle createOpacityMicromap(const nvrhi::rt::OpacityMicromapDesc& desc) override {return inner->createOpacityMicromap(desc);}
    nvrhi::rt::AccelStructHandle createAccelStruct(const nvrhi::rt::AccelStructDesc& desc) override {return inner->createAccelStruct(desc);}
    nvrhi::MemoryRequirements getAccelStructMemoryRequirements(nvrhi::rt::IAccelStruct* as) override {return inner->getAccelStructMemoryRequirements(as);}
    nvrhi::rt::cluster::OperationSizeInfo getClusterOperationSizeInfo(const nvrhi::rt::cluster::OperationParams& params) override {return inner->getClusterOperationSizeInfo(params);}
    bool bindAccelStructMemory(nvrhi::rt::IAccelStruct* as,nvrhi::IHeap* heap,uint64_t offset) override {return inner->bindAccelStructMemory(as,heap,offset);}
    nvrhi::CommandListHandle createCommandList(const nvrhi::CommandListParameters& params) override {return inner->createCommandList(params);}
    uint64_t executeCommandLists(nvrhi::ICommandList* const* pCommandLists,size_t numCommandLists,nvrhi::CommandQueue executionQueue) override {return inner->executeCommandLists(pCommandLists,numCommandLists,executionQueue);}
    void queueWaitForCommandList(nvrhi::CommandQueue waitQueue,nvrhi::CommandQueue executionQueue,uint64_t instance) override {inner->queueWaitForCommandList(waitQueue,executionQueue,instance);}
    bool waitForIdle() override {return inner->waitForIdle();}
    nvrhi::CommandListLifetimeTrackerHandle createCommandListLifetimeTracker(nvrhi::CommandQueue executionQueue) override {return inner->createCommandListLifetimeTracker(executionQueue);}
    void runGarbageCollection() override {inner->runGarbageCollection();}
    bool queryFeatureSupport(nvrhi::Feature feature,void* pInfo,size_t infoSize) override {return inner->queryFeatureSupport(feature,pInfo,infoSize);}
    nvrhi::FormatSupport queryFormatSupport(nvrhi::Format format) override {return inner->queryFormatSupport(format);}
    nvrhi::coopvec::DeviceFeatures queryCoopVecFeatures() override {return inner->queryCoopVecFeatures();}
    nvrhi::coopvec::MatMulFormatSupport queryCoopVecMatMulFormatSupport(const nvrhi::coopvec::MatMulFormatCombo& combination) override {return inner->queryCoopVecMatMulFormatSupport(combination);}
    nvrhi::coopvec::TrainingFormatSupport queryCoopVecTrainingFormatSupport(nvrhi::coopvec::DataType componentType) override {return inner->queryCoopVecTrainingFormatSupport(componentType);}
    size_t getCoopVecMatrixSize(nvrhi::coopvec::DataType type,nvrhi::coopvec::MatrixLayout layout,int rows,int columns) override {return inner->getCoopVecMatrixSize(type,layout,rows,columns);}
    nvrhi::Object getNativeQueue(nvrhi::ObjectType objectType,nvrhi::CommandQueue queue) override {return inner->getNativeQueue(objectType,queue);}
    nvrhi::IMessageCallback* getMessageCallback() override {return inner->getMessageCallback();}
    bool isAftermathEnabled() override {return inner->isAftermathEnabled();}
    nvrhi::AftermathCrashDumpHelper& getAftermathCrashDumpHelper() override {return inner->getAftermathCrashDumpHelper();}
};

// Polls the shader sources and rebuilds the shader target when one changes.
struct ShaderReload::Watcher {
    struct Build {std::vector<std::string> errors; double seconds=0;};
    using Stamps=std::map<std::filesystem::path,std::filesystem::file_time_type>;
    Options options;
    std::mutex mutex;
    std::optional<Build> finished;
    std::jthread thread;

    explicit Watcher(Options settings):options(std::move(settings)),thread([this](std::stop_token stop){run(stop);}) {}
    std::optional<Build> take() {std::scoped_lock lock(mutex);return std::exchange(finished,std::nullopt);}

    Stamps scan() const {
        Stamps stamps;
        for(const auto& root:options.sources) {
            std::error_code error;
            for(auto it=std::filesystem::recursive_directory_iterator(root,error);!error && it!=std::filesystem::recursive_directory_iterator();it.increment(error)) {
                const auto extension=it->path().extension();
                if(extension!=".hlsl" && extension!=".hlsli") continue;
                std::error_code time_error; const auto time=it->last_write_time(time_error);
                if(!time_error) stamps[it->path()]=time;
            }
        }
        return stamps;
    }
    static bool pause(std::stop_token stop,std::chrono::milliseconds duration) {
        std::mutex waiting; std::condition_variable_any wake; std::unique_lock lock(waiting);
        wake.wait_for(lock,stop,duration,[]{return false;});
        return !stop.stop_requested();
    }
    void run(std::stop_token stop) {
        auto stamps=scan();
        while(pause(stop,std::chrono::milliseconds(250))) {
            auto now=scan(); if(now==stamps) continue;
            // Editors save in steps; let the files settle before building.
            for(auto settled=now;;settled=now) {if(!pause(stop,std::chrono::milliseconds(150))) return; now=scan(); if(now==settled) break;}
            std::string names;
            for(const auto& [path,time]:now) if(const auto old=stamps.find(path);old==stamps.end() || old->second!=time) names+=(names.empty() ? "" : ", ")+path.filename().string();
            stamps=now;
            if(names.empty()) continue;  // only removals
            std::cout << "Shader reload: " << names << " changed, rebuilding shaders" << std::endl;
            auto result=build(stop);
            std::scoped_lock lock(mutex); finished=std::move(result);
        }
    }

    // Runs `cmake --build` for the shader target and keeps its error lines.
    Build build(std::stop_token stop) const {
        const auto started=Clock::now(); Build result; std::string output;
        auto command=L"\""+options.cmake.wstring()+L"\" --build \""+options.build.wstring()+L"\" --config "+widen(options.config)+L" --target "+widen(options.target)+L" -- /nologo /v:q /m";
        SECURITY_ATTRIBUTES security{sizeof(security),nullptr,TRUE};
        HANDLE read=nullptr,write=nullptr;
        if(!CreatePipe(&read,&write,&security,0)) {result.errors.push_back("could not create the build output pipe");return result;}
        SetHandleInformation(read,HANDLE_FLAG_INHERIT,0);
        STARTUPINFOW startup{}; startup.cb=sizeof(startup); startup.dwFlags=STARTF_USESTDHANDLES; startup.hStdOutput=write; startup.hStdError=write;
        PROCESS_INFORMATION process{};
        const bool started_process=CreateProcessW(nullptr,command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process);
        CloseHandle(write);
        if(!started_process) {CloseHandle(read);result.errors.push_back("could not start "+options.cmake.string());return result;}
        std::stop_callback cancel(stop,[&]{TerminateProcess(process.hProcess,1);});
        // Read until the process exits rather than until the pipe closes: MSBuild's reused nodes can keep it open.
        const auto drain=[&] {
            DWORD available=0; char buffer[4096];
            while(PeekNamedPipe(read,nullptr,0,nullptr,&available,nullptr) && available) {
                DWORD got=0; if(!ReadFile(read,buffer,sizeof(buffer),&got,nullptr) || !got) break;
                output.append(buffer,got);
            }
        };
        for(bool exited=false;!exited;) {exited=WaitForSingleObject(process.hProcess,50)==WAIT_OBJECT_0;drain();}
        DWORD code=1; GetExitCodeProcess(process.hProcess,&code);
        CloseHandle(process.hThread);CloseHandle(process.hProcess);CloseHandle(read);
        // dxc reports a scene.hlsl error once per variant; keep each distinct line once.
        std::unordered_set<std::string> seen; std::size_t begin=0;
        while(begin<output.size()) {
            auto end=output.find('\n',begin); if(end==std::string::npos) end=output.size();
            std::string line=output.substr(begin,end-begin); begin=end+1;
            while(!line.empty() && (line.back()=='\r' || line.back()==' ')) line.pop_back();
            if(line.find(": error")==std::string::npos && line.find(" error ")==std::string::npos) continue;
            if(const auto project=line.rfind(" [");project!=std::string::npos && line.ends_with(".vcxproj]")) line.resize(project);
            while(!line.empty() && line.front()==' ') line.erase(0,1);
            if(seen.insert(line).second) result.errors.push_back(line);
        }
        if(code!=0 && result.errors.empty() && !stop.stop_requested()) result.errors.push_back("the shader build failed (exit code "+std::to_string(code)+")");
        result.seconds=std::chrono::duration<double>(Clock::now()-started).count();
        return result;
    }
};

ShaderReload::ShaderReload(nvrhi::IDevice* device,Options options) {
    device_=nvrhi::RefCountPtr<Device>::Create(new Device(device,options.binaries));
    if(!options.sources.empty()) watcher_=std::make_unique<Watcher>(std::move(options));
}
ShaderReload::~ShaderReload()=default;
nvrhi::IDevice* ShaderReload::device() const {return device_.Get();}
void ShaderReload::defer_pipelines(bool on) {
    device_->deferring=on;
    if(!on) device_->build_done.notify_all();
}
void ShaderReload::hold_build(bool on) {
    {std::scoped_lock lock(device_->build_mutex);if(device_->held==on)return;device_->held=on;}
    if(!on) device_->build_wake.notify_all();
}
bool ShaderReload::rebuild_pipelines() {return device_->rebuild();}
std::optional<ShaderReload::Progress> ShaderReload::building() const {return device_->progress();}
std::optional<ShaderReload::Built> ShaderReload::finish_build(bool wait) {return device_->finish(wait);}

std::optional<ShaderReload::Report> ShaderReload::apply(bool rescan) {
    device_->collect();
    std::optional<Watcher::Build> build; if(watcher_) build=watcher_->take();
    if(!build && !rescan) return std::nullopt;
    const auto started=Clock::now();
    Report report;
    if(build) {report.errors=std::move(build->errors);report.build_seconds=build->seconds;}
    // A failed build still applies what did compile: dxc only writes a file when it succeeds.
    const auto changes=device_->scan();
    for(const auto& change:changes) report.files.push_back(change.path.filename().string());
    if(!changes.empty()) device_->update(changes,report);
    report.apply_ms=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
    if(!report.errors.empty()) {
        std::cout << "Shader reload: the build reported " << report.errors.size() << (report.errors.size()==1 ? " error" : " errors") << '\n';
        for(const auto& line:report.errors) std::cout << "  " << line << '\n';
    }
    std::string files; for(const auto& file:report.files) files+=(files.empty() ? "" : ", ")+file;
    if(report.rejected)
        std::cout << "Shader reload: a pipeline rejected the new " << files << "; every shader keeps its old code. "
                     "A changed resource binding needs a rebuild and restart.\n";
    else if(report.files.empty()) {if(report.errors.empty()) std::cout << "Shader reload: no shader changed\n";}
    else {
        std::cout << "Shader reload: " << report.shaders << (report.shaders==1 ? " shader, " : " shaders, ") << report.pipelines
                  << (report.pipelines==1 ? " pipeline" : " pipelines") << " from " << files;
        if(build) std::cout << " (build " << std::fixed << std::setprecision(1) << report.build_seconds << " s, swap " << std::setprecision(0) << report.apply_ms << " ms)";
        std::cout << std::defaultfloat << '\n';
    }
    std::cout.flush();
    return report;
}

std::optional<ShaderReload::Options> ShaderReload::development_options() {
#if defined(PRISM_SHADER_SOURCE_DIR) && defined(PRISM_SHADER_BUILD_DIR) && defined(PRISM_CMAKE_COMMAND) && defined(PRISM_SHADER_CONFIG)
    const auto source=std::filesystem::path(PRISM_SHADER_SOURCE_DIR).make_preferred();
    std::error_code error;
    if(!std::filesystem::is_directory(source/"shaders",error) || !std::filesystem::is_directory(PRISM_SHADER_BUILD_DIR,error)) return std::nullopt;
    Options options;
    options.binaries=options.build=std::filesystem::path(PRISM_SHADER_BUILD_DIR).make_preferred();
    options.sources={source/"shaders",source/"third_party"/"aces-hill"};
    options.cmake=std::filesystem::path(PRISM_CMAKE_COMMAND).make_preferred();
    options.config=PRISM_SHADER_CONFIG; options.target="prism_all_shaders";
    return options;
#else
    return std::nullopt;
#endif
}

}
