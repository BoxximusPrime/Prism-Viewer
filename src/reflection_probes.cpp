#include "finite.h"
#include "runtime_paths.h"
#include "reflection_probes.h"
#include "view_distance.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace prism {
namespace {
using namespace DirectX;
void check(bool ok,const char* reason) {if (!ok) throw std::runtime_error(reason);}
std::vector<char> shader(const char* path) {
    std::ifstream file(path,std::ios::binary); check(bool(file),"Reflection probe shader missing");
    return {std::istreambuf_iterator<char>(file),{}};
}
float distance(const XMFLOAT3& a,const XMFLOAT3& b) {return XMVectorGetX(XMVector3Length(XMLoadFloat3(&a)-XMLoadFloat3(&b)));}
float radius(const SceneProbe& p) {return p.flags&1 ? XMVectorGetX(XMVector3Length(XMLoadFloat3(&p.scale)))*.5f : p.scale.x*.5f;}
float influence_distance(const SceneProbe& p,const XMFLOAT3& point) {
    if (!(p.flags&1)) return std::max(0.f,distance(p.position,point)-radius(p));
    const auto local=XMVector3Rotate(XMLoadFloat3(&point)-XMLoadFloat3(&p.position),XMQuaternionConjugate(XMLoadFloat4(&p.rotation)));
    const auto outside=XMVectorMax(XMVectorAbs(local)-XMLoadFloat3(&p.scale)*.5f,XMVectorZero());
    return XMVectorGetX(XMVector3Length(outside));
}
bool valid(const SceneProbe& p) {
    for (float v:{p.position.x,p.position.y,p.position.z}) if (!is_finite(v) || std::abs(v)>65536) return false;
    for (float v:{p.scale.x,p.scale.y,p.scale.z}) if (!is_finite(v) || v<.001f || v>4096) return false;
    const float norm=XMVectorGetX(XMVector4LengthSq(XMLoadFloat4(&p.rotation)));
    return is_finite(norm) && std::abs(norm-1)<.01f && is_finite(p.ambiance) && p.ambiance>=0 && p.ambiance<=100 &&
        is_finite(p.near_clip) && p.near_clip>=0 && p.near_clip<=1024;
}
bool same(const SceneProbe& a,const SceneProbe& b) {
    return a.id==b.id && a.lifetime==b.lifetime && a.flags==b.flags && a.ambiance==b.ambiance && a.near_clip==b.near_clip &&
        XMVector4Equal(XMLoadFloat4(&a.rotation),XMLoadFloat4(&b.rotation)) &&
        XMVector3Equal(XMLoadFloat3(&a.position),XMLoadFloat3(&b.position)) && XMVector3Equal(XMLoadFloat3(&a.scale),XMLoadFloat3(&b.scale));
}
struct FilterConstants {
    XMUINT4 info; XMFLOAT4 values,horizon,zenith,ground;
    // A Second Life sky's own values (probe_filter.hlsl, scene.hlsl's Lighting); zero for the gradient sky.
    XMFLOAT4 sun_direction,atmosphere_flags,atmosphere_light,atmosphere_sunlit,atmosphere_blue_density,
        atmosphere_blue_horizon,atmosphere_haze,atmosphere_glow,atmosphere_ambient;
    XMFLOAT4 physical_sun,physical_moon,physical_sun_source,physical_moon_source,physical_rayleigh; // the physical sky (physical_sky.hlsli)
};
}
ReflectionProbes::ReflectionProbes(nvrhi::IDevice* device):device_(device) {
    auto desc=nvrhi::TextureDesc().setWidth(1).setHeight(1).setArraySize(6).setDimension(nvrhi::TextureDimension::TextureCubeArray)
        .setFormat(nvrhi::Format::RGBA16_FLOAT).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
    radiance_=device_->createTexture(desc.setDebugName("empty probe radiance"));
    irradiance_=device_->createTexture(desc.setDebugName("empty probe irradiance"));
    check(radiance_ && irradiance_,"Probe fallback allocation failed");
}
void ReflectionProbes::allocate() {
    if (staging_) return;
    auto desc=nvrhi::TextureDesc().setWidth(probe_resolution).setHeight(probe_resolution).setArraySize(max_reflection_probes*6)
        .setDimension(nvrhi::TextureDimension::TextureCubeArray).setFormat(nvrhi::Format::RGBA16_FLOAT).setIsUAV(true)
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
    radiance_=device_->createTexture(desc.setMipLevels(probe_mips).setDebugName("probe radiance"));
    irradiance_=device_->createTexture(desc.setWidth(16).setHeight(16).setMipLevels(1).setDebugName("probe irradiance"));
    staging_=device_->createTexture(nvrhi::TextureDesc().setWidth(probe_resolution).setHeight(probe_resolution).setArraySize(6)
        .setDimension(nvrhi::TextureDimension::TextureCube).setFormat(nvrhi::Format::RGBA16_FLOAT).setIsRenderTarget(true)
        .setMipLevels(probe_mips).setIsUAV(true)
        .setDebugName("probe capture").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    depth_=device_->createTexture(nvrhi::TextureDesc().setWidth(probe_resolution).setHeight(probe_resolution).setFormat(nvrhi::Format::D32S8)
        .setIsRenderTarget(true).setDebugName("probe depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
    check(radiance_ && irradiance_ && staging_ && depth_,"Probe texture allocation failed");
    for (unsigned i=0;i<6;++i) {
        faces_[i]=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(staging_,{0,1,i,1}).setDepthAttachment(depth_));
        check(bool(faces_[i]),"Probe framebuffer creation failed");
    }
    constants_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(FilterConstants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(64).setDebugName("probe filter parameters"));
    sampler_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
    filter_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    sky_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2)).addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    const auto cs=shader(PRISM_PROBE_CS_PATH),vs=shader(PRISM_PROBE_VS_PATH),ps=shader(PRISM_PROBE_PS_PATH);
    auto compute=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),cs.data(),cs.size());
    auto vertex=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),vs.data(),vs.size());
    auto pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),ps.data(),ps.size());
    check(constants_ && sampler_ && filter_layout_ && sky_layout_ && compute && vertex && pixel,"Probe shaders creation failed");
    filter_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(compute).addBindingLayout(filter_layout_));
    nvrhi::RenderState state; state.rasterState.setCullNone(); state.depthStencilState.disableDepthTest().disableDepthWrite();
    sky_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(pixel)
        .setRenderState(state).addBindingLayout(sky_layout_),faces_[0]->getFramebufferInfo());
    // On its own (no Renderer, as in the filter test) the sky pass still needs something bound where the
    // physical sky's tables go; it reads them only under a physical sky.
    if (!physical_view_) physical_view_=device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setArraySize(1)
        .setDimension(nvrhi::TextureDimension::Texture2DArray).setFormat(nvrhi::Format::RGBA16_FLOAT)
        .setDebugName("empty physical sky view").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    if (!physical_summary_) physical_summary_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(8*sizeof(XMFLOAT4)).setStructStride(sizeof(XMFLOAT4))
        .setDebugName("empty physical sky summary").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(physical_view_ && physical_summary_,"Probe sky needs the physical sky's tables");
    sky_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,constants_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(1,physical_view_)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,physical_summary_))
        .addItem(nvrhi::BindingSetItem::Sampler(0,sampler_)),sky_layout_);
    for(unsigned mip=1;mip<probe_mips;++mip) {
        downsample_bindings_[mip-1]=device_->createBindingSet(nvrhi::BindingSetDesc()
            .addItem(nvrhi::BindingSetItem::ConstantBuffer(0,constants_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,staging_,nvrhi::Format::UNKNOWN,{mip-1,1,0,6}))
            .addItem(nvrhi::BindingSetItem::Sampler(0,sampler_))
            .addItem(nvrhi::BindingSetItem::Texture_UAV(0,staging_,nvrhi::Format::UNKNOWN,{mip,1,0,6},nvrhi::TextureDimension::Texture2DArray)),filter_layout_);
        check(bool(downsample_bindings_[mip-1]),"Probe downsampling binding failed");
    }
    for (unsigned mip=0;mip<=probe_mips;++mip) {
        const bool diffuse=mip==probe_mips;
        auto* output=diffuse ? irradiance_.Get() : radiance_.Get();
        filter_bindings_[mip]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,constants_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,staging_)).addItem(nvrhi::BindingSetItem::Sampler(0,sampler_))
            .addItem(nvrhi::BindingSetItem::Texture_UAV(0,output,nvrhi::Format::UNKNOWN,{diffuse ? 0 : mip,1,0,max_reflection_probes*6},nvrhi::TextureDimension::Texture2DArray)),filter_layout_);
        check(bool(filter_bindings_[mip]),"Probe filtering binding failed");
    }
    check(filter_ && sky_ && sky_binding_,"Probe pipelines creation failed");
}
std::optional<ReflectionProbes::Capture> ReflectionProbes::begin(std::span<const SceneProbe> input,const XMFLOAT3& camera,
                                                               std::uint64_t epoch,bool automatic,double seconds,std::optional<std::uint64_t> revision,float draw_distance,float dynamic_interval) {
    now_=is_finite(seconds) ? seconds : 0;
    draw_distance=bounded_draw_distance(draw_distance);
    if (epoch_!=epoch || draw_distance_!=draw_distance) {slots_={}; capture_.reset(); epoch_=epoch;draw_distance_=draw_distance;}
    std::vector<SceneProbe> wanted;
    for (const auto& probe:input) if (probe.id && valid(probe) && distance(probe.position,camera)-radius(probe)<draw_distance) wanted.push_back(probe);
    std::sort(wanted.begin(),wanted.end(),[&](const auto& a,const auto& b) {
        const auto da=influence_distance(a,camera),db=influence_distance(b,camera);
        if (da!=db) return da<db;
        const auto ca=distance(a.position,camera),cb=distance(b.position,camera);
        return ca==cb ? a.id<b.id : ca<cb;
    });
    if (wanted.size()>max_reflection_probes-unsigned(automatic)) wanted.resize(max_reflection_probes-unsigned(automatic));
    if (automatic) {
        SceneProbe fallback; fallback.scale={256,256,256}; fallback.position=camera;
        // shortcut: one camera-local automatic probe; replace with spatial placement when room coverage needs it.
        // It follows the camera in steps of 8 m. Once it holds a capture it keeps showing that one until
        // the capture at the new place is done (Slot::moved): clearing it first left everything it lights,
        // water above all, with the sky alone for the dozen or more frames a capture takes, every 8 m.
        for (unsigned i=0;i<slots_.size();++i) if (auto& slot=slots_[i]; slot.probe && !slot.probe->id) {
            const bool capturing=capture_ && capture_->slot==i,far=distance(slot.probe->position,camera)>=8;
            if (!capturing) {if (far && slot.ready) slot.moved=fallback; else slot.moved.reset();}
            if (capturing || slot.ready || !far) fallback=*slot.probe;
        }
        wanted.push_back(fallback);
    }
    for (unsigned i=0;i<slots_.size();++i) if (slots_[i].probe) {
        const auto next=std::find_if(wanted.begin(),wanted.end(),[&](const auto& p){return p.id==slots_[i].probe->id;});
        if (next==wanted.end() || !same(*slots_[i].probe,*next)) {slots_[i]={}; if (capture_ && capture_->slot==i) capture_.reset();}
    }
    for (const auto& probe:wanted) {
        if (std::any_of(slots_.begin(),slots_.end(),[&](const auto& s){return s.probe && s.probe->id==probe.id;})) continue;
        auto empty=std::find_if(slots_.begin(),slots_.end(),[](const auto& s){return !s.probe;});
        if (empty!=slots_.end()) empty->probe=probe;
    }
    if (!wanted.empty()) allocate();
    if (!capture_) {
        // The probes that hold avatars (flags&2) are drawn again one at a time, a capture beginning no sooner than
        // dynamic_interval after the last such one began. An interval for each of them did nothing where several
        // are in reach: six of sixteen at a busy place were captured back to back, a face on every frame, at 0.1 s
        // and at 0.5 s alike. Among them the one the camera is in comes round soonest: its age counts in full,
        // another's less with its distance.
        const double interval=std::clamp(double(dynamic_interval),.05,10.);
        const bool dynamic_wait=now_>=dynamic_started_ && now_-dynamic_started_<interval;
        unsigned best=max_reflection_probes; double priority=-1e30;
        for (unsigned i=0;i<slots_.size();++i) if (slots_[i].probe) {
            const auto& slot=slots_[i]; const double age=now_-slot.updated; const bool dynamic=slot.probe->flags&2;
            if (!slot.moved && slot.ready) {
                if (!dynamic && revision && slot.revision==revision) continue;
                if (dynamic ? dynamic_wait : age>=0 && age<1.0) continue;
            }
            const double nearness=dynamic ? 1/(1+std::max(0.,double(influence_distance(*slot.probe,camera)))/16) : 1;
            const double score=(!slot.ready ? 1e10 : slot.moved ? 1e9 : std::max(0.,age)*nearness)+(slot.probe->id ? 1 : 0);
            if (score>priority) {best=i; priority=score;}
        }
        if (best<slots_.size()) {
            if (const auto& slot=slots_[best]; slot.ready && !slot.moved && (slot.probe->flags&2)) dynamic_started_=now_;
            capture_=Capture{slots_[best].moved ? *slots_[best].moved : *slots_[best].probe,best,0,revision};
        }
    }
    return capture_;
}
unsigned ReflectionProbes::constants(std::span<GpuProbe> output,float sky_ambiance,bool capturing) const {
    unsigned count=0;
    for (unsigned i=0;i<slots_.size() && count<output.size();++i)
        if (slots_[i].probe && (slots_[i].ready || (capturing && capture_ && capture_->radiance && capture_->slot==i))) {
        const auto& p=*slots_[i].probe; auto& gpu=output[count++];
        gpu.position_radius={p.position.x,p.position.y,p.position.z,radius(p)};
        const auto rotation=XMMatrixRotationQuaternion(XMLoadFloat4(&p.rotation));
        XMStoreFloat4(&gpu.axis_x,rotation.r[0]); gpu.axis_x.w=p.scale.x*.5f;
        XMStoreFloat4(&gpu.axis_y,rotation.r[1]); gpu.axis_y.w=p.scale.y*.5f;
        XMStoreFloat4(&gpu.axis_z,rotation.r[2]); gpu.axis_z.w=p.scale.z*.5f;
        // As Second Life's: the larger of the sky's probe ambiance and the probe's own, which an automatic probe
        // has none of (llreflectionmapmanager.cpp, refParams). With 0 the capture's irradiance went unused, and
        // under a PBR-era sky everything took the fallback's gradient of the sky as shown times the ambiance.
        gpu.params={float(i),std::max(p.id ? p.ambiance : 0.f,std::isfinite(sky_ambiance) ? std::max(sky_ambiance,0.f) : 0.f),float(p.id ? (p.flags&1 ? 2 : 1) : 0),0};
    }
    return count;
}
unsigned ReflectionProbes::ready_count() const {return unsigned(std::count_if(slots_.begin(),slots_.end(),[](const auto& s){return s.probe && s.ready;}));}
XMFLOAT3 ReflectionProbes::direction(unsigned face) {
    const XMFLOAT3 directions[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}; return directions[face];
}
XMMATRIX ReflectionProbes::view(const Capture& capture) {
    const auto dir=direction(capture.face); const XMFLOAT3 up=capture.face==2 ? XMFLOAT3{0,0,-1} : capture.face==3 ? XMFLOAT3{0,0,1} : XMFLOAT3{0,1,0};
    return XMMatrixLookToLH(XMLoadFloat3(&capture.probe.position),XMLoadFloat3(&dir),XMLoadFloat3(&up));
}
void ReflectionProbes::sky(nvrhi::ICommandList* commands,const Capture& capture,const lighting::Environment& env,std::span<const XMFLOAT4,5> physical) {
    FilterConstants constants{{capture.face,probe_resolution,0,0},{},
        {env.horizon.x,env.horizon.y,env.horizon.z,0},{env.zenith.x,env.zenith.y,env.zenith.z,0},{env.ground.x,env.ground.y,env.ground.z,0}};
    if (const auto& a=env.atmosphere; a.enabled) {
        // As Second Life captures probes: the irradiance pass sees the sky with no ambient light and with
        // blue_horizon and blue_density turned grey, so the sky does not tint the world blue
        // (doc/environment-settings.md, section 16.5).
        // Their HSL lightness, (max + min) / 2, as Second Life's draw_color greys them (llsettingsvo.cpp, max_vec).
        const auto grey=[&](XMFLOAT3 c) {const float v=(std::max(std::max(c.x,c.y),c.z)+std::min(std::min(c.x,c.y),c.z))/2; return capture.radiance ? c : XMFLOAT3{v,v,v};};
        const auto horizon=grey(a.blue_horizon),density=grey(a.blue_density);
        const XMFLOAT3 ambient=capture.radiance ? a.ambient : XMFLOAT3{};
        constants.sun_direction={env.sun_direction.x,env.sun_direction.y,env.sun_direction.z,0};
        constants.atmosphere_flags={1,a.classic ? 1.f : 0.f,a.hdr_scale,a.probe_ambiance};
        constants.atmosphere_light={a.light_color.x,a.light_color.y,a.light_color.z,a.glow_factor};
        constants.atmosphere_sunlit={a.sunlit.x,a.sunlit.y,a.sunlit.z,a.sun_up ? 1.f : 0.f};
        constants.atmosphere_blue_density={density.x,density.y,density.z,a.max_y};
        constants.atmosphere_blue_horizon={horizon.x,horizon.y,horizon.z,a.haze_density};
        constants.atmosphere_haze={a.haze_horizon,a.density_multiplier,a.distance_multiplier,a.cloud_shadow};
        constants.atmosphere_glow={a.glow_size,a.glow_focus,a.physical ? 1.f : 0.f,0};
        constants.atmosphere_ambient={ambient.x,ambient.y,ambient.z,0};
        if (a.physical) {
            // The physical sky is drawn from its tables for the radiance pass; the irradiance pass draws Second
            // Life's own sky (probe_filter.hlsl).
            constants.physical_sun=physical[0];constants.physical_moon=physical[1];
            constants.physical_sun_source=physical[2];constants.physical_moon_source=physical[3];constants.physical_rayleigh=physical[4];
            constants.values.w=capture.radiance ? 0.f : 1.f;
            constants.values.y=env.twilight_sun;constants.values.z=env.twilight_moon;
            constants.horizon={env.twilight_light.x,env.twilight_light.y,env.twilight_light.z,0};
        }
    }
    commands->writeBuffer(constants_,&constants,sizeof(constants));
    commands->clearDepthStencilTexture(depth_,nvrhi::AllSubresources,true,1,false,0);
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(sky_).setFramebuffer(faces_[capture.face])
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(probe_resolution),float(probe_resolution))))
        .addBindingSet(sky_binding_));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}
