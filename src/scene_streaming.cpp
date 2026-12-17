#include "scene_streaming.h"
#include "io_counters.h"
#include "asset_priority.h"
#include "avatar_protocol.h"
#include <cmath>
#include <unordered_map>

namespace prism::streaming {
void SceneStreaming::Dependency::poll() {
    if(ready)return;
    const auto add=[&](const std::optional<session::Uuid>& id,texture::Sampling sampling) {
        if(id && *id!=session::Uuid{} && !avatar::special_texture(*id))
            textures.push_back(client.request_texture(*id,{0,dimension,sampling}));
    };
    std::visit([&](const auto& request) {
        const auto asset=request.snapshot();
        if(!asset.status().final() || !asset.value)return;
        if constexpr(std::is_same_v<std::decay_t<decltype(asset)>,material::Asset>) {
            for(unsigned slot=0;slot<asset.value->textures.size();++slot)
                add(asset.value->textures[slot].image,slot==0 || slot==3 ? texture::Sampling::srgb_mips : texture::Sampling::linear_mips);
        } else {
            add(asset.value->normal.image,texture::Sampling::linear_mips);
            add(asset.value->specular.image,texture::Sampling::srgb_mips);
        }
        ready=true;
    },root);
}
SceneStreaming::SceneStreaming():worker_([this](auto stop){counters::name_thread("Scene streaming");run(stop);}) {}
SceneStreaming::~SceneStreaming() {worker_.request_stop();wake_.notify_all();worker_.join();}
std::shared_ptr<SceneStreaming::Dependency> SceneStreaming::watch(Dependency dependency) {
    auto value=std::make_shared<Dependency>(std::move(dependency));
    std::lock_guard lock(mutex_);
    dependencies_.push_back(value);wake_.notify_all();return value;
}
std::shared_ptr<SceneStreaming::Dependency> SceneStreaming::watch(AssetClient client,Handle<material::Asset> root,unsigned dimension) {
    return watch(Dependency{client,std::move(root),{},dimension});
}
std::shared_ptr<SceneStreaming::Dependency> SceneStreaming::watch(AssetClient client,Handle<legacy::Asset> root,unsigned dimension) {
    return watch(Dependency{client,std::move(root),{},dimension});
}
void SceneStreaming::submit(Input input) {
    std::lock_guard lock(mutex_);pending_=std::move(input);wake_.notify_all();
}
std::optional<SceneStreaming::Output> SceneStreaming::poll() {
    std::lock_guard lock(mutex_);auto out=std::move(completed_);completed_.reset();return out;
}
void SceneStreaming::retire(Output output) {
    std::lock_guard lock(mutex_);retired_.push_back(std::move(output));wake_.notify_all();
}
void SceneStreaming::clear() {
    std::lock_guard lock(mutex_);++generation_;pending_.reset();completed_.reset();dependencies_.clear();
}
SceneStreaming::Output SceneStreaming::evaluate(Input input,std::stop_token stop) {
    Output output{input.epoch};output.textures.reserve(input.textures.size());
    std::unordered_map<std::uint64_t,std::size_t> indices;indices.reserve(input.textures.size());
    for(const auto& texture:input.textures) {
        indices.emplace(texture.serial,output.textures.size());output.textures.push_back({texture.serial});
    }
    const auto sy=std::sin(input.yaw),cy=std::cos(input.yaw),sp=std::sin(input.pitch),cp=std::cos(input.pitch);
    const auto tan_y=.577350269f,tan_x=tan_y*float(input.width)/std::max(1u,input.height);
    const auto side_x=std::sqrt(1+tan_x*tan_x),side_y=std::sqrt(1+tan_y*tan_y);
    const auto range=bounded_draw_distance(input.draw_distance);
    for(const auto& object:input.objects) {
        if(stop.stop_requested())return {};
        const auto x=object.center[0]-input.camera[0],y=object.center[1]-input.camera[1],z=object.center[2]-input.camera[2];
        const auto depth=x*sy*cp+y*sp+z*cy*cp,right=-x*cy+z*sy,up=-x*sy*sp+y*cp-z*cy*sp;
        const auto radius=object.radius*(object.projector ? 1.5f : 1.f);
        const bool visible=object.force_visible || !std::isfinite(depth+right+up+radius) ||
            (!object.occluded && depth>=-radius && (object.projector ? depth<=range+radius : sphere_in_draw_range(x,y,z,radius,range)) &&
             std::abs(right)<=depth*tan_x+radius*side_x && std::abs(up)<=depth*tan_y+radius*side_y);
        const auto distance=std::max(.1f,std::sqrt(x*x+y*y+z*z)-object.radius);
        const auto pixels=object.radius*input.height/(distance*tan_y);
        const auto priority=object.self ? self_priority : object.full_detail && visible ? 100 : projected_priority(pixels,visible);
        // Resolution follows how the mesh maps its textures: the pixels one texture width covers on screen,
        // with a 2x detail margin. Priority uses the screen footprint.
        // Never less than the object's diameter, which was the whole rule before meshes were measured.
        const auto span=std::clamp(object.texture_span,2*object.radius,16*object.radius);
        const auto texels=span*input.height/(distance*tan_y);
        unsigned dimension=128;while(dimension<2048 && dimension<texels)dimension*=2;
        if(object.full_detail || object.self)dimension=2048;
        if(!visible && !object.self && (object.avatar || object.projector))dimension=0;
        if(object.uses)for(const auto& use:*object.uses)if(const auto found=indices.find(use.serial);found!=indices.end()) {
            auto& demand=output.textures[found->second];
            demand.visible|=visible && use.surface;
            demand.self|=object.self;
            if(use.surface)demand.priority=std::max(demand.priority,priority);
            // A magnified image (repeat below 1) covers more of the screen. Repeats above 1 keep their
            // earlier allowance rather than lowering the request.
            if(std::isfinite(use.repeat) && use.repeat>0)
                demand.dimension=std::max(demand.dimension,unsigned(std::clamp(dimension*std::clamp(use.repeat<1 ? 1/use.repeat : use.repeat,1.f,64.f),0.f,2048.f)));
        }
    }
    for(std::size_t i=0;i<input.textures.size();++i) {
        if(stop.stop_requested())return {};
        const auto& source=input.textures[i];auto& demand=output.textures[i];
        demand.sampling=source.sampling;
        demand.requested=source.requested;
        demand.revision=source.revision;
        unsigned rounded=input.adaptive && !source.sculpt ? 128 : 2048;
        while(rounded<demand.dimension && rounded<2048)rounded*=2;
        if(!source.sculpt)rounded=std::min(rounded,std::max(128u,input.detail_cap));
        demand.dimension=std::max(rounded,source.minimum);
        // The player's own textures are always full resolution, whatever their
        // repeat; a smaller request here would fight the scene's 2048 request.
        if(demand.self)demand.dimension=2048;
        demand.request=source.request;
        if(source.sculpt)demand.priority=std::max(demand.priority,100);
        // A texture that is not enabled waits for room it has not been given: it may ask for less, not more.
        if((source.enabled || (source.request && demand.dimension<source.requested)) && input.client &&
           (!source.request || demand.dimension!=source.requested)) {
            const TextureDemand wanted{demand.priority,demand.dimension,source.sampling};
            demand.request=source.bake ? input.client.request_baked_texture(source.avatar,source.id,*source.bake,wanted) : input.client.request_texture(source.id,wanted);
            demand.requested=demand.dimension;
        }
        demand.request.set_priority(demand.priority);
    }
    return output;
}
void SceneStreaming::run(std::stop_token stop) {
    while(!stop.stop_requested()) {
        std::optional<Input> input;std::vector<std::shared_ptr<Dependency>> dependencies;std::uint64_t generation;
        {
            std::vector<Output> retired; // let go after the lock, before the next scan
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock,stop,std::chrono::milliseconds(50),[&]{return pending_.has_value() || !retired_.empty();});
            if(stop.stop_requested())break;
            retired.swap(retired_);
            generation=generation_;input=std::move(pending_);pending_.reset();
            std::erase_if(dependencies_,[](const auto& item){return item.expired();});
            for(const auto& item:dependencies_)if(auto owned=item.lock())dependencies.push_back(std::move(owned));
        }
        // Allocation/codec failures remain retryable on a later input; never terminate the process.
        try {
            for(const auto& dependency:dependencies) {if(stop.stop_requested())break;dependency->poll();}
            if(input) {
                auto output=evaluate(std::move(*input),stop);
                std::lock_guard lock(mutex_);if(generation==generation_ && !stop.stop_requested())completed_=std::move(output);
            }
        } catch(const std::exception&) {}
    }
}
}