void ReflectionProbes::finish_face(nvrhi::ICommandList* commands,const Capture& capture) {
    if (capture.face!=5) {++capture_->face; return;}
    for(unsigned mip=1;mip<probe_mips;++mip) {
        const unsigned size=probe_resolution>>mip;
        FilterConstants constants{{0,size,0,2},{}};
        commands->writeBuffer(constants_,&constants,sizeof(constants));
        commands->setComputeState(nvrhi::ComputeState().setPipeline(filter_).addBindingSet(downsample_bindings_[mip-1]));
        commands->dispatch((size+7)/8,(size+7)/8,6);
    }
    // The first pass gives the irradiance, the second the radiance mips.
    const unsigned first=capture.radiance ? 0 : probe_mips,last=capture.radiance ? probe_mips-1 : probe_mips;
    for (unsigned mip=first;mip<=last;++mip) {
        const bool diffuse=mip==probe_mips; const unsigned size=diffuse ? 16 : probe_resolution>>mip;
        FilterConstants constants{{0,size,capture.slot,unsigned(diffuse)},{float(mip)/float(probe_mips-1),0,0,0}};
        commands->writeBuffer(constants_,&constants,sizeof(constants));
        commands->setComputeState(nvrhi::ComputeState().setPipeline(filter_).addBindingSet(filter_bindings_[mip]));
        commands->dispatch((size+7)/8,(size+7)/8,6);
    }
    if (!capture.radiance) {capture_->radiance=true; capture_->face=0; return;}
    auto& slot=slots_[capture.slot];
    slot.probe=capture.probe; slot.moved.reset(); slot.ready=true; slot.updated=now_; slot.revision=capture.revision;
    ++completed_captures_; capture_.reset();
}
}
