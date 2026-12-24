#include "finite.h"
#include "runtime_paths.h"
#include "renderer.h"
#include "graphics_settings.h"
#include "water.h"
#include "renderer_impostors.h"
#include <DirectXPackedVector.h>
#include <utility>
#include "gpu_buffer_upload.h"
#include <psapi.h>
#include "view_distance.h"
#include "texture_budget.h"
#include "indirect_abi.h"
#include "retained_table.h"
#include "gpu_visibility.h"
#include "gpu_skin_palette.h"
#include "projector_shadows.h"
#include "hair_depth.h"
#include "shader_reload.h"
#include "avatar.h"
#include "fork_join.h"
#include "ui.h"
#include "feature_costs.h"
#include "frame_generation.h"
#include "dlss.h"
#include "streamline.h"
#include <nvrhi/validation.h>
#include <directx/d3d12sdklayers.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <intrin.h>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <unordered_set>

namespace prism {
namespace {
// Texture mip bias while temporal antialiasing is on (see texture_sampler_taa_).
constexpr float taa_mip_bias=-.75f;
// shaders/tonemap.hlsl, cbuffer Tone.
struct ToneConstants {float sharpness,checker,brightness,contrast,gamma,saturation,sepia;unsigned graded;float sky_gamma,hdr_peak,aberration,vignette,frame_x,frame_y,highlights,shadows;std::array<float,3> balance;float grain;unsigned seed;};
static_assert(sizeof(ToneConstants)==84);
// Hands a container of resource references to the background releaser and leaves it empty. The
// last reference to a buffer or texture destroys it, which takes hundreds of microseconds, and a
// frame slot is often the last holder of something the scene let go of several frames ago.
template<class T> void release_later(DeferredRelease& releaser,T& references) {
    if(!references.empty())releaser.release(std::move(references));
    references.clear();
}
using namespace DirectX;
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
constexpr std::uint64_t index_page_size = 4ull * 1024 * 1024;
constexpr std::uint64_t index_page_copy_budget = 1ull * 1024 * 1024;

void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
// View format for a sampled scene texture: typeless RGBA8, BC1 or BC7 storage viewed as
// sRGB for color slots and linear for data slots; float targets keep their format.
nvrhi::Format sampled_format(const nvrhi::ITexture* texture,bool color) {
    const auto format=texture->getDesc().format;
    if (format==nvrhi::Format::RGBA16_FLOAT) return format;
    if (format==nvrhi::Format::BC7_UNORM) return color ? nvrhi::Format::BC7_UNORM_SRGB : nvrhi::Format::BC7_UNORM;
    if (format==nvrhi::Format::BC1_UNORM) return color ? nvrhi::Format::BC1_UNORM_SRGB : nvrhi::Format::BC1_UNORM;
    return color ? nvrhi::Format::SRGBA8_UNORM : nvrhi::Format::RGBA8_UNORM;
}
double milliseconds(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b-a).count(); }

void draw_indexed_pages(nvrhi::ICommandList* commands,ID3D12CommandSignature* signature,
                        const nvrhi::GraphicsState& state,std::uint32_t first,std::uint32_t count,bool changes_index,std::uint32_t count_offset=0)
{
    const auto offset=std::uint64_t(first)*sizeof(indirect::PageArguments)+(changes_index ? 0 : offsetof(indirect::PageArguments,index_count));
    check(state.indirectParams && offset+std::uint64_t(count)*sizeof(indirect::PageArguments)<=state.indirectParams->getDesc().byteSize,
          "cross-page indirect arguments exceed buffer");
    commands->setGraphicsState(state); // Tracks argument transitions and retains all ordinary bindings.
    auto* backend=static_cast<nvrhi::d3d12::ICommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::Nvrhi_D3D12_CommandList));
    auto* native=static_cast<ID3D12GraphicsCommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::D3D12_GraphicsCommandList));
    auto* arguments=static_cast<ID3D12Resource*>(state.indirectParams->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
    check(backend && native && arguments && signature,"cross-page indirect native objects unavailable");
    backend->updateGraphicsVolatileBuffers();
    ID3D12Resource* counter=nullptr;
    if(state.indirectCountBuffer) {
        check(std::uint64_t(count_offset)+4<=state.indirectCountBuffer->getDesc().byteSize,"indirect count exceeds buffer");
        counter=static_cast<ID3D12Resource*>(state.indirectCountBuffer->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
        check(counter!=nullptr,"GPU draw counter unavailable");
    }
    native->ExecuteIndirect(signature,count,arguments,offset,counter,count_offset);
    // ExecuteIndirect resets its IBV. Invalidate NVRHI's cached state before any fallback or later pass.
    if(changes_index)commands->clearState();
}

std::vector<char> read_binary(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "cannot open compiled scene shader");
    std::vector<char> bytes(std::istreambuf_iterator<char>{input}, {});
    check(!bytes.empty(), "compiled scene shader is empty");
    return bytes;
}

bool same_face_material(const FaceMaterial& a,const FaceMaterial& b) {
    return &a==&b || (a.texture==b.texture &&
        !std::memcmp(&a.color,&b.color,sizeof(a.color)) && !std::memcmp(&a.scale,&b.scale,sizeof(a.scale)) &&
        !std::memcmp(&a.offset,&b.offset,sizeof(a.offset)) && a.rotation==b.rotation && a.alpha_cutoff==b.alpha_cutoff &&
        a.fullbright==b.fullbright && a.alpha_blend==b.alpha_blend && a.alpha_mask==b.alpha_mask && a.hidden==b.hidden && a.invisible==b.invisible &&
        (a.surface==b.surface || (a.surface && b.surface && *a.surface==*b.surface)) &&
        (a.terrain==b.terrain || (a.terrain && b.terrain && *a.terrain==*b.terrain))) && a.impostor==b.impostor && a.animation==b.animation;
}

struct NormalRow { XMFLOAT3 value; std::uint32_t extra=0; };
struct Constants { XMFLOAT4X4 wvp; NormalRow normal[3]; XMFLOAT4 tint; };
static_assert(sizeof(Constants)==128 && offsetof(Constants,tint)==112);
// Every rigged part of every avatar has its own palette: 87 avatars drawn in full used 760,000 a frame.
constexpr std::size_t max_frame_skin_matrices=4*1024*1024;
using MaterialConstants=indirect::Material;
// Distinct region grounds one frame can draw with PBR terrain; TERRAIN_SETS in terrain_pbr.hlsli.
constexpr unsigned terrain_set_count=16;
struct GpuLight {
    XMFLOAT4 position_radius, color_falloff, origin_near, right_aspect, up_tangent, forward_far, projector;
};
struct LightingConstants {
    XMUINT4 flags;
    XMFLOAT4 sun_direction, sun_color, horizon, zenith, ground;
    GpuLight lights[lighting::max_lights];
    GpuProbe probes[max_reflection_probes];
    XMFLOAT4 grid_origin;
    XMFLOAT4 water_clip; // height, main transparent side; zero disables clipping
    // Where the main view's opaque faces find themselves in the last frame's ambient occlusion:
    // that frame's eye-relative clip transform, and this frame's eye relative to that one (w: strength, zero when there is none to read).
    XMFLOAT4X4 ambient_occlusion_clip;
    XMFLOAT4 ambient_occlusion_eye;
    XMFLOAT4 contact_shadows; // x: 1 when that frame's contact shadows can be read the same way
    XMFLOAT4 skin_scatter; // xyz: metres red, green and blue light travel inside skin; w: 1 when skin is shaded as skin
    XMFLOAT4 skin_amount; // strength of the diffusion pass, of light through thin parts, metres from the eye where both have faded out; w: 1 while blended faces read the diffusion's change
    // A Second Life sky's own values (scene.hlsl's atmosphere); all zero for the plain gradient sky.
    XMFLOAT4 atmosphere_flags;        // x: on, y: classic sky, z: sky_hdr_scale, w: probe ambiance
    XMFLOAT4 atmosphere_light;        // rgb: the light's colour as stored, w: glow factor
    XMFLOAT4 atmosphere_sunlit;       // rgb: the light as surfaces get it, before conversion to linear; w: 1 when it is the sun
    XMFLOAT4 atmosphere_blue_density; // rgb: blue_density, w: max_y
    XMFLOAT4 atmosphere_blue_horizon; // rgb: blue_horizon, w: haze_density
    XMFLOAT4 atmosphere_haze;         // haze_horizon, density_multiplier, distance_multiplier, cloud_shadow
    XMFLOAT4 atmosphere_glow;         // glow size, glow focus
    XMFLOAT4 atmosphere_ambient;      // rgb: ambient as stored
    // Volumetric fog: the eye-relative clip transform the volume was built with; x: 1 when it is on,
    // y: how much of the haze's sunlight shadows take away, z: metres it reaches, w: slices.
    XMFLOAT4X4 fog_clip;
    XMFLOAT4 fog_flags;
    // The physical sky (physical_sky.hlsli): toward the sun and the haze's g; toward the moon and the camera's
    // distance from the planet's centre; each body as a source, the sun's w the fixed gain in absolute mode.
    XMFLOAT4 physical_sun,physical_moon,physical_sun_source,physical_moon_source;
    XMFLOAT4 physical_rayleigh; // the tables' Rayleigh extinction per metre at sea level; w: the haze's
    // The water (scene.hlsl water_*): height, caustics' strength, absorption per unit of clarity's inverse,
    // 1 when there is water; metres' inverse of the caustics' tile, the god rays' strength, the draw distance,
    // and underwater clarity's inverse.
    XMFLOAT4 water_light,water_caustic;
    // Light found on screen in the last frame (shaders/screen_space.hlsl), read as the ambient occlusion is:
    // that frame's eye-relative clip transform; this frame's eye relative to that one, w the bounced light's
    // strength (zero: none to read); the reflections' strength (zero: none), the roughness they have faded out
    // by, and levels of blur per unit of roughness.
    XMFLOAT4X4 screen_clip;
    XMFLOAT4 screen_eye,screen_reflect;
    XMFLOAT4 debug_view; // x: 1 when blended faces are drawn red (Build > Show Transparent), y: seconds, wrapping hourly, z: 1 when skin is tinted (SkinSettings::show), w: hair (HairSettings::show)
    XMFLOAT4 rez_effect; // the rez effect (RezSettings): style, seconds an arrival takes, strength of its light
    // The water's own colour and absorption per metre at clarity 1 (WaterLook), w of the first 1. Last, so that a viewer
    // running older code under newer shaders leaves w zero, which shows Prism's own water.
    XMFLOAT4 water_tint,water_absorb;
    // The sky as the probes' irradiance pass sees it (lighting::Environment::irradiance_sky).
    XMFLOAT4 irradiance_sky[3];
    // Hair (HairSettings; scene.hlsl, hair_*). Last, so that older code under newer shaders leaves it zero, which is off.
    // hair_shading: 1 when hair is shaded as hair, metres from the eye where it has faded out, the highlights' strength
    // and their spread; hair_light: light through hair from behind, metres light travels into hair, how much each
    // strand's highlight follows the texture, how much of its hue the highlight off its surface takes; hair_more: the
    // strands' highlight of their surroundings, how far light on hair follows the round of the head, how much colour
    // light takes on through it, how much of a light's diffuse light on hair is dual scattering.
    XMFLOAT4 hair_shading,hair_light,hair_more;
    // Styled hair (HairSettings::styled), after those for the same reason. hair_style: 1 when on, how far each strand
    // shifts the highlights, strands across the base map; hair_rim: the rim's strength, the power its falloff away
    // from the light takes, the power of the hair's colour it takes, and the surroundings' light through hair less 1:
    // the shader had that light before this code set it, and zero from a build that does not is its default.
    XMFLOAT4 hair_style,hair_rim;
    // The clouds in reflections (prepare_cloud_panorama), after those for the same reason.
    XMFLOAT4 cloud_reflection,cloud_drift;
};
struct LightGridConstants {
    XMFLOAT4 origin,spheres[lighting::max_lights];
    XMUINT4 count;
};
static_assert(sizeof(LightingConstants)<=65536);
static_assert(sizeof(Constants) <= nvrhi::c_MaxPushConstantSize);

}

struct Renderer::PreparationState {
    struct PreparedInstance {
        XMFLOAT4X4 world{},probe_wvp{};
        Constants constants{};
        XMFLOAT4 sphere{};
        OcclusionBuffer::Bounds screen;
        bool valid=false,main_visible=false,probe_visible=false,hud_visible=false;
        // The skin's bounds and section centers are finite; this object's section centers go to the GPU.
        bool skin_finite=true,centers=false;
        int impostor_capture=-1;
        unsigned shadow_mask=0,center_base=0;
    };
    struct Draw { const Instance* instance; const GpuMesh* mesh; const MeshSection* section; const FaceMaterial* material; float depth; std::uint32_t palette,morph,object,shadow=UINT32_MAX,record=UINT32_MAX; };
    struct ShadowDraw {Draw draw;unsigned kind,mask;std::uint32_t record=UINT32_MAX;};
    // One indexed range of a retained object in a projector tile, by tile and caster kind.
    struct ProjectorRange {IndexPage* page;std::uint32_t first,count,record;};
    // By range of the pooled pass over the instances that fills them, then by tile and caster kind.
    // Hair depth tiles (hair_depth.h) follow the projectors' as tiles of their own.
    std::array<std::array<std::array<std::vector<ProjectorRange>,4>,projector_shadows::max_slots+hair_depth::max_tiles>,8> projector_ranges;
    std::vector<ProjectorRange> projector_merged;
    // A frame's shadow lists and visible lights, kept from one frame to the next. Declared in the
    // draw they were grown from nothing every frame, over a megabyte of it in a crowd, and the
    // process heap they came from is shared with every thread that is loading something: sampled in
    // a club (2026-11-14) the render thread spent 15% of its time growing the argument list alone
    // and a third of it in the heap, much of that waiting for the heap's lock.
    struct ShadowRange {unsigned draw,first,count;};
    struct ShadowOperation {unsigned range,first,count;IndexPage* page;unsigned kind;bool multiple_pages=false;};
    // The sun's maps, then one view per projector tile, then one per hair depth tile.
    static constexpr unsigned shadow_views=shadows::map_count+projector_shadows::max_slots+hair_depth::max_tiles;
    std::vector<hair_depth::Head> hair_heads;
    std::array<std::vector<ShadowRange>,shadow_views> shadow_ranges;
    std::array<std::vector<ShadowOperation>,shadow_views> shadow_operations;
    std::vector<nvrhi::DrawIndexedIndirectArguments> shadow_arguments;
    std::vector<indirect::PageArguments> shadow_page_arguments;
    std::vector<SceneLight> visible_lights;
    struct Transform {
        std::array<float,12> key{};
        XMFLOAT4X4 world{},normal{};
        bool valid=false,moved=false; // moved: made anew this frame
    };
    struct Surface {
        std::weak_ptr<const material::BoundSurface> owner;
        material::BoundSurface source;
        MaterialConstants value{};
        std::uint64_t seen=0,revision=0,packed_revision=0;
        unsigned ready=0;
    };
    // Up to four on small machines as before; a third of the logical cores, up to eight, on
    // larger ones, leaving room for the pose workers that now run beside the draw.
    static constexpr unsigned max_workers=8;
    std::unique_ptr<ForkJoin> workers;
    std::unique_ptr<avatar::Pool> legacy_workers;
    // Where each pooled pass over the instances divides them into ranges. An avatar's attachments
    // lie together in the list and cost several times what a prim does (their poses were written by
    // other threads this frame), so equal ranges left one worker with most of a pass: sampled in a
    // crowd, one range took 1.1 ms of a 1.6 ms pass while the others had finished. Each pass moves
    // its boundaries toward equal time from what its ranges took the last time it ran.
    struct Partition {
        std::array<std::size_t,max_workers+1> bounds{};
        std::array<double,max_workers> ms{};
        std::size_t count=0;unsigned ranges=0;
    };
    enum Site : unsigned {site_changes,site_instances,site_project,site_occlusion,site_constants,site_fit,site_objects,site_projectors,site_admit,site_gather,site_count};
    std::array<Partition,site_count> partitions;
    Partition& divide(unsigned site,std::size_t count,unsigned ranges,bool balanced) {
        auto& p=partitions[site];
        if(!balanced || p.ranges!=ranges || !p.count)for(unsigned i=0;i<=ranges;++i)p.bounds[i]=count*i/ranges;
        else if(p.count!=count)for(unsigned i=0;i<=ranges;++i)p.bounds[i]=p.bounds[i]*count/p.count;
        p.bounds[0]=0;p.bounds[ranges]=count;p.count=count;p.ranges=ranges;p.ms.fill(0);
        return p;
    }
    // Each boundary goes halfway to where the time so far would have been its share, taking the
    // cost as even within a range. Halfway, because one range's time can be a thread losing its core.
    static void balance(Partition& p) {
        const unsigned n=p.ranges;double total=0;
        for(unsigned i=0;i<n;++i)total+=p.ms[i];
        if(!(total>.02))return;
        auto next=p.bounds;unsigned k=0;double before=0;
        for(unsigned b=1;b<n;++b) {
            const double want=total*b/n;
            while(k+1<n && before+p.ms[k]<want) {before+=p.ms[k];++k;}
            const double inside=p.ms[k]>0 ? std::clamp((want-before)/p.ms[k],0.,1.) : 0.;
            const double ideal=double(p.bounds[k])+inside*double(p.bounds[k+1]-p.bounds[k]);
            next[b]=std::size_t(std::llround(double(p.bounds[b])+.5*(ideal-double(p.bounds[b]))));
        }
        for(unsigned b=1;b<n;++b)next[b]=std::clamp(next[b],next[b-1],p.count);
        p.bounds=next;
    }
    unsigned worker_count=std::max(std::min(4u,std::thread::hardware_concurrency()>2 ? std::thread::hardware_concurrency()-2 : 0),
                                   std::min(max_workers,std::thread::hardware_concurrency()/3));
    std::vector<Transform> transforms;
    std::vector<PreparedInstance> prepared;
    std::vector<Draw> opaque,transparent,probe_opaque,probe_transparent,hud_opaque,hud_transparent,scene_updates,impostor_opaque,impostor_transparent;
    std::vector<XMFLOAT3> skin_centers;
    std::vector<ShadowDraw> shadow_draws;
    std::unordered_set<IndexPage*> retained_pages;
    std::vector<std::uint64_t> previous_textures;
    std::vector<const SkinOpenSlot*> open_slots;
    // For each list place, the openness values and mesh its instance had when it last took a slot, the slot, and the
    // frame. A place that holds the same values in the next frame takes the same slot without the table: the
    // lookup for every skinned instance of a crowd, 15,000 of them, was 1.3 ms a frame on the render thread.
    struct OpenPlace {const SkinOpenness* values=nullptr;std::uint64_t mesh=0,seen=0;SkinOpenSlot* slot=nullptr;};
    std::vector<OpenPlace> open_places;
    // The places whose slot has to be found in the table, as each range of the gather came on them.
    std::array<std::vector<std::uint32_t>,max_workers> open_misses;
    // What the objects phase needs of one instance, gathered on the pool, and what its walk hands back
    // (Renderer::draw). The walk gives out palette, morph and section-centre slots in list order on the render
    // thread; reading these, it touches 40 bytes an instance in order, where the instance, its mesh, its pose
    // and its retained object were a dozen cache lines that thread did not have.
    struct Admit {
        enum : std::uint8_t {
            listed=1,       // some view draws it
            shadow_only=2,  // and only shadow maps do: admitted after everything a view shows
            skinned=4,weights=8,morph=16,
            centers=32,     // its section centres go to the GPU
            walk=64,        // its faces are walked on the render thread: no retained counts, or an impostor capture
            invalid=128};   // a skin whose bounds are not finite
        const void* palette=nullptr;
        // With `ready`: the palette's expansion job, found on the pool (GpuSkinPalette::ready).
        const SkinJoints* joints=nullptr;
        std::uint32_t job_first=0,job_count=0;
        std::uint32_t faces=0,missing=0,center_count=0;
        std::uint32_t palette_offset=0,morph_slot=0,center_base=0;
        std::uint8_t flags=0;bool valid=false,ready=false;
    };
    std::vector<Admit> admits;
    OcclusionBuffer batch_projection;
    std::unordered_map<const material::BoundSurface*,Surface> surfaces;
    std::uint64_t surface_revision=0;
    // The PBR grounds of the regions in view. A ground keeps its set for as long as frames draw it,
    // because retained face records name the set; regions with the same ground share one.
    struct TerrainSet {material::BoundTerrain value;std::uint64_t seen=0;};
    std::array<TerrainSet,terrain_set_count> terrain_sets;
    std::vector<std::pair<const material::BoundTerrain*,std::uint32_t>> frame_terrain;
    std::vector<MaterialConstants> terrain_constants;
    // The maps the binding was made with. It holds a reference to each, so an equal pointer is the same texture.
    std::vector<nvrhi::ITexture*> terrain_textures,terrain_wanted;
    nvrhi::BindingSetHandle terrain_binding;
    std::uint64_t terrain_serial=0;
    bool terrain_overflow=false;
};

struct Renderer::IndirectState {
    using MaterialKey=std::array<std::uint32_t,sizeof(indirect::Material)/sizeof(std::uint32_t)>;
    struct MaterialSlot { MaterialKey key{}; RetainedHandle handle; unsigned references=0; };
    struct FaceKey {
        std::array<std::uint32_t,16> values{};
        std::uint64_t texture=no_texture,surface_revision=0;
        bool operator==(const FaceKey&) const = default;
    };
    struct CachedDraw {
        FaceKey key;
        indirect::Draw record{};
        RetainedHandle handle;
        std::uint64_t material_generation=0;
        std::uint64_t content_revision=0;
        std::uint64_t seen=0;
    };
    struct CachedObject {
        std::uint64_t mesh=no_texture,seen=0,published=0;
        std::uint64_t source_revision=0,content_revision=0;
        RetainedHandle handle;
        std::vector<CachedDraw> faces;
        std::vector<std::uint64_t> textures;
        const IndexPage* visibility_page=nullptr;
        std::uint64_t visibility_revision=0;
        unsigned opaque_faces=0,blend_faces=0,triangles=0,caster_kinds=0,missing_masks=0,source_faces=0;
        std::uint64_t face_count_revision=0;
        // The caster faces as a projector tile draws them: by kind, then in index order, adjacent
        // opaque faces merged. `first` is within the mesh; `record` is the face's draw record.
        // Made on first use after the faces' records were written, and kept until they change.
        struct CasterRange {std::uint32_t first,count,record,kind;};
        std::vector<CasterRange> projector_casters;
        unsigned projector_caster_triangles=0,projector_caster_masked=0;
        bool projector_casters_ready=false;
        const material::BoundTerrain* terrain=nullptr;
        // blend_casters: the hair_shadows setting the visibility above was found with.
        bool visibility_ready=false,blend_casters=false,show_transparent=false;
        // What temporal AA needs from the last frame this object was in the main view:
        // its transform and where its palette and morph weights were in that frame's buffers.
        XMFLOAT4X4 motion_world{};
        std::uint64_t motion_frame=0,motion_mesh=no_texture,motion_revision=0;
        unsigned motion_palette=0,motion_morph=0;
    };
    struct Operation { const PreparationState::Draw* fallback=nullptr; IndexPage* page=nullptr; std::uint32_t first=0,count=0; bool multiple_pages=false; };
    struct Slot {
        nvrhi::BufferHandle draws,objects,materials,order,arguments,visible,readback,frame;
        nvrhi::BindingSetHandle graphics_binding,hud_binding,cull_binding;
        std::uint32_t sampler=0; // what graphics_binding samples with: 0 the plain sampler, else the TAA sampler's generation
        nvrhi::DescriptorTableHandle vertices,textures;
        std::vector<std::uint64_t> vertex_written,texture_written;
        // Keyed by descriptor index, as texture_refs is, so a removed mesh's buffers can be let go on their own.
        std::unordered_map<std::uint32_t,nvrhi::BufferHandle> vertex_refs;
        // Keyed by descriptor index, so one texture's reference can be dropped on its own.
        std::unordered_map<std::uint32_t,nvrhi::TextureHandle> texture_refs;
        std::size_t draw_capacity=0,object_capacity=0,material_capacity=0,order_capacity=0;
        std::vector<indirect::Command> uploaded_order;
        bool visible_pending=false;
        // resource_epoch at this slot's last full descriptor walk (zero: none, references are
        // per frame), and what that walk referenced beyond the descriptor tables.
        std::uint64_t walk_epoch=0;
        // Absolute position in IndirectState::texture_events this slot has applied.
        std::uint64_t texture_event_cursor=0,mesh_event_cursor=0;
        std::vector<std::shared_ptr<IndexPage>> walk_pages;
        std::vector<nvrhi::BufferHandle> walk_index_buffers;
    };
    nvrhi::ShaderHandle vs,ps,cs;
    nvrhi::InputLayoutHandle input;
    nvrhi::BindingLayoutHandle graphics_layout,hud_layout,cull_layout,vertex_layout,texture_layout;
    nvrhi::GraphicsPipelineHandle pipeline,hdr_pipeline,blend_pipeline,hdr_blend_pipeline,normal_pipeline;
    nvrhi::GraphicsPipelineHandle probe_pipeline,probe_blend_pipeline,hud_pipeline,hud_blend_pipeline;
    nvrhi::ComputePipelineHandle cull_pipeline;
    nvrhi::BufferHandle instance_indices;
    ComPtr<ID3D12CommandSignature> page_signature,fixed_page_signature;
    bool visibility_mode=false;
    std::unique_ptr<GpuVisibility> visibility;
    std::array<Slot,3> slots;
    RetainedTable<indirect::Draw> draws;
    RetainedTable<indirect::Object> objects;
    RetainedTable<indirect::Material> material_values;
    std::vector<indirect::Command> order;
    std::vector<CachedObject> cached_objects;
    std::unordered_map<std::uint64_t,CachedObject> retained_objects;
    std::vector<CachedObject*> active_objects;
    // This frame's retained object for each list position, found before anything is released (draw).
    std::vector<CachedObject*> located;
    // Object records that differ from the table's, and records for objects not in it yet, as each
    // range of the pooled pass over the instances found them (Renderer::draw).
    struct ObjectChange {std::uint32_t index;unsigned views;indirect::Object object;};
    std::array<std::vector<ObjectChange>,8> changed_objects,arrived_objects;
    // By object record, a bit per view that draws the object this frame (main, cascades 0 and 1,
    // probe, probe shadow). It changes with the camera, the sun and every probe face, so it is not
    // in the retained record, whose every change is an upload in three frame slots.
    std::vector<std::uint32_t> view_masks;
    // Identity published at each list position last frame (zero if unversioned). While an
    // identity keeps its position, its retained object is reached without a hash lookup.
    std::vector<std::uint64_t> active_identities;
    // The mesh and content revision each list position published at the last matching. While a
    // frame's list holds the same identities in the same places, only the positions where one of
    // these differs are matched again (Renderer::draw): 30,000 objects cost 2.4 ms a frame to
    // walk, and in a still crowd a handful change.
    std::vector<std::uint64_t> active_meshes,active_revisions;
    std::array<std::vector<std::uint32_t>,8> changed_positions;
    // Positions whose own object in cached_objects is in use: those of instances without an
    // identity. The others are empty and are not walked.
    std::vector<unsigned char> cached_used;
    // What the last matching over every object left: whether there has been one, how many places
    // came before the capture tail, which publishes nothing (SIZE_MAX when capture places were not
    // a tail), and the mesh events counted when the last matching of either kind ended. A mesh that
    // became ready, moved into a page or was removed since then is read by a matching over every object.
    bool matched=false;std::size_t matched_published=SIZE_MAX;
    std::uint64_t matched_mesh_events=0;
    // Advances whenever the meshes, textures or index pages the retained scene refers to may
    // have changed: object arrival, departure or content change, upload completion, removal,
    // page publication. While it holds, a frame slot's descriptor tables and resource
    // references from its last walk are still exactly right and the walk is skipped.
    std::uint64_t resource_epoch=1;
    // Why it advanced since the last frame, for captures: texture readiness or removal, mesh
    // upload, index page publication, mesh removal, object departure, object arrival or move
    // within the list, object mesh or texture set change, visibility mode switch.
    enum Reason : unsigned { texture_changed, mesh_ready, page_published, mesh_removed, object_departed, object_placed, object_resources, mode_switched, reason_count };
    std::array<unsigned,reason_count> epoch_reasons{};
    unsigned position_misses=0;
    void advance(Reason reason) {++resource_epoch;++epoch_reasons[reason];}
    // Textures that became ready, went away, or were newly referenced by a published object.
    // These do not need the walk: a slot whose walk is current applies each one it has not
    // seen yet, writing or dropping that texture's two descriptors and its reference.
    // texture_event_base is the absolute position of the first entry still held.
    std::vector<std::uint64_t> texture_events;
    std::uint64_t texture_event_base=0;
    void texture_event(std::uint64_t handle,Reason reason) {texture_events.push_back(handle);++epoch_reasons[reason];}
    // The same for meshes: one a published object started using, one whose upload finished,
    // one that moved into an index page. A current slot adds that mesh's descriptors, buffers
    // and page. Nothing is taken away between walks, so `loose` asks for an occasional walk
    // to drop what departed objects and replaced meshes left referenced.
    std::vector<std::uint64_t> mesh_events;
    std::uint64_t mesh_event_base=0;
    bool loose=false;
    void mesh_event(std::uint64_t handle,Reason reason) {mesh_events.push_back(handle);++epoch_reasons[reason];loose=true;}
    std::unordered_map<std::uint64_t,std::unordered_set<std::uint64_t>> texture_users;
    std::size_t texture_dependencies=0;
    void forget_textures(std::uint64_t identity,CachedObject& object) {
        for(const auto handle:object.textures) {
            const auto found=texture_users.find(handle);
            if(found==texture_users.end())continue;
            texture_dependencies-=found->second.erase(identity);
            if(found->second.empty())texture_users.erase(found);
        }
        object.textures.clear();
    }
    std::vector<Operation> opaque_operations,transparent_operations;
    std::vector<unsigned char> vertex_seen,texture_seen;
    std::vector<MaterialSlot> materials;
    std::map<MaterialKey,std::uint32_t> material_lookup;
    void release_material(CachedDraw& draw) {
        if(!draw.material_generation)return;
        auto& material=materials[draw.record.info.y];
        check(material.handle.generation==draw.material_generation && material.references,"stale retained material reference");
        if(!--material.references) {
            material_lookup.erase(material.key);material_values.erase(material.handle);material.handle={};
        }
        draw.material_generation=0;
    }
    void release_draw(CachedDraw& draw) {release_material(draw);draws.erase(draw.handle);draw={};}
    void release_faces(CachedObject& object) {
        for(auto& draw:object.faces)release_draw(draw);
        object.faces.clear();object.visibility_ready=false;object.projector_casters_ready=false;
    }
    void release_object(CachedObject& object) {release_faces(object);objects.erase(object.handle);object.handle={};}
};

// Motion blur (shaders/motion_blur.hlsl): made with the antialiasing while it is on, since it reads its motion target
// and blurs its resolved image into the particle canvas, which bloom and tone mapping then read.
struct MotionBlurState {
    struct Constants {
        XMFLOAT4X4 clip_to_previous,sky_to_previous;
        unsigned scene_width,scene_height,output_width,output_height;
        XMFLOAT2 jitter;float projection_z,projection_w;
        float scale,camera,objects,max_radius;
        unsigned tile,frame;XMFLOAT2 glow_offset;
        unsigned tiles_x,tiles_y,unused[2];
    };
    static_assert(sizeof(Constants)==208);
    // vectors: each scene pixel's blur and linear depth. rows, tiles: the longest blur per tile, in two steps. reach:
    // the longest from the tiles around.
    nvrhi::TextureHandle vectors,rows,tiles,reach;
    nvrhi::BufferHandle constants;
    nvrhi::ComputePipelineHandle prepare,rows_pass,columns,spread;
    nvrhi::GraphicsPipelineHandle gather;
    nvrhi::BindingSetHandle prepare_binding,rows_binding,columns_binding,spread_binding,gather_binding[2];
    unsigned tile=0,tiles_x=0,tiles_y=0,frame=0;
};

struct Renderer::TemporalAA {
    struct Motion {
        XMFLOAT4X4 clip{};
        XMUINT4 skin{};
    };
    struct Object {
        XMFLOAT4X4 world;
        std::uint64_t mesh,revision;
        unsigned palette,morph;
    };
    struct Slot {
        nvrhi::BufferHandle objects;
        nvrhi::BindingSetHandle geometry;
    };
    struct Resolve {
        unsigned width,height,use_history;
        float projection_z,projection_w;
        float jitter_x=0,jitter_y=0; // this frame's subpixel offset, in the scene's pixels
        unsigned lists=0; // 1 when the transparency lists hold this frame's blended fragments
        XMFLOAT4X4 sky_to_previous_clip{};
        // The resolved image's size, the window's: larger than width and height (the scene's) under resolution scaling.
        unsigned output_width=0,output_height=0;
        unsigned matte=0; // 1 for photo mode's transparent background: the avatar's cover is resolved as well
    };
    static_assert(sizeof(Motion)==80 && offsetof(Resolve,sky_to_previous_clip)==32 && sizeof(Resolve)==108);
    // flicker: running mean and mean square of each pixel's own samples and its frames of history, for the resolve.
    // matte: how much of each pixel the avatar covers, for photo mode's transparent background (Renderer::set_cutout).
    // cover: that, for this frame, at the scene's size, where the depth of field has spread it with the colour.
    nvrhi::TextureHandle motion,history[2],flicker[2],matte[2],cover;
    nvrhi::FramebufferHandle framebuffer;
    nvrhi::BindingLayoutHandle resolve_layout,tone_layout; // tone_layout adds the sharpening strength
    nvrhi::SamplerHandle sampler;
    nvrhi::GraphicsPipelineHandle tone; // tone mapping with sharpening
    // Particles are kept out of the history: they are drawn after the resolve (Renderer::draw_particles) onto a
    // copy of the resolved image, whose alpha carries the scene's glow brought to the window's size in place of
    // the history's depth. Bloom and the sharpening then read it in place of the history.
    nvrhi::TextureHandle canvas;
    nvrhi::FramebufferHandle canvas_framebuffer; // with the window-sized opaque depth
    nvrhi::BindingLayoutHandle canvas_layout;
    nvrhi::GraphicsPipelineHandle canvas_fill;
    nvrhi::BindingSetHandle canvas_fill_bindings[2],canvas_tone,canvas_bloom;
    // Bound in place of the transparency lists when there are none (Resolve::lists is then 0).
    nvrhi::TextureHandle no_heads;
    nvrhi::BufferHandle no_nodes;
    // Reads history[1-i] and flicker[1-i], writes [i]. heads and nodes are exact transparency's lists.
    nvrhi::BindingSetHandle bind_resolve(nvrhi::IDevice* device,nvrhi::ITexture* scene,nvrhi::ITexture* depth,unsigned i,
                                         nvrhi::ITexture* heads=nullptr,nvrhi::IBuffer* nodes=nullptr) const {
        return device->createBindingSet(nvrhi::BindingSetDesc()
            .addItem(nvrhi::BindingSetItem::Texture_SRV(0,scene)).addItem(nvrhi::BindingSetItem::Texture_SRV(1,depth))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(2,motion)).addItem(nvrhi::BindingSetItem::Texture_SRV(3,history[1-i]))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(4,flicker[1-i]))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(5,heads ? heads : no_heads.Get()))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(6,nodes ? nodes : no_nodes.Get()))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(7,matte[1-i])).addItem(nvrhi::BindingSetItem::Texture_SRV(8,cover))
            .addItem(nvrhi::BindingSetItem::Sampler(0,sampler)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,history[i]))
            .addItem(nvrhi::BindingSetItem::Texture_UAV(1,flicker[i])).addItem(nvrhi::BindingSetItem::Texture_UAV(2,matte[i]))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Resolve))),resolve_layout);
    }
    nvrhi::BindingLayoutHandle geometry_layout;
    nvrhi::BufferHandle jitter;
    nvrhi::GraphicsPipelineHandle opaque[2],blend[2];
    nvrhi::ComputePipelineHandle resolve;
    nvrhi::BindingSetHandle resolve_bindings[2],tone_bindings[2],bloom_bindings[2]; // bloom reads the resolved image
    // Resolution scaling: after the resolve, the scene's depth brought up to the window's (Renderer::display_depth_).
    nvrhi::GraphicsPipelineHandle depth_upscale;
    nvrhi::FramebufferHandle depth_target;
    nvrhi::BindingSetHandle depth_binding;
    std::array<Slot,3> slots;
    std::vector<Motion> objects;
    std::unordered_map<std::uint64_t,Object> previous_objects,current_objects;
    XMFLOAT4X4 previous_view_projection{},previous_sky_projection{};
    Camera previous_camera{};
    std::uint64_t epoch=0;
    unsigned sequence=0,output=0;
    bool valid=false;
    std::unique_ptr<MotionBlurState> blur;

    static float halton(unsigned index,unsigned base) {
        float value=0,scale=1;
        for(;index;index/=base) {
            scale/=float(base);
            value+=scale*float(index%base);
        }
        return value;
    }
};

// Skin (shaders/scene.hlsl, SkinSurface; shaders/skin_diffusion.hlsl). While skin is near enough to
// show it, the main view's opaque faces draw into two more targets: the diffuse light on each
// pixel, and its diffuse colour with the share of the effect that applies there. Two passes then
// spread the light on skin, before anything blended is drawn, and add the change to the scene. The
// change is also kept: blended faces shaded as skin, such as a mesh head's lip layer, take it too.
struct Renderer::SkinShading {
    struct Parameters {
        float projection_z,projection_w,pixels_per_metre;
        unsigned taps;
        XMFLOAT3 scatter;
        unsigned noise;
    };
    static_assert(sizeof(Parameters)==32);
    // spread: the light after the first pass; change: what the second changed it by, zero off skin.
    nvrhi::TextureHandle irradiance,surface,spread,change;
    // The opaque faces' targets without and with the motion target of temporal antialiasing; the passes' own.
    nvrhi::FramebufferHandle framebuffer,temporal_framebuffer,spread_target,scene_target;
    nvrhi::ITexture* motion=nullptr; // the motion target temporal_framebuffer and temporal[] were made for
    nvrhi::ShaderHandle temporal_shader[2];
    nvrhi::GraphicsPipelineHandle opaque[2],temporal[2]; // direct, indirect
    nvrhi::BindingLayoutHandle layout;
    nvrhi::GraphicsPipelineHandle across,down;
    nvrhi::BindingSetHandle across_binding,down_binding;
    unsigned sequence=0,idle=0; // idle: frames since the targets were last drawn into
};

// Bloom (shaders/bloom.hlsl). The main view leaves each face's glow in the alpha of the HDR scene
// target; that and, when enabled, the bright parts of the scene are blurred through a
// half-resolution pyramid which tone mapping adds to the scene. Each level is its own texture.
struct Renderer::Bloom {
    struct Parameters {
        XMFLOAT2 texel,target,mask_offset;
        float glow,strength,threshold,scatter;
    };
    static_assert(sizeof(Parameters)==40);
    // The sun's lens flare (draw_sun_flare), over the first level once it is finished.
    struct Flare {XMFLOAT2 sun,extent;XMFLOAT3 color;float rays,ghosts,aspect,bare;};
    static_assert(sizeof(Flare)==44);
    static constexpr unsigned level_limit=6;
    struct Level {
        nvrhi::TextureHandle texture;
        nvrhi::FramebufferHandle target;
        nvrhi::BindingSetHandle source; // this level as the input of a pass
        unsigned width=0,height=0;
    };
    nvrhi::BindingLayoutHandle layout;
    nvrhi::SamplerHandle sampler;
    nvrhi::ShaderHandle vertex,prefilter_shader,down_shader,up_shader,flare_vertex,flare_shader;
    nvrhi::GraphicsPipelineHandle prefilter,down,up,flare;
    nvrhi::BindingLayoutHandle flare_layout;
    std::vector<Level> levels;
    nvrhi::BindingSetHandle scene; // the first pass's input without temporal antialiasing
    // Colour to blur, and the texture whose alpha holds the glow amounts.
    nvrhi::BindingSetHandle bind(nvrhi::IDevice* device,nvrhi::ITexture* color,nvrhi::ITexture* glow,nvrhi::IBuffer* exposure) const {
        return device->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,color))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,glow)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,exposure))
            .addItem(nvrhi::BindingSetItem::Sampler(0,sampler)).addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Parameters))),layout);
    }
};

// Ambient occlusion (shaders/ambient_occlusion.hlsl). It is computed from the opaque depth once the
// main view's opaque faces are drawn, and those faces read it in the next frame at the place they
// had in this one (shaders/scene.hlsl, ambient_visibility), so no depth is drawn ahead of shading.
struct Renderer::AmbientOcclusion {
    struct Parameters {
        unsigned width,height;
        float projection_z,projection_w;
        XMFLOAT2 view_scale,view_offset;
        unsigned noise,mips;
        float blur,radius,falloff,power;
    };
    static_assert(sizeof(Parameters)==56);
    static constexpr unsigned mip_limit=5;
    // working: occlusion before and between blur passes. result: visibility and view depth.
    nvrhi::TextureHandle view_depth,working[2],edges,result;
    nvrhi::ComputePipelineHandle prefilter,occlusion,denoise,denoise_final;
    // The blur bindings read working[i]; the first writes working[1-i], the last writes result.
    nvrhi::BindingSetHandle prefilter_binding,occlusion_binding,denoise_binding[2],final_binding[2];
    unsigned mips=0,sequence=0;
    // What `result` was computed from: the eye, its eye-relative clip transform, and the scene.
    XMFLOAT4X4 view_projection{};
    XMFLOAT3 eye{};
    std::uint64_t epoch=0;
    bool valid=false;
};

// Contact shadows (shaders/contact_shadows.hlsl): shadows finer than the shadow maps hold, found in
// the opaque depth, of the sun and of each projector that casts a shadow. Computed and read as
// ambient occlusion is: after the opaque pass, for the next frame's opaque faces.
struct Renderer::ContactShadows {
    struct Parameters {
        unsigned width,height;
        float projection_z,projection_w;
        XMFLOAT2 view_scale,view_offset;
        XMFLOAT3 sun; // zero when the sun's are not wanted
        float reach;
        unsigned noise;
        float thickness;
        unsigned steps,projectors;
    };
    static_assert(sizeof(Parameters)==64);
    // A projector in the pass's view space (x right, y up, z into the screen): its clip transform, where
    // it shines from with the distance its shadow map begins at, and the distance its light ends at.
    struct Projector {XMFLOAT4X4 clip{};XMFLOAT4 light{},limit{};};
    using Projectors=std::array<Projector,projector_shadows::max_slots>;
    nvrhi::TextureHandle result; // share of the sun's light, view depth
    nvrhi::TextureHandle projectors; // share of each projector's light: four bits each, two to a channel
    nvrhi::BufferHandle constants; // Projectors
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingSetHandle binding;
    unsigned sequence=0;
    // What the results were computed from, as in AmbientOcclusion.
    XMFLOAT4X4 view_projection{};
    XMFLOAT3 eye{};
    std::uint64_t epoch=0;
    bool valid=false;
    // What they hold: the sun's or not, and the projectors, in the order of their bits.
    bool sun=false;
    std::array<SceneId,projector_shadows::max_slots> projector_ids{};
    unsigned projector_count=0;
};

struct Renderer::FrameGenerationTargets {
    struct Parameters {XMFLOAT4X4 sky_to_previous_clip;unsigned width,height,sky,unused;}; // frame_generation.hlsl
    static_assert(sizeof(Parameters)==80);
    nvrhi::TextureHandle hudless; // the window's size, as ui_scene_
    nvrhi::TextureHandle motion,depth; // the scene's size: RG16F in the scene's UV, R32F
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingSetHandle binding;
    nvrhi::ITexture* source=nullptr; // the TAA motion target the binding reads
};

// HDR output (set_hdr, shaders/hdr_output.hlsl). The tone pass leaves the light past white out of the standard picture
// and writes it here; the output pass puts it back where nothing is drawn over the scene, and scales it all to paper white.
struct Renderer::HdrOutput {
    struct Parameters {float paper_white;unsigned excess,pq;}; // hdr_output.hlsl, cbuffer Output
    nvrhi::TextureHandle excess; // RGBA16F at the window's size, in paper whites
    nvrhi::FramebufferHandle excess_target;
    nvrhi::ShaderHandle excess_shader;
    // Over the tone pass's own bindings, without and with temporal antialiasing; the second for the layout it was made for.
    nvrhi::GraphicsPipelineHandle excess_plain,excess_taa;nvrhi::IBindingLayout* taa_layout=nullptr;
    bool excess_written=false; // by this frame's tone pass
    nvrhi::BindingLayoutHandle layout;
    nvrhi::GraphicsPipelineHandle output;
    std::array<nvrhi::FramebufferHandle,3> targets; // the swap chain's buffers
    nvrhi::BindingSetHandle picture; // backbuffers_
    // Frame generation's scene without the interface, scRGB as the back buffer is: from ui_scene_ as the tone pass left it.
    nvrhi::BindingSetHandle scene;nvrhi::ITexture* scene_source=nullptr;
    nvrhi::FramebufferHandle hudless_target;nvrhi::ITexture* hudless=nullptr;
    nvrhi::BindingSetHandle bind(nvrhi::IDevice* device,nvrhi::ITexture* source) const {
        return device->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,source,nvrhi::Format::SRGBA8_UNORM))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,excess)).addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Parameters))),layout);
    }
};

// DLSS's inputs at the scene's size (shaders/dlss.hlsl), made from what the TAA resolve would have read.
struct Renderer::DlssInputs {
    struct Parameters {XMFLOAT4X4 sky_to_previous_clip;unsigned width,height,sky,lists;};
    static_assert(sizeof(Parameters)==80);
    nvrhi::TextureHandle motion,depth,bias,exposure; // RG16F in the scene's UV, R32F, R8, R32F 1 x 1
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingLayoutHandle layout;
    nvrhi::BindingSetHandle binding;
    const void* sources[4]{}; // the depth, motion, transparency heads and nodes the binding reads
};

// Light found on screen (shaders/screen_space.hlsl): light bounced between nearby surfaces and what smooth
// surfaces reflect of the scene, from the opaque depth and colour at half the scene's size. Computed and read
// as ambient occlusion is: after the opaque pass, for the next frame's opaque faces (scene.hlsl, screen_place).
// Each pass is one dispatch, whatever the scene holds.
struct Renderer::ScreenSpace {
    struct Constants {
        XMFLOAT4X4 reproject; // this frame's clip position to the last frame's clip space
        unsigned scene_width,scene_height,width,height;
        float projection_z,projection_w;
        XMFLOAT2 view_scale,view_offset;
        unsigned noise,mips;
        float bounce_radius,bounce_history;
        unsigned bounce_slices,bounce_steps;
        float reflect_reach,reflect_thickness;
        unsigned reflect_steps,reflect_noise;
        XMFLOAT4 world_to_view[3]; // the view's axes in the world, z into the screen
        XMFLOAT2 jitter,jitter_before; // antialiasing's shift of this frame and the last, in scene pixels
        float reflect_history,unused[3];
    };
    static_assert(sizeof(Constants)==224);
    static constexpr unsigned depth_mips=4,reflection_mips=5;
    unsigned width=0,height=0,mips=0;
    bool bounce=false,reflections=false; // which of the two this was made for
    nvrhi::TextureHandle depth,color,normal; // view depth, colour and normal, with smaller levels; both read them
    nvrhi::TextureHandle shading;            // the normals the faces were lit with, and how they agree (reflections)
    // Bounced light: this frame's (then the first blur's), what the frames so far gathered (alpha counts them) and
    // the view depth it was gathered at, and the result.
    nvrhi::TextureHandle raw,history[2],history_depth[2],bounced;
    nvrhi::TextureHandle reflected;      // reflections, with blurred levels
    // This frame's reflections and how far off what they show is, and what the frames so far come to, with the view depth
    // and count of frames of each.
    nvrhi::TextureHandle found,met,kept[2],kept_surface[2];
    nvrhi::BufferHandle constants;
    nvrhi::ComputePipelineHandle prepare,trace,gather,smooth,smooth_wide,mirror,steady,spread;
    // gather_binding[i] writes history[i] from history[1-i]; smooth_binding[i] reads history[i].
    nvrhi::BindingSetHandle prepare_binding,trace_binding,gather_binding[2],smooth_binding[2],wide_binding,mirror_binding,steady_binding[2],spread_binding;
    unsigned sequence=0,current=0,kept_last=0; // current, kept_last: the history last written
    XMFLOAT2 jitter{}; // of the frame the results are of, in scene pixels
    // What the results were computed from, as in AmbientOcclusion.
    XMFLOAT4X4 view_projection{};
    XMFLOAT3 eye{};
    std::uint64_t epoch=0;
    bool valid=false;
};

// Volumetric fog (shaders/fog_volume.hlsl): built each frame from the sun's shadow maps, before
// anything is shaded, and read wherever the region's haze is (scene.hlsl atmosphere_haze, the sky).
// One column per tile of pixels; the slices lie at the square of their index out to `reach`.
struct Renderer::VolumetricFog {
    struct Constants {
        XMFLOAT4X4 inverse_clip; // clip position to eye-relative position
        XMFLOAT4 eye;            // the eye relative to the shadow camera; w: reach
        XMFLOAT4 mist;           // extinction per metre of the extra mist, noise phase, metres it starts at, ambient share
        XMUINT4 size;            // columns, rows, slices, shadow samples per slice
        XMFLOAT4 sun_direction,atmosphere_flags,atmosphere_light,atmosphere_sunlit,atmosphere_blue_density,
            atmosphere_blue_horizon,atmosphere_haze,atmosphere_glow,atmosphere_ambient;
        XMFLOAT4 sun_color; // the sunlight surfaces get, linear
        XMFLOAT4 physical_moon,physical_rayleigh; // the physical sky (physical_sky.hlsli), when atmosphere_glow.z is set
        // Under the water: its height relative to the shadow camera, absorption per unit of clarity's inverse, the
        // god rays' strength, 1; metres' inverse of the caustics' tile, their strength, the shadow camera's x and z.
        XMFLOAT4 water,water_caustic;
        XMFLOAT4 water_tint,water_absorb; // LightingConstants'
    };
    static constexpr unsigned tile=8,slices=64,samples=2;
    // The sun's shadow maps reach no further (shadows.hlsli, sun_cascades); past it nothing is shadowed.
    static constexpr float reach=64;
    unsigned columns=0,rows=0,sequence=0;
    nvrhi::TextureHandle shadow,light; // shadowed share and mist transmittance; mist light
    nvrhi::BufferHandle constants;
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingSetHandle binding,shadow_binding;
    nvrhi::BindingLayoutHandle layout;nvrhi::ITexture* caustics=nullptr; // what `binding` was made with
};

// The experimental physical sky's tables (shaders/physical_sky.hlsl; doc/environment-settings.md, section 21),
// made once and built each frame the sky is physical, before anything shows the sky.
// The water's planar reflection: the scene mirrored in the water plane, drawn as the extra view that a
// reflection probe's face otherwise is (Renderer::draw), and shown by the water surface in place of the
// probes (water.hlsl planar_reflection).
struct Renderer::PlanarReflection {
    nvrhi::TextureHandle color,depth;nvrhi::FramebufferHandle framebuffer;
    unsigned width=0,height=0;
    XMFLOAT4X4 view_projection{}; // world to the clip space of the picture `color` holds
    bool valid=false;unsigned age=0; // frames since it was drawn
};
struct Renderer::PhysicalSky {
    struct Constants {
        XMFLOAT4 rayleigh,mie;
        XMFLOAT4 sun,moon,sun_source,moon_source;
        XMFLOAT4 sun_direction,atmosphere_flags,atmosphere_light,atmosphere_sunlit,atmosphere_blue_density,
            atmosphere_blue_horizon,atmosphere_haze,atmosphere_glow,atmosphere_ambient;
        XMFLOAT4 look_a,look_b; // the look from Settings (physical_sky.hlsli, physical_look_a and physical_look_b)
    };
    static constexpr unsigned transmittance_width=256,transmittance_height=64,scattering_size=32,view_width=256,view_height=128,view_slices=6,summary_size=8,
        haze_width=256,haze_height=128,haze_slices=5; // the haze table's size, as physical_sky.hlsli has it
    nvrhi::Format format=nvrhi::Format::RGBA32_FLOAT;
    nvrhi::TextureHandle transmittance,scattering,view,haze;
    nvrhi::BufferHandle summary,constants;
    std::array<nvrhi::BufferHandle,3> readback;
    std::array<bool,3> pending{};
    nvrhi::SamplerHandle sampler;
    std::array<nvrhi::ComputePipelineHandle,5> pipelines; // transmittance, multiple scattering, sky view, summary, haze table
    std::array<nvrhi::BindingSetHandle,5> bindings;
    nvrhi::BindingLayoutHandle summary_layout,haze_layout;
    // The atmosphere the transmittance and multiple scattering tables were last built for.
    std::optional<std::array<XMFLOAT4,2>> built;
};

// The sun, moon and stars over a region's sky (shaders/sky_bodies.hlsl), drawn right after the sky.
struct Renderer::SkyBodies {
    struct Constants {XMFLOAT4X4 view_projection; XMFLOAT4 sun,moon,stars; XMUINT4 textures;};
    static constexpr unsigned stars=1000,quads=stars+2;
    nvrhi::BindingLayoutHandle layout;
    nvrhi::GraphicsPipelineHandle pipeline;
    nvrhi::BufferHandle constants;
    nvrhi::SamplerHandle sampler;
};

// Variable-rate shading of the main view's opaque faces (variable_rate_shading): opaque_rate.hlsl reads the scene as
// a frame drew it and writes the next frame's rates, a tile of `rate` each; the opaque faces then draw into copies of
// their framebuffers with the image attached. No pipeline without hardware support for a shading rate image.
struct Renderer::ShadingRates {
    nvrhi::TextureHandle rate;unsigned tile=0;bool ready=false;
    nvrhi::BindingLayoutHandle layout;nvrhi::BindingSetHandle binding;nvrhi::ComputePipelineHandle pipeline;
    nvrhi::ITexture* skin=nullptr; // the skin target `binding` reads (SkinShading::surface), or the white stand-in
    // Each framebuffer the opaque faces draw into, held so its address is not reused, and its copy with the image.
    std::vector<std::pair<nvrhi::FramebufferHandle,nvrhi::FramebufferHandle>> framebuffers;
    nvrhi::IFramebuffer* coarse(nvrhi::IDevice* device,nvrhi::IFramebuffer* target) {
        for(const auto& [original,copy]:framebuffers)if(original.Get()==target)return copy.Get();
        if(framebuffers.size()>=8)framebuffers.clear(); // left behind by a change of antialiasing or skin shading
        auto desc=target->getDesc();desc.setShadingRateAttachment(rate);
        auto copy=device->createFramebuffer(desc);
        check(bool(copy),"Opaque shading rate framebuffer unavailable");
        framebuffers.emplace_back(target,copy);return copy.Get();
    }
};

// Exact transparency for the main view: blended fragments go into per-pixel layers (shaders/scene.hlsl,
// ps_oit) and a full-screen pass composites each pixel's in depth order (shaders/oit.hlsl). Every pixel has the
// same number of layers, laid out layer by layer in `nodes` (shaders/oit.hlsli); `heads` counts the fragments that
// reached each pixel, and those past its layers are dropped. The lists fill nearest object first
// (GpuVisibility::build, nearest_first), so what is dropped is behind what was kept.
struct Renderer::Transparency {
    static constexpr unsigned node_bytes=20;
    nvrhi::TextureHandle heads;
    // The optical depth of each pixel's near-side fragments (scene.hlsl, oitTail): those stored, and those without a
    // layer (the faint ones once half its layers are taken, every one once all are) until 1/256 shows through. The
    // composite takes the stored ones' away and puts the rest behind the layers; the fill skips fragments behind a
    // pixel with every layer taken and 1/256 showing through.
    nvrhi::TextureHandle tail;
    // Set where a fragment beyond the water was stored (scene.hlsl, oit_store); the far composite skips the rest.
    nvrhi::TextureHandle far_flags;
    // Coarse shading of deep lists (blend_coarse): the composite sets deep_flags where a pixel's list is deep and
    // no one layer stands out (oit.hlsl); oit_rate.hlsl makes a tile mostly of them 2 x 2 in `rate`, the shading
    // rate image of the next frame's fill, whose framebuffers are the coarse ones. No rate without hardware support
    // for a shading rate image.
    nvrhi::TextureHandle deep_flags,rate;
    unsigned rate_tile=0;bool rate_ready=false;
    nvrhi::BindingLayoutHandle rate_layout;nvrhi::BindingSetHandle rate_binding;nvrhi::ComputePipelineHandle rate_pipeline;
    nvrhi::FramebufferHandle coarse_framebuffer,coarse_temporal_framebuffer;
    nvrhi::BufferHandle nodes,counts;
    std::array<nvrhi::BufferHandle,3> readback;
    std::array<bool,3> pending{};
    std::array<unsigned,3> recorded{}; // layers each pending frame drew with
    // The layers per pixel follow how many pixels recent frames filled, between a floor and a ceiling; full and
    // near_full are the last completed frame's pixels with every layer taken and with four or fewer left.
    unsigned capacity=0,layers=0,floor=0,ceiling=0,idle=0,full=0,near_full=0;bool fresh=false;
    std::uint64_t bytes=0;
    nvrhi::BindingLayoutHandle store_layout,resolve_layout;
    // Replaces the sun shadow receive set on the store pipelines: the same items plus the lists.
    nvrhi::BindingSetHandle store_binding,resolve_binding;
    // Opaque depth plus blended faces that are opaque where drawn; the store passes test against it.
    nvrhi::TextureHandle depth;
    nvrhi::FramebufferHandle framebuffer,temporal_framebuffer,resolve_framebuffer;
    nvrhi::FramebufferHandle depth_framebuffer; // the depth alone: photo mode's lens writes the particles' into it
    nvrhi::GraphicsPipelineHandle store[2],temporal_store[2],cover[2],temporal_cover[2],resolve; // direct, indirect
    nvrhi::GraphicsPipelineHandle resolve_far; // composites only the fragments marked as beyond the water
    // The indirect store and cover with back faces culled, for the single-sided faces the main view lists apart
    // (GpuVisibility::build, split): what scene.hlsl would reject (reject_face) is never rasterized.
    nvrhi::GraphicsPipelineHandle store_culled,cover_culled,temporal_store_culled,temporal_cover_culled;
    // The items that follow the sun shadow receive set's in store_layout.
    nvrhi::BindingSetDesc store_items(nvrhi::BindingSetDesc desc) const {
        return desc.addItem(nvrhi::BindingSetItem::Texture_UAV(0,heads)).addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(1,nodes))
            .addItem(nvrhi::BindingSetItem::RawBuffer_UAV(2,counts)).addItem(nvrhi::BindingSetItem::Texture_UAV(3,far_flags))
            .addItem(nvrhi::BindingSetItem::Texture_UAV(4,tail));
    }
    // The temporal antialiasing resolve reading this depth instead of the opaque depth.
    nvrhi::BindingSetHandle temporal_resolve[2];
};

// Photo mode's depth of field (shaders/depth_of_field.hlsl, Renderer::set_depth_of_field): on the lit scene, after
// the blended faces and before the antialiasing resolve, which averages the grain its samples leave. The setup
// takes each pixel's circle of confusion and splits the scene into what is well in front of the focus and the
// rest, each with smaller levels; the spread finds how far the front part's blur reaches; the gather writes the
// scene target's colour, and into the antialiasing's cover target for the transparent background.
struct Renderer::DepthOfField {
    struct Constants {
        unsigned width,height; // the scene's
        float projection_z,projection_w;
        XMFLOAT2 view_scale,view_offset;
        float focus,blur,reach; // metres along the view; the radius of a point infinitely far away, and the widest drawn, in pixels
        unsigned taps,noise,matte,lists;
        float crisp;
    };
    static_assert(sizeof(Constants)==64);
    static constexpr unsigned levels=4;
    nvrhi::TextureHandle circle,rest,rest_more,front,front_cover,tiles,reach;
    nvrhi::BindingLayoutHandle setup_layout;
    nvrhi::ComputePipelineHandle setup,spread;
    nvrhi::GraphicsPipelineHandle gather;
    nvrhi::BindingSetHandle setup_binding,spread_binding,gather_binding;
    nvrhi::FramebufferHandle target;
    // What the setup's bindings were made with: the transparency lists and their depth.
    nvrhi::ITexture* heads=nullptr;nvrhi::IBuffer* nodes=nullptr;nvrhi::ITexture* blended_depth=nullptr;
    unsigned mips=1,sequence=0;
};

struct Renderer::ShadowState {
    nvrhi::SamplerHandle comparison,point;
    nvrhi::TextureHandle depth;
    std::uint64_t allocation_bytes=0;
    std::array<nvrhi::FramebufferHandle,shadows::layer_count> targets;
    nvrhi::BindingLayoutHandle receive_layout,view_layout;
    nvrhi::BindingSetHandle receive_binding,view_binding;
    nvrhi::BufferHandle constants,view;
    std::array<nvrhi::GraphicsPipelineHandle,4> direct,indirect;
    struct Slot {nvrhi::BufferHandle arguments;std::size_t capacity=0;};
    std::array<Slot,3> slots;
    // The cached rings (shadows.h ring_radius). `front` is a ring's drawing in use, in `layer` (-1: none yet);
    // `next` is the one being drawn into `drawing_layer`, `part` of `parts` done, when the ring is `drawing`.
    // What the instances' pass finds says when to draw a ring again: `key` sums its casters, and `moved_far` and `moved_near`
    // hold, until its next drawing begins, that one of them moved or is posed (near: right by the camera).
    struct Ring {
        shadows::Cascade front{},next{};
        XMFLOAT3 front_eye{},next_eye{},front_sun{},next_sun{};
        std::uint64_t front_key=0,next_key=0,key=0,started=0;
        int layer=-1;
        bool moved_far=false,moved_near=false;
        shadows::Grid grid{}; // where its texels lay at its last drawing
    };
    std::array<Ring,shadows::ring_count> rings{};
    std::vector<unsigned> free_layers;
    int drawing=-1;
    unsigned drawing_layer=0,part=0,parts=0,missing_masks=0;
    bool whole=false;
    unsigned ring_mode=~0u; // bits of the rings in use; a change starts them all again
    // Where the view's own maps kept their texels on the last frame, and the sun the maps are drawn for while
    // ShadowSettings::sun_step holds it (zero: none held).
    std::array<shadows::Grid,shadows::map_count> grids{};
    XMFLOAT3 sun{};
    bool probe_cached=false;
    // The probe map as last drawn: which capture it belongs to and the exact cascade used, so
    // the remaining faces of that capture can sample it without drawing it again.
    shadows::Cascade probe_cascade;
    SceneId probe_id=0;
    std::uint64_t probe_lifetime=0,probe_epoch=0;
    unsigned probe_slot=0;
    XMFLOAT3 probe_sun{};
};

// Mirrors shaders/projector_shadows.hlsli.
struct alignas(16) ProjectorShadowConstants {
    XMUINT4 flags{}; // tiles in use, atlas width, atlas height, each tile's contact shadows of the last frame
    XMFLOAT4 origin{};
    struct Slot {XMFLOAT4X4 clip{};XMFLOAT4 tile{},depth{};} slots[projector_shadows::max_slots]{};
    XMUINT4 lights[lighting::max_lights/4]{};
};
static_assert(sizeof(ProjectorShadowConstants)<=65536);
struct Renderer::ProjectorShadowState {
    projector_shadows::Selector selector;
    projector_shadows::AtlasSize size;
    nvrhi::TextureHandle atlas;
    nvrhi::FramebufferHandle target;
    nvrhi::BufferHandle constants;
    std::uint64_t allocation_bytes=0;
    std::optional<Clock::time_point> last;
    bool fade=true;
    std::vector<projector_shadows::Shadow> shadows; // this frame's, most important first
};
// Maps of light through the nearest avatar's hair (hair_depth.h). Each light's tile holds the nearest surface it meets
// in `depth`, drawn with the shadow pipelines, then in `density` how opaque what lies behind that is at four depths,
// drawn adding with `direct` and `indirect`. A texel each until first drawn, and kept from then on.
struct Renderer::HairDepthState {
    hair_depth::Planner planner;
    nvrhi::TextureHandle depth,density;
    nvrhi::FramebufferHandle depth_target,density_target;
    nvrhi::BufferHandle constants,caster;
    nvrhi::BindingLayoutHandle caster_layout;
    nvrhi::BindingSetHandle caster_binding;
    std::array<nvrhi::GraphicsPipelineHandle,4> direct,indirect;
    std::uint64_t allocation_bytes=0;
    std::optional<Clock::time_point> last;
    bool full=false;
};

struct Renderer::OcclusionState {
    OcclusionBuffer buffer;
    XMFLOAT4X4 view_projection{};
    bool valid=false;
    unsigned occluders=0;
    std::vector<XMFLOAT4> spheres;
    std::vector<OcclusionBuffer::Bounds> bounds;
    std::vector<std::uint32_t> sources,next_sources;
};

void Renderer::Messages::message(nvrhi::MessageSeverity severity, const char* text)
{
    std::cerr << "NVRHI: " << text << '\n';
    if (severity == nvrhi::MessageSeverity::Error || severity == nvrhi::MessageSeverity::Fatal) {
        {const std::lock_guard guard(lock);last=text ? text : "";}
        error = true;
    }
}
std::string Renderer::Messages::describe(const char* what)
{
    const std::lock_guard guard(lock);
    const bool memory=last.find("8007000E")!=std::string::npos || last.find("8007000e")!=std::string::npos;
    return last.empty() ? std::string(what) : std::string(what)+": "+(memory ? "the graphics card ran out of memory; " : "")+last;
}

void Renderer::device_failed(const char* what,HRESULT result)
{
    const HRESULT removed=native_->GetDeviceRemovedReason(),cause=FAILED(removed) ? removed : result;
    const char* why=cause==DXGI_ERROR_DEVICE_HUNG ? "the graphics driver stopped responding and Windows reset it" :
        cause==DXGI_ERROR_DEVICE_RESET ? "the graphics card was reset" :
        cause==DXGI_ERROR_DEVICE_REMOVED ? "the graphics card was removed or its driver was updated" :
        cause==DXGI_ERROR_DRIVER_INTERNAL_ERROR ? "the graphics driver failed" :
        cause==E_OUTOFMEMORY ? "the graphics card ran out of memory" : "an error";
    char code[16];std::snprintf(code,sizeof(code),"0x%08lX",static_cast<unsigned long>(cause));
    const std::string text=std::string(what)+": "+why+" ("+code+")";
    std::cerr << "Renderer: " << text << std::endl;
    throw std::runtime_error(text);
}

Renderer::Renderer(HWND window, unsigned width, unsigned height, const Scene& scene, const std::filesystem::path& metrics,
                   bool permit_tearing, std::size_t mesh_limit, bool indexed_indirect, bool shader_reload)
    : window_(window), width_(width), height_(height), mesh_limit_(mesh_limit), indexed_indirect_(indexed_indirect)
{
#if PRISM_GRAPHICS_VALIDATION
    ComPtr<ID3D12Debug> debug;
    check(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))), "D3D12 debug layer unavailable");
    debug->EnableDebugLayer();
#endif
    check(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_))), "DXGI factory creation failed");
    DXGI_ADAPTER_DESC1 description{};
    for (UINT index = 0;; ++index) {
        const HRESULT result = factory_->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter_));
        if (result == DXGI_ERROR_NOT_FOUND) break;
        check(SUCCEEDED(result) && bool(adapter_), "adapter enumeration failed");
        check(SUCCEEDED(adapter_->GetDesc1(&description)), "adapter description failed");
        if (!(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
            SUCCEEDED(D3D12CreateDevice(adapter_.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&native_)))) break;
        adapter_.Reset();
    }
    check(bool(native_), "no hardware D3D12 feature level 12.0 device");
    adapter_.As(&memory_adapter_);
    const auto dedicated=memory::video_dedicated(description.DedicatedVideoMemory);
    mesh_budget_=std::max(mesh_budget_,dedicated/4);
    texture_budget_=std::max(texture_budget_,dedicated/2);
    index_page_budget_=mesh_budget_/4;
    DXGI_QUERY_VIDEO_MEMORY_INFO scene_memory{};
    const auto scene_budget=memory_adapter_ && SUCCEEDED(memory_adapter_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&scene_memory))
        ? memory::video_budget(scene_memory.Budget) : dedicated;
    scene_table_budget_=std::max<std::uint64_t>(16ull<<20,scene_budget/32);
    scene_table_limit_=GpuVisibility::capacity_for_budget(scene_table_budget_);
    const auto capacity=std::min<std::uint64_t>(resource_slot_ceiling,std::max<std::uint64_t>(256ull<<20,dedicated)/65536);
    automatic_mesh_limit_=mesh_limit_==0;
    if(automatic_mesh_limit_)mesh_limit_=std::size_t(capacity);
    check(mesh_limit_<=resource_slot_ceiling,"mesh slots exceed D3D12 descriptor capacity");
    texture_capacity_=std::size_t(capacity);
    // Never moved: a slot may be added while a frame that reads others is being drawn (resources_).
    meshes_.reserve(resource_slot_ceiling);textures_.reserve(resource_slot_ceiling);
    BOOL tearing_supported = FALSE;
    const HRESULT tearing_query = factory_->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing_supported, sizeof(tearing_supported));
    allow_tearing_ = permit_tearing && SUCCEEDED(tearing_query) && tearing_supported;
    // DLSS frame generation: Streamline has to see the queues made (manual hooking), so on an NVIDIA GPU that can
    // generate frames they are made through its proxy of the device. Everything else uses the device as it is.
    ID3D12Device* queue_device=native_.Get();
    if(description.VendorId==0x10DE) {
        streamline_=Streamline::load(streamline_refusal_);
        if(streamline_ && streamline_->set_device(native_.Get(),description.AdapterLuid,streamline_refusal_) && streamline_->queue_device()) {
            queue_device=streamline_->queue_device();
            std::cout << "Streamline: DLSS frame generation available, up to " << streamline_->frames_max()+1 << "x" << std::endl;
        } else {streamline_.reset();std::cout << "Streamline: " << streamline_refusal_ << std::endl;}
    } else streamline_refusal_="not an NVIDIA GPU";
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    check(SUCCEEDED(queue_device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue_))), "D3D12 queue creation failed");
    check(SUCCEEDED(native_->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&present_fence_))), "present fence creation failed");
    present_event_.handle = CreateEvent(nullptr,FALSE,FALSE,nullptr);
    check(present_event_.handle != nullptr, "present event creation failed");
    nvrhi::d3d12::DeviceDesc desc;
    desc.pDevice = native_.Get();
    desc.pGraphicsCommandQueue = queue_.Get();
    queue_desc.Type=D3D12_COMMAND_LIST_TYPE_COPY;
    check(SUCCEEDED(queue_device->CreateCommandQueue(&queue_desc,IID_PPV_ARGS(&copy_queue_))),"copy queue creation failed");
    // Streamline has seen them made and keeps its proxies, which only its own swap chain is made with. Everything else,
    // DXGI's and AMD's swap chains included, takes the queues under them: DXGI faults presenting through a proxy.
    if(streamline_)for(unsigned i=0;i<2;++i) {
        auto& queue=i ? copy_queue_ : queue_;
        if(auto* base=streamline_->native(queue.Get())) {
            streamline_queues_[i]=queue;ComPtr<IUnknown> unknown;unknown.Attach(base);check(SUCCEEDED(unknown.As(&queue)),"native queue unavailable");
        }
    }
    desc.pGraphicsCommandQueue=queue_.Get();
    desc.pCopyCommandQueue=copy_queue_.Get();
    desc.errorCB = &messages_;
    desc.enableHeapDirectlyIndexed = true;
    device_ = nvrhi::d3d12::createDevice(desc);
    check(bool(device_), "NVRHI device creation failed");
#if PRISM_GRAPHICS_VALIDATION
    device_ = nvrhi::validation::createValidationLayer(device_);
    check(bool(device_), "NVRHI validation creation failed");
#endif
    // Before anything is created, so every shader and pipeline goes through the reloading device. The
    // pipelines this constructor makes are built on its workers (ShaderReload); draw waits for them, or
    // shows the loading screen.
    {
        auto options=shader_reload ? ShaderReload::development_options() : std::nullopt;
        if(options) std::cout << "Shader hot reload: watching " << options->sources.front().string() << std::endl;
        shader_reload_=std::make_unique<ShaderReload>(device_,options ? std::move(*options) : ShaderReload::Options{});
        device_=shader_reload_->device();
#if !PRISM_GRAPHICS_VALIDATION
        shader_reload_->defer_pipelines(true);
        shader_reload_->hold_build(true); // until start_pipelines
#endif
    }
    uploader_=std::make_unique<GpuUploads>(device_);
    probes_=std::make_unique<ReflectionProbes>(device_);
    make_physical_sky();
    probes_->set_physical_sky(physical_sky_->view,physical_sky_->summary);
    make_swapchain();
    make_targets();
    const auto vs = read_binary(PRISM_VS_PATH), ps = read_binary(PRISM_PS_PATH);
    vertex_shader_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex), vs.data(), vs.size());
    pixel_shader_ = device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel), ps.data(), ps.size());
    check(vertex_shader_ && pixel_shader_, "scene shader creation failed");
    const auto tone_vs=read_binary(PRISM_TONE_VS_PATH),tone_ps=read_binary(PRISM_TONE_PS_PATH);
    auto tone_vertex=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),tone_vs.data(),tone_vs.size());
    auto tone_pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),tone_ps.data(),tone_ps.size());
    tone_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(ToneConstants))));
    check(tone_vertex && tone_pixel && tone_layout_,"tone resolve shader creation failed");
    // [0] the adapted exposure, [1] how much of the tone curve to use (SL's tonemap_mix).
    exposure_value_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(8).setStructStride(4).setCanHaveUAVs(true)
        .setDebugName("adapted exposure").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    exposure_luminance_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(256*4).setStructStride(4).setCanHaveUAVs(true)
        .setDebugName("exposure luminance").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    exposure_sampler_=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    exposure_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(1))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,16)));
    const auto meter_code=read_binary(PRISM_EXPOSURE_METER_PATH),adapt_code=read_binary(PRISM_EXPOSURE_ADAPT_PATH);
    auto meter_shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),meter_code.data(),meter_code.size());
    auto adapt_shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),adapt_code.data(),adapt_code.size());
    check(exposure_value_ && exposure_luminance_ && exposure_sampler_ && exposure_layout_ && meter_shader && adapt_shader,"exposure resources unavailable");
    exposure_meter_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(meter_shader).addBindingLayout(exposure_layout_));
    exposure_adapt_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(adapt_shader).addBindingLayout(exposure_layout_));
    check(exposure_meter_ && exposure_adapt_,"exposure pipelines unavailable");
    make_tone_binding();
    const nvrhi::VertexAttributeDesc attributes[] = {
        nvrhi::VertexAttributeDesc().setName("POSITION").setFormat(nvrhi::Format::RGB32_FLOAT).setOffset(offsetof(Vertex,position)).setElementStride(sizeof(Vertex)),
        nvrhi::VertexAttributeDesc().setName("NORMAL").setFormat(nvrhi::Format::RGB32_FLOAT).setOffset(offsetof(Vertex,normal)).setElementStride(sizeof(Vertex)),
        nvrhi::VertexAttributeDesc().setName("TEXCOORD").setFormat(nvrhi::Format::RG32_FLOAT).setOffset(offsetof(Vertex,texcoord)).setElementStride(sizeof(Vertex))
    };
    input_layout_ = device_->createInputLayout(attributes, UINT(std::size(attributes)), vertex_shader_);
    auto scene_layout=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All)
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0, sizeof(Constants)))
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(1));
    for (unsigned i=0;i<6;++i) scene_layout.addItem(nvrhi::BindingLayoutItem::Texture_SRV(i));
    binding_layout_ = device_->createBindingLayout(scene_layout);
    // One sampler for all materials; duplicating it per binding exhausts D3D12's 2048-slot sampler heap.
    material_sampler_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    terrain_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(6)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0).setSize(20*terrain_set_count)));
    terrain_buffer_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(MaterialConstants)*4*terrain_set_count).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(8).setDebugName("terrain material constants"));
    check(terrain_layout_ && terrain_buffer_,"terrain bindings creation failed");
    lighting_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(1)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0).setSize(unsigned(lighting::max_projector_maps)))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(32))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(33)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(34))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(35))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(36)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(37))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(38))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(39)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(40))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(41)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(42))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(43)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(44))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(45)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(46)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(47))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(48)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(49)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(50)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(51)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(52))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::Sampler(1)).addItem(nvrhi::BindingLayoutItem::Sampler(2)));
    fog_fallback_=device_->createTexture(nvrhi::TextureDesc().setDimension(nvrhi::TextureDimension::Texture3D).setWidth(1).setHeight(1).setDepth(1)
        .setFormat(nvrhi::Format::RG16_FLOAT).setDebugName("no fog volume").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    cloud_eye_light_=device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::R16_FLOAT).setIsRenderTarget(true)
        .setDebugName("cloud light at the eye").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    skin_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Vertex).setRegisterSpace(5)
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0)).addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2)).addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(3)));
    zero_weights_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(mesh::Influence)).setCanHaveRawViews(true)
        .setDebugName("static skin binding").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
    skin_open_buffer_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCanHaveRawViews(true)
        .setDebugName("skin openness").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
    check(input_layout_ && binding_layout_ && material_sampler_layout_ && lighting_layout_ && skin_layout_ && zero_weights_ && skin_open_buffer_, "scene layout creation failed");
    gpu_skin_=std::make_unique<GpuSkinPalette>(device_);
    material_buffer_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(MaterialConstants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(131072).setDebugName("scene material constants"));
    lighting_buffer_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(LightingConstants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("scene lighting constants"));
    // Anisotropic: surfaces seen at an angle keep their detail instead of dropping to a blurrier mip.
    texture_sampler_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Wrap).setAllFilters(true).setMaxAnisotropy(16));
    // Under temporal antialiasing each frame samples a sharper mip: the jittered frames average its aliasing
    // away, where the usual mip would be softened a second time by the averaging.
    texture_sampler_taa_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Wrap).setAllFilters(true).setMaxAnisotropy(16)
        .setMipBias(taa_mip_bias));
    projector_sampler_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
    wrap_sampler_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Wrap).setAllFilters(true));
    legacy_sampler_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp)
        .setMinFilter(false).setMagFilter(true).setMipFilter(false));
    white_texture_=device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::RGBA8_UNORM).setIsTypeless(true)
        .setDebugName("white fallback").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    texture_arrival_values_.assign(texture_slot_limit,XMFLOAT2{-1e6f,0});
    texture_arrivals_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(texture_slot_limit*sizeof(XMFLOAT2)).setStructStride(sizeof(XMFLOAT2))
        .setDebugName("texture arrivals").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(texture_arrivals_),"texture arrival buffer creation failed");
    brdf_lut_=device_->createTexture(nvrhi::TextureDesc().setWidth(512).setHeight(512).setFormat(nvrhi::Format::RG16_FLOAT).setIsUAV(true)
        .setDebugName("GGX integration").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    legacy_lut_=device_->createTexture(nvrhi::TextureDesc().setWidth(1024).setHeight(256).setFormat(nvrhi::Format::R16_FLOAT).setIsUAV(true)
        .setDebugName("legacy highlight lookup").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    const auto lut_code=read_binary(PRISM_LIGHTING_LUT_PATH);
    auto lut_shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),lut_code.data(),lut_code.size());
    auto lut_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(1)));
    check(material_buffer_ && lighting_buffer_ && texture_sampler_ && texture_sampler_taa_ && projector_sampler_ && legacy_sampler_ && wrap_sampler_ && white_texture_ && brdf_lut_ && legacy_lut_ && lut_shader && lut_layout,
          "scene material resources creation failed");
    lighting_lut_pipeline_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(lut_shader).addBindingLayout(lut_layout));
    lighting_lut_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_UAV(0,brdf_lut_))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(1,legacy_lut_)),lut_layout);
    check(lighting_lut_pipeline_ && lighting_lut_binding_,"lighting lookup generation resources failed");
    light_grid_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(32*32*32*sizeof(XMUINT4)).setStructStride(sizeof(XMUINT4))
        .setCanHaveUAVs(true).setDebugName("local light cells").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    light_grid_constants_=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(LightGridConstants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("local light culling"));
    const auto grid_code=read_binary(PRISM_LIGHT_GRID_PATH);
    auto grid_shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),grid_code.data(),grid_code.size());
    auto grid_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(0)));
    check(light_grid_ && light_grid_constants_ && grid_shader && grid_layout,"light culling resources failed");
    light_grid_pipeline_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(grid_shader).addBindingLayout(grid_layout));
    light_grid_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,light_grid_constants_))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(0,light_grid_)),grid_layout);
    check(light_grid_pipeline_ && light_grid_binding_,"light culling pipeline failed");
    material_sampler_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Sampler(0,texture_sampler_)),material_sampler_layout_);
    material_sampler_binding_taa_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Sampler(0,texture_sampler_taa_)),material_sampler_layout_);
    check(material_sampler_binding_ && material_sampler_binding_taa_,"material sampler binding creation failed");
    shadows_=std::make_unique<ShadowState>();
    auto& shadow=*shadows_;
    shadow.depth=device_->createTexture(nvrhi::TextureDesc().setWidth(shadows::resolution).setHeight(shadows::resolution)
        .setArraySize(shadows::layer_count).setDimension(nvrhi::TextureDimension::Texture2DArray).setFormat(nvrhi::Format::D32)
        .setIsTypeless(true).setIsRenderTarget(true).setClearValue(nvrhi::Color(1.f)).setDebugName("sun shadow depth")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(shadow.depth),"Sun shadow texture allocation failed");
    shadow.allocation_bytes=device_->getTextureMemoryRequirements(shadow.depth).size;
    for(unsigned i=0;i<shadows::layer_count;++i) {
        shadow.targets[i]=device_->createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(nvrhi::FramebufferAttachment().setTexture(shadow.depth).setSubresources({0,1,i,1})));
        check(bool(shadow.targets[i]),"Sun shadow framebuffer failed");
    }
    shadow.receive_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(7)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::Sampler(1)).addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(3)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3)));
    // Alpha-tested casters read the caster origin in the pixel shader to recover world positions.
    shadow.view_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::AllGraphics).setRegisterSpace(7)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(1)));
    shadow.constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(shadows::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(32).setDebugName("sun shadow constants"));
    shadow.view=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(XMFLOAT4X4)+sizeof(XMFLOAT4)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(64).setDebugName("shadow caster view"));
    auto comparison=device_->createSampler(nvrhi::SamplerDesc().setReductionType(nvrhi::SamplerReductionType::Comparison)
        .setMinFilter(true).setMagFilter(true).setMipFilter(false).setAllAddressModes(nvrhi::SamplerAddressMode::Border).setBorderColor(nvrhi::Color(1.f)));
    // Raw depths for the soft shadow blocker search; outside the map nothing blocks.
    shadow.point=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(false).setAllAddressModes(nvrhi::SamplerAddressMode::Border).setBorderColor(nvrhi::Color(1.f)));
    check(shadow.receive_layout && shadow.view_layout && shadow.constants && shadow.view && comparison && shadow.point,"Sun shadow bindings unavailable");
    shadow.comparison=comparison;
    projector_shadows_=std::make_unique<ProjectorShadowState>();
    projector_shadows_->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(ProjectorShadowConstants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(32).setDebugName("projector shadow constants"));
    check(bool(projector_shadows_->constants),"Projector shadow constants unavailable");
    hair_depth_=std::make_unique<HairDepthState>();
    {
        auto& hair=*hair_depth_;
        hair.constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(hair_depth::Constants)).setIsConstantBuffer(true)
            .setIsVolatile(true).setMaxVersions(32).setDebugName("hair depth constants"));
        hair.caster=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(XMFLOAT4)).setIsConstantBuffer(true)
            .setIsVolatile(true).setMaxVersions(64).setDebugName("hair depth tile"));
        // The density pass reads the depth pass's tile (scene.hlsl ps_hair_density).
        hair.caster_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(11)
            .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)));
        check(hair.constants && hair.caster && hair.caster_layout,"Hair depth bindings unavailable");
        make_hair_depth_atlas(false);
    }
    // A placeholder until projector shadows are on; it also makes the receive binding.
    make_projector_atlas(16,16);
    shadow.view_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(1,shadow.view)),shadow.view_layout);
    check(shadow.receive_binding && shadow.view_binding,"Sun shadow binding creation failed");
    nvrhi::RenderState render_state;
    render_state.rasterState.setCullNone().setFrontCounterClockwise(true).enableDepthClip();
    render_state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Less);
    pipeline_ = device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel_shader_).setRenderState(render_state).addBindingLayout(binding_layout_).addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),
        framebuffers_[0]->getFramebufferInfo());
    hdr_pipeline_ = device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel_shader_).setRenderState(render_state).addBindingLayout(binding_layout_).addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),
        hdr_framebuffer_->getFramebufferInfo());
    // Cubemap faces use the D3D cube orientation (LH), reversing screen winding relative to the main RH camera.
    auto probe_state=render_state; probe_state.rasterState.setFrontCounterClockwise(false);
    probe_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel_shader_).setRenderState(probe_state).addBindingLayout(binding_layout_)
        .addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),hdr_framebuffer_->getFramebufferInfo());
    render_state.depthStencilState.disableDepthWrite();
    render_state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
        .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
    blend_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel_shader_).setRenderState(render_state).addBindingLayout(binding_layout_).addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),
        framebuffers_[0]->getFramebufferInfo());
    hdr_blend_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel_shader_).setRenderState(render_state).addBindingLayout(binding_layout_).addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),
        hdr_framebuffer_->getFramebufferInfo());
    probe_state=render_state; probe_state.rasterState.setFrontCounterClockwise(false);
    probe_blend_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel_shader_).setRenderState(probe_state).addBindingLayout(binding_layout_)
        .addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),hdr_framebuffer_->getFramebufferInfo());
    check(probe_pipeline_ && probe_blend_pipeline_,"Reflection capture pipelines creation failed");
    nvrhi::RenderState tone_state; tone_state.rasterState.setCullNone().enableDepthClip();
    tone_state.depthStencilState.disableDepthTest().disableDepthWrite();
    tone_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(tone_vertex).setPixelShader(tone_pixel)
        .setRenderState(tone_state).addBindingLayout(tone_layout_),framebuffers_[0]->getFramebufferInfo());
    check(pipeline_ && blend_pipeline_ && hdr_pipeline_ && hdr_blend_pipeline_ && tone_pipeline_, "scene pipeline creation failed");
    // The main view keeps face glow in the alpha of the HDR scene target (shaders/scene.hlsl,
    // surface_glow). Opaque faces write their own; blended faces only cover what is behind them
    // here, and add theirs through the transparency lists.
    const auto glow_pipelines=[&](nvrhi::GraphicsPipelineHandle& opaque,nvrhi::GraphicsPipelineHandle& blend,const char* name) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("glow_")+name+"_ps.dxil")).string().c_str());
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),bytes.data(),bytes.size());
        auto desc=opaque->getDesc();desc.setPixelShader(shader);
        opaque=device_->createGraphicsPipeline(desc,hdr_framebuffer_->getFramebufferInfo());
        desc=blend->getDesc();desc.renderState.blendState.targets[0].setSrcBlendAlpha(nvrhi::BlendFactor::Zero);
        blend=device_->createGraphicsPipeline(desc,hdr_framebuffer_->getFramebufferInfo());
        check(shader && opaque && blend,"Glow pipeline creation failed");
    };
    glow_pipelines(hdr_pipeline_,hdr_blend_pipeline_,"direct");
    // The main view's opaque faces without temporal antialiasing or skin also write the normal they were lit with.
    const auto normal_pipeline=[&](const nvrhi::GraphicsPipelineHandle& opaque,const char* name) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("normal_")+name+"_ps.dxil")).string().c_str());
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),bytes.data(),bytes.size());
        auto desc=opaque->getDesc();desc.setPixelShader(shader);
        auto result=device_->createGraphicsPipeline(desc,normal_framebuffer_->getFramebufferInfo());
        check(shader && result,"Lit normal pipeline creation failed");
        return result;
    };
    normal_pipeline_=normal_pipeline(hdr_pipeline_,"direct");
    for (auto& frame : frames_) {
        frame.commands = upload_commands(device_);
        frame.done = device_->createEventQuery();
        check(frame.commands && frame.done, "frame resource creation failed");
    }
    if (indexed_indirect_) {
        indirect_=std::make_unique<IndirectState>(); auto& state=*indirect_;
        state.visibility=std::make_unique<GpuVisibility>(device_);
        state.draws=RetainedTable<indirect::Draw>(scene_table_limit_);
        state.objects=RetainedTable<indirect::Object>(scene_table_limit_);
        state.material_values=RetainedTable<indirect::Material>(scene_table_limit_);
        const D3D12_INDIRECT_ARGUMENT_DESC arguments[]={{D3D12_INDIRECT_ARGUMENT_TYPE_INDEX_BUFFER_VIEW},
                                                       {D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED}};
        const D3D12_COMMAND_SIGNATURE_DESC signature{sizeof(indirect::PageArguments),2,arguments,0};
        check(SUCCEEDED(native_->CreateCommandSignature(&signature,nullptr,IID_PPV_ARGS(&state.page_signature))),
              "cross-page indirect signature creation failed");
        // Already-batched geometry needs no per-draw IBV update; keep the same argument stride.
        const D3D12_COMMAND_SIGNATURE_DESC fixed_signature{sizeof(indirect::PageArguments),1,arguments+1,0};
        check(SUCCEEDED(native_->CreateCommandSignature(&fixed_signature,nullptr,IID_PPV_ARGS(&state.fixed_page_signature))),
              "fixed-page indirect signature creation failed");
        const auto indirect_vs=read_binary(PRISM_INDIRECT_VS_PATH),indirect_ps=read_binary(PRISM_INDIRECT_PS_PATH),indirect_cs=read_binary(PRISM_INDIRECT_CULL_PATH);
        state.vs=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),indirect_vs.data(),indirect_vs.size());
        state.ps=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),indirect_ps.data(),indirect_ps.size());
        state.cs=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),indirect_cs.data(),indirect_cs.size());
        const auto draw_index=nvrhi::VertexAttributeDesc().setName("DRAWRECORD").setFormat(nvrhi::Format::R32_UINT)
            .setElementStride(sizeof(std::uint32_t)).setIsInstanced(true);
        state.input=device_->createInputLayout(&draw_index,1,state.vs);
        auto table_layout=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All).setRegisterSpace(2)
            .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1))
            .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2)).addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0))
            .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(3));
        state.graphics_layout=device_->createBindingLayout(table_layout);
        table_layout.addItem(nvrhi::BindingLayoutItem::PushConstants(1,sizeof(std::uint32_t)));
        state.hud_layout=device_->createBindingLayout(table_layout);
        state.cull_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
            .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1))
            .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2)).addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(0))
            .addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(1)).addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)));
        state.vertex_layout=device_->createBindlessLayout(nvrhi::BindlessLayoutDesc().setVisibility(nvrhi::ShaderType::Vertex)
            .setMaxCapacity(2*resource_slot_ceiling+1).addRegisterSpace(nvrhi::BindingLayoutItem::RawBuffer_SRV(3)));
        state.texture_layout=device_->createBindlessLayout(nvrhi::BindlessLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
            .setMaxCapacity(texture_descriptor_count).addRegisterSpace(nvrhi::BindingLayoutItem::Texture_SRV(4)));
        check(state.vs && state.ps && state.cs && state.input && state.graphics_layout && state.hud_layout && state.cull_layout && state.vertex_layout && state.texture_layout,
              "indexed indirect layouts unavailable");
        auto opaque_state=render_state; opaque_state.depthStencilState.enableDepthWrite(); opaque_state.blendState.targets[0].disableBlend();
        const auto graphics_desc=nvrhi::GraphicsPipelineDesc().setInputLayout(state.input).setVertexShader(state.vs).setPixelShader(state.ps)
            .setRenderState(opaque_state).addBindingLayout(state.graphics_layout).addBindingLayout(lighting_layout_)
            .addBindingLayout(state.vertex_layout).addBindingLayout(state.texture_layout).addBindingLayout(skin_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout);
        state.pipeline=device_->createGraphicsPipeline(graphics_desc,framebuffers_[0]->getFramebufferInfo());
        state.hdr_pipeline=device_->createGraphicsPipeline(graphics_desc,hdr_framebuffer_->getFramebufferInfo());
        auto blend_desc=graphics_desc;blend_desc.renderState=render_state;
        state.blend_pipeline=device_->createGraphicsPipeline(blend_desc,framebuffers_[0]->getFramebufferInfo());
        state.hdr_blend_pipeline=device_->createGraphicsPipeline(blend_desc,hdr_framebuffer_->getFramebufferInfo());
        auto probe_desc=graphics_desc;probe_desc.renderState.rasterState.setFrontCounterClockwise(false);
        state.probe_pipeline=device_->createGraphicsPipeline(probe_desc,hdr_framebuffer_->getFramebufferInfo());
        probe_desc=blend_desc;probe_desc.renderState.rasterState.setFrontCounterClockwise(false);
        state.probe_blend_pipeline=device_->createGraphicsPipeline(probe_desc,hdr_framebuffer_->getFramebufferInfo());
        state.cull_pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(state.cs).addBindingLayout(state.cull_layout));
        check(state.pipeline && state.hdr_pipeline && state.blend_pipeline && state.hdr_blend_pipeline && state.probe_pipeline &&
              state.probe_blend_pipeline && state.cull_pipeline,"indexed indirect pipeline unavailable");
        glow_pipelines(state.hdr_pipeline,state.hdr_blend_pipeline,"indirect");
        state.normal_pipeline=normal_pipeline(state.hdr_pipeline,"indirect");
        for (auto& slot:state.slots) {
            slot.vertices=device_->createDescriptorTable(state.vertex_layout);
            slot.textures=device_->createDescriptorTable(state.texture_layout);
            check(slot.vertices && slot.textures,"indexed indirect descriptor tables unavailable");
            device_->resizeDescriptorTable(slot.vertices,2*resource_slot_ceiling+1);
            device_->resizeDescriptorTable(slot.textures,texture_descriptor_count);
            slot.vertex_written.assign(2*resource_slot_ceiling+1,no_texture);
            slot.texture_written.assign(texture_descriptor_count,no_texture);
        }
    }
    make_shadow_pipelines();
#if !PRISM_GRAPHICS_VALIDATION
    warm_pipelines();  // its token-sized targets are not what the validation layer accepts
#endif
    shader_reload_->defer_pipelines(false);
    for (const auto& mesh : scene.meshes) check(bool(add_mesh(mesh)), "initial scene exceeds bounded upload queue");
    update_texture_budget();
    if (!metrics.empty()) {
        metrics_file_.open(metrics);
        check(bool(metrics_file_), "cannot open metrics output");
        metrics_file_ << "frame,frame_interval_ms,cpu_record_ms,cpu_submit_ms,cpu_present_ms,frame_slot_wait_ms,completion_cpu_ms,gpu_scene_ms,draws,meshes,logical_mesh_bytes,upload_bytes,upload_pool_bytes,retired_meshes,in_flight,viewport_width,viewport_height,foreground,visible,sync_interval,tearing,present_status,video_memory_sampled,video_local_usage_bytes,video_local_budget_bytes,ui_update_ms,gpu_ui_ms,gpu_blur_ms,ui_draws,ui_scene_logical_bytes,ui_blur_logical_bytes,texture_staging_reserved_bytes,material_constant_bytes,scene_update_ms,ready_meshes,ready_textures,hdr_scene_logical_bytes,light_constant_bytes,cpu_renderer_pre_present_ms,app_timing_valid,cpu_app_prepare_ms,cpu_pre_present_ms,capture_frame,interval_after_capture,gpu_renderer_ms,index_page_copy_bytes,index_page_allocation_bytes,indirect_candidates,indirect_nonzero,indirect_visible_sampled,indirect_batches,opaque_direct_fallbacks,transparent_direct_draws,indirect_descriptor_updates,indirect_table_upload_bytes,indirect_table_logical_bytes,indirect_descriptor_capacity,indirect_descriptor_payload_bytes,skin_palette_bytes,skin_weight_bytes,skin_draws,invalid_skin_instances,morph_parameter_bytes\n";
    }
    std::wcout << L"Adapter: " << description.Description << L'\n';
    std::cout << "Tearing supported: " << (SUCCEEDED(tearing_query) && tearing_supported)
              << "; enabled: " << allow_tearing_ << '\n';
}

void Renderer::make_shadow_pipelines() {
    const char* vertices[2][2]={{PRISM_SHADOW_DIRECT_OPAQUE_VS_PATH,PRISM_SHADOW_DIRECT_MASK_VS_PATH},
                              {PRISM_SHADOW_INDIRECT_OPAQUE_VS_PATH,PRISM_SHADOW_INDIRECT_MASK_VS_PATH}};
    const char* pixels[2]={PRISM_SHADOW_DIRECT_MASK_PS_PATH,PRISM_SHADOW_INDIRECT_MASK_PS_PATH};
    for(unsigned indirect=0;indirect<=unsigned(bool(indirect_));++indirect)for(unsigned masked=0;masked<2;++masked) {
        const auto vs_bytes=read_binary(vertices[indirect][masked]);
        auto vs=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),vs_bytes.data(),vs_bytes.size());
        nvrhi::ShaderHandle ps;
        if(masked) {const auto bytes=read_binary(pixels[indirect]);ps=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),bytes.data(),bytes.size());}
        for(unsigned two_sided=0;two_sided<2;++two_sided) {
            nvrhi::RenderState state;
            state.rasterState.setCullMode(two_sided ? nvrhi::RasterCullMode::None : nvrhi::RasterCullMode::Back)
                .setFrontCounterClockwise(true).enableDepthClip().setDepthBias(1).setSlopeScaleDepthBias(1.5f);
            state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Less);
            auto desc=nvrhi::GraphicsPipelineDesc().setInputLayout(indirect ? indirect_->input.Get() : input_layout_.Get())
                .setVertexShader(vs).setPixelShader(ps).setRenderState(state);
            if(indirect)desc.addBindingLayout(indirect_->graphics_layout).addBindingLayout(indirect_->vertex_layout)
                .addBindingLayout(indirect_->texture_layout).addBindingLayout(skin_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->view_layout);
            else desc.addBindingLayout(binding_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_);
            auto& pipeline=(indirect ? shadows_->indirect : shadows_->direct)[masked*2+two_sided];
            pipeline=device_->createGraphicsPipeline(desc,shadows_->targets[0]->getFramebufferInfo());
            check(bool(pipeline),"Sun shadow pipeline creation failed");
        }
    }
    // Hair depth tiles' density: the same casters, adding into the colour target, with the depth pass's tile to read.
    const char* densities[2][2]={{PRISM_HAIR_DENSITY_DIRECT_OPAQUE_PS_PATH,PRISM_HAIR_DENSITY_DIRECT_MASK_PS_PATH},
                                 {PRISM_HAIR_DENSITY_INDIRECT_OPAQUE_PS_PATH,PRISM_HAIR_DENSITY_INDIRECT_MASK_PS_PATH}};
    auto& hair=*hair_depth_;
    for(unsigned indirect=0;indirect<=unsigned(bool(indirect_));++indirect)for(unsigned masked=0;masked<2;++masked) {
        const auto vs_bytes=read_binary(vertices[indirect][masked]),ps_bytes=read_binary(densities[indirect][masked]);
        auto vs=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),vs_bytes.data(),vs_bytes.size());
        auto ps=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),ps_bytes.data(),ps_bytes.size());
        for(unsigned two_sided=0;two_sided<2;++two_sided) {
            nvrhi::RenderState state;
            state.rasterState.setCullMode(two_sided ? nvrhi::RasterCullMode::None : nvrhi::RasterCullMode::Back).setFrontCounterClockwise(true).enableDepthClip();
            state.depthStencilState.disableDepthTest().disableDepthWrite();
            state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::One)
                .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::One);
            auto desc=nvrhi::GraphicsPipelineDesc().setInputLayout(indirect ? indirect_->input.Get() : input_layout_.Get())
                .setVertexShader(vs).setPixelShader(ps).setRenderState(state);
            if(indirect)desc.addBindingLayout(indirect_->graphics_layout).addBindingLayout(indirect_->vertex_layout)
                .addBindingLayout(indirect_->texture_layout).addBindingLayout(skin_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->view_layout);
            else desc.addBindingLayout(binding_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_).addBindingLayout(terrain_layout_);
            desc.addBindingLayout(hair.caster_layout);
            auto& pipeline=(indirect ? hair.indirect : hair.direct)[masked*2+two_sided];
            pipeline=device_->createGraphicsPipeline(desc,hair.density_target->getFramebufferInfo());
            check(bool(pipeline),"Hair density pipeline creation failed");
        }
    }
}

void Renderer::make_ui_target()
{
    if (ui_scene_) return;
    ui_scene_ = device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA8_UNORM).setIsTypeless(true)
        .setIsRenderTarget(true).setDebugName("UI scene").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    check(bool(ui_scene_), "UI scene allocation failed");
    ui_scene_framebuffer_ = device_->createFramebuffer(nvrhi::FramebufferDesc()
        .addColorAttachment(nvrhi::FramebufferAttachment().setTexture(ui_scene_).setFormat(nvrhi::Format::SRGBA8_UNORM)).setDepthAttachment(display_depth()));
    check(bool(ui_scene_framebuffer_), "UI scene framebuffer creation failed");
}

void Renderer::water_terrain(const MeshData& mesh) {std::lock_guard lock(resources_);water_changes_.emplace_back(mesh);}
void Renderer::clear_water_terrain() {std::lock_guard lock(resources_);water_changes_.emplace_back();}

Renderer::~Renderer()
{
    if (device_ && !finished_) {
        try { finish(); } catch (...) { }
    }
}

void Renderer::make_targets()
{
    auto back_desc = nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA8_UNORM).setIsTypeless(true)
        .setIsRenderTarget(true).setDebugName("swapchain").enableAutomaticStateTracking(nvrhi::ResourceStates::Present);
    // Under HDR output the frame is drawn as before to one standard picture, and the swap chain's scRGB or HDR10 buffers are made from it.
    nvrhi::TextureHandle picture;
    if(hdr_on_) {
        back_desc.setFormat(hdr10_ ? nvrhi::Format::R10G10B10A2_UNORM : nvrhi::Format::RGBA16_FLOAT).setIsTypeless(false);
        picture=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA8_UNORM).setIsTypeless(true)
            .setIsRenderTarget(true).setDebugName("standard picture").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
        check(bool(picture),"standard picture allocation failed");
    }
    for (UINT i = 0; i < backbuffers_.size(); ++i) {
        ComPtr<ID3D12Resource> resource;
        check(SUCCEEDED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&resource))), "swapchain buffer unavailable");
        auto buffer = device_->createHandleForNativeTexture(nvrhi::ObjectTypes::D3D12_Resource, resource.Get(), back_desc);
        check(bool(buffer), "swapchain wrapper creation failed");
        if(hdr_on_) {swap_buffers_[i]=buffer;backbuffers_[i]=picture;}
        else backbuffers_[i]=buffer;
    }
    scene_width_=std::max(1u,unsigned(std::lround(float(width_)*resolution_scale_)));
    scene_height_=std::max(1u,unsigned(std::lround(float(height_)*resolution_scale_)));
    auto depth_desc = nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::D32S8)
        .setIsRenderTarget(true).setClearValue(nvrhi::Color(1.f,0.f,0.f,0.f))
        .setDebugName("depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite);
    depth_camera_.reset();
    depth_ = device_->createTexture(depth_desc);
    check(bool(depth_), "depth texture creation failed");
    display_depth_=nullptr;
    if(scene_width_!=width_ || scene_height_!=height_) {
        display_depth_=device_->createTexture(nvrhi::TextureDesc(depth_desc).setWidth(width_).setHeight(height_).setDebugName("display depth"));
        check(bool(display_depth_),"display depth creation failed");
    }
    hdr_scene_=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::RGBA16_FLOAT)
        .setIsRenderTarget(true).setDebugName("HDR scene").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    check(bool(hdr_scene_),"HDR scene allocation failed");
    hdr_framebuffer_=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).setDepthAttachment(depth_));
    check(bool(hdr_framebuffer_),"HDR framebuffer creation failed");
    shading_normal_=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R32_UINT)
        .setIsRenderTarget(true).setDebugName("lit normals").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    check(bool(shading_normal_),"Lit normal allocation failed");
    normal_framebuffer_=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).addColorAttachment(shading_normal_).setDepthAttachment(depth_));
    check(bool(normal_framebuffer_),"Lit normal framebuffer creation failed");
    for (UINT i = 0; i < framebuffers_.size(); ++i) {
        framebuffers_[i] = device_->createFramebuffer(nvrhi::FramebufferDesc()
            .addColorAttachment(nvrhi::FramebufferAttachment().setTexture(backbuffers_[i]).setFormat(nvrhi::Format::SRGBA8_UNORM)).setDepthAttachment(display_depth()));
        check(bool(framebuffers_[i]), "framebuffer creation failed");
    }
    if (tone_layout_) make_tone_binding();
    if (hdr_on_ && tone_pipeline_) make_hdr_output();
}

// Makes the bloom pipelines once and the pyramid for the current size.
void Renderer::make_bloom() {
    if(!bloom_) {
        auto bloom=std::make_unique<Bloom>();
        const auto shader=[&](const char* name,nvrhi::ShaderType type) {
            const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("bloom_")+name+".dxil")).string().c_str());
            auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
            check(bool(result),"Bloom shader creation failed");
            return result;
        };
        bloom->vertex=shader("vs",nvrhi::ShaderType::Vertex);bloom->prefilter_shader=shader("prefilter",nvrhi::ShaderType::Pixel);
        bloom->down_shader=shader("down",nvrhi::ShaderType::Pixel);bloom->up_shader=shader("up",nvrhi::ShaderType::Pixel);
        bloom->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
            .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
            .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(Bloom::Parameters))));
        bloom->sampler=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
        bloom->flare_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(2))
            .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(3)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
            .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(Bloom::Flare))));
        bloom->flare_vertex=shader("flare_vs",nvrhi::ShaderType::Vertex);bloom->flare_shader=shader("flare_ps",nvrhi::ShaderType::Pixel);
        check(bloom->layout && bloom->sampler && bloom->flare_layout,"Bloom bindings unavailable");
        bloom_=std::move(bloom);
    }
    auto& bloom=*bloom_;
    bloom.levels.clear();
    unsigned width=std::max(1u,width_/2),height=std::max(1u,height_/2);
    for(unsigned i=0;i<Bloom::level_limit;++i) {
        Bloom::Level level;level.width=width;level.height=height;
        level.texture=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(nvrhi::Format::R11G11B10_FLOAT)
            .setIsRenderTarget(true).setDebugName("bloom level").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(level.texture),"Bloom level allocation failed");
        level.target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(level.texture));
        level.source=bloom.bind(device_,level.texture,level.texture,exposure_value_);
        check(level.target && level.source,"Bloom level bindings unavailable");
        bloom.levels.push_back(std::move(level));
        if(width<=8 || height<=8)break;
        width=(width+1)/2;height=(height+1)/2;
    }
    if(!bloom.prefilter) {
        nvrhi::RenderState state;state.rasterState.setCullNone().enableDepthClip();
        state.depthStencilState.disableDepthTest().disableDepthWrite();
        const auto info=bloom.levels[0].target->getFramebufferInfo();
        auto desc=nvrhi::GraphicsPipelineDesc().setVertexShader(bloom.vertex).setRenderState(state).addBindingLayout(bloom.layout);
        bloom.prefilter=device_->createGraphicsPipeline(desc.setPixelShader(bloom.prefilter_shader),info);
        bloom.down=device_->createGraphicsPipeline(desc.setPixelShader(bloom.down_shader),info);
        // Going back up, each level takes a share of the wider one: the shader returns that share as alpha.
        state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
            .setSrcBlendAlpha(nvrhi::BlendFactor::Zero).setDestBlendAlpha(nvrhi::BlendFactor::One);
        bloom.up=device_->createGraphicsPipeline(desc.setPixelShader(bloom.up_shader).setRenderState(state),info);
        state.blendState.targets[0].setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::One);
        bloom.flare=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(bloom.flare_vertex).setPixelShader(bloom.flare_shader)
            .setRenderState(state).addBindingLayout(bloom.flare_layout),info);
        check(bloom.prefilter && bloom.down && bloom.up && bloom.flare,"Bloom pipelines unavailable");
    }
    bloom.scene=bloom.bind(device_,hdr_scene_,hdr_scene_,exposure_value_);
    check(bool(bloom.scene),"Bloom scene binding unavailable");
}

// The sun's lens flare (shaders/sun_flare.hlsl): only for a sun that is in the view, the one the sky names a texture for
// (sky_bodies.hlsl) or the physical sky's own glow, which shows without one.
void Renderer::draw_sun_flare(nvrhi::ICommandList* commands,const FrameLighting& lighting,const XMMATRIX& relative_view_projection,
    const XMMATRIX& projection,nvrhi::ITexture* depth) {
    const auto& a=lighting.environment.atmosphere;const auto handle=lighting.sky_textures[0];
    if(!lighting.sun_flare.enabled || !a.enabled || !(a.sun_body.y>0))return;
    auto* const sun=handle!=no_texture && texture_ready(handle) ? textures_[std::uint32_t(handle)].texture->texture.Get() : nullptr;
    if(!sun && !a.physical)return;
    XMFLOAT4 clip;XMStoreFloat4(&clip,XMVector4Transform(XMVectorSet(a.sun_body.x*1000,a.sun_body.y*1000,a.sun_body.z*1000,1),relative_view_projection));
    if(!(clip.w>0))return;
    const auto settings=bounded_sun_flare_settings(lighting.sun_flare);
    const float size=.05f*a.sun_scale; // as the disc is drawn
    Bloom::Flare flare{{.5f+.5f*clip.x/clip.w,.5f-.5f*clip.y/clip.w},{.5f*size*XMVectorGetX(projection.r[0]),.5f*size*XMVectorGetY(projection.r[1])},{},
        settings.rays,settings.ghosts,float(width_)/float(height_),a.physical ? 1.f : 0.f};
    if(!(std::abs(flare.sun.x-.5f)<.5f+flare.extent.x && std::abs(flare.sun.y-.5f)<.5f+flare.extent.y))return;
    // The sunlight's own colour, paler. Second Life's flat clouds leave no picture of what they cover: there the flare is
    // dimmed by how much of the sky they do.
    const auto& c=lighting.environment.sun_color;const float most=std::max({c.x,c.y,c.z});
    if(!(most>0) || !is_finite(most))return;
    auto* const clouds=volumetric_clouds();
    const float cover=lighting.clouds.mode==CloudMode::flat ? std::clamp(lighting.clouds.cover,0.f,1.f) : 0.f;
    const float strength=settings.strength*std::min(most/.12f,1.f)*(1-.8f*cover);
    flare.color={strength*std::lerp(1.f,c.x/most,.75f),strength*std::lerp(1.f,c.y/most,.75f),strength*std::lerp(1.f,c.z/most,.75f)};
    const auto binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,depth))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(1,clouds ? clouds : white_texture_.Get()))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(2,sun ? sun : white_texture_.Get(),sampled_format(sun ? sun : white_texture_.Get(),true))).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(3,exposure_value_))
        .addItem(nvrhi::BindingSetItem::Sampler(0,bloom_->sampler)).addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(flare))),bloom_->flare_layout);
    check(bool(binding),"Sun flare binding unavailable");
    const auto& target=bloom_->levels[0];
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(bloom_->flare).setFramebuffer(target.target)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(target.width),float(target.height)))).addBindingSet(binding));
    commands->setPushConstants(&flare,sizeof(flare));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}

void Renderer::make_ambient_occlusion() {
    auto state=std::make_unique<AmbientOcclusion>();
    const auto pipeline=[&](const char* name,const nvrhi::BindingLayoutHandle& layout) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("ambient_occlusion_")+name+".dxil")).string().c_str());
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
        check(bool(shader),"Ambient occlusion shader creation failed");
        auto result=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layout));
        check(bool(result),"Ambient occlusion pipeline creation failed");
        return result;
    };
    const auto texture=[&](nvrhi::Format format,const char* name,unsigned mips=1) {
        auto result=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(format).setMipLevels(mips)
            .setIsUAV(true).setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(result),"Ambient occlusion texture allocation failed");
        return result;
    };
    state->mips=std::min<unsigned>(AmbientOcclusion::mip_limit,unsigned(std::bit_width(std::max(scene_width_,scene_height_))));
    state->view_depth=texture(nvrhi::Format::R32_FLOAT,"ambient occlusion view depth",state->mips);
    state->working[0]=texture(nvrhi::Format::R8_UNORM,"ambient occlusion working");
    state->working[1]=texture(nvrhi::Format::R8_UNORM,"ambient occlusion working");
    state->edges=texture(nvrhi::Format::R8_UNORM,"ambient occlusion edges");
    state->result=texture(nvrhi::Format::RG16_FLOAT,"ambient occlusion");
    // Depth samples are read exactly as stored; filtering would invent surfaces between two depths.
    const auto sampler=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(false).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    const auto constants=nvrhi::BindingLayoutItem::PushConstants(0,sizeof(AmbientOcclusion::Parameters));
    auto prefilter_desc=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(constants);
    for(unsigned i=0;i<AmbientOcclusion::mip_limit;++i)prefilter_desc.addItem(nvrhi::BindingLayoutItem::Texture_UAV(i));
    const auto prefilter_layout=device_->createBindingLayout(prefilter_desc);
    const auto occlusion_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(1)).addItem(constants));
    const auto denoise_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(constants));
    check(sampler && prefilter_layout && occlusion_layout && denoise_layout,"Ambient occlusion layouts unavailable");
    state->prefilter=pipeline("prefilter",prefilter_layout);state->occlusion=pipeline("occlusion",occlusion_layout);
    state->denoise=pipeline("denoise",denoise_layout);state->denoise_final=pipeline("denoise_final",denoise_layout);
    const auto push=nvrhi::BindingSetItem::PushConstants(0,sizeof(AmbientOcclusion::Parameters));
    auto prefilter_binding=nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,depth_)).addItem(push);
    // A scene too small for every level writes the last one more than once.
    for(unsigned i=0;i<AmbientOcclusion::mip_limit;++i)prefilter_binding.addItem(nvrhi::BindingSetItem::Texture_UAV(i,state->view_depth,
        nvrhi::Format::UNKNOWN,nvrhi::TextureSubresourceSet(std::min(i,state->mips-1),1,0,1)));
    state->prefilter_binding=device_->createBindingSet(prefilter_binding,prefilter_layout);
    state->occlusion_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,state->view_depth))
        .addItem(nvrhi::BindingSetItem::Sampler(0,sampler)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,state->working[0]))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(1,state->edges)).addItem(push),occlusion_layout);
    for(unsigned i=0;i<2;++i) {
        const auto blur=[&](nvrhi::ITexture* target) {
            return device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,state->working[i]))
                .addItem(nvrhi::BindingSetItem::Texture_SRV(1,state->edges)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,state->view_depth))
                .addItem(nvrhi::BindingSetItem::Texture_UAV(0,target)).addItem(push),denoise_layout);
        };
        state->denoise_binding[i]=blur(state->working[1-i]);state->final_binding[i]=blur(state->result);
        check(state->denoise_binding[i] && state->final_binding[i],"Ambient occlusion blur bindings unavailable");
    }
    check(state->prefilter_binding && state->occlusion_binding,"Ambient occlusion bindings unavailable");
    ambient_occlusion_=std::move(state);
}

void Renderer::make_contact_shadows() {
    auto state=std::make_unique<ContactShadows>();
    const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/"contact_shadows.dxil").string().c_str());
    auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
    const auto layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(1))
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(1)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(ContactShadows::Parameters))));
    // The march gathers the four depths about each sample.
    const auto sampler=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(false).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    check(shader && layout && sampler,"Contact shadow shader unavailable");
    state->pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layout));
    state->result=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::RG16_FLOAT)
        .setIsUAV(true).setDebugName("contact shadows").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->projectors=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::RGBA8_UNORM)
        .setIsUAV(true).setDebugName("projector contact shadows").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(ContactShadows::Projectors)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(32).setDebugName("contact shadow projectors"));
    check(state->pipeline && state->result && state->projectors && state->constants,"Contact shadow resources unavailable");
    state->binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,depth_))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(0,state->result)).addItem(nvrhi::BindingSetItem::Texture_UAV(1,state->projectors))
        .addItem(nvrhi::BindingSetItem::ConstantBuffer(1,state->constants)).addItem(nvrhi::BindingSetItem::Sampler(0,sampler))
        .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(ContactShadows::Parameters))),layout);
    check(bool(state->binding),"Contact shadow bindings unavailable");
    contact_shadows_=std::move(state);
}

void Renderer::make_swapchain() {
    DXGI_SWAP_CHAIN_DESC1 desc{};
    hdr10_=hdr_on_ && dlssg_frames_;
    desc.Width=width_;desc.Height=height_;desc.Format=swap_format();desc.SampleDesc.Count=1;
    desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=UINT(backbuffers_.size());
    desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;desc.Flags=allow_tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if(frame_generation_on_) {
        // Either half refused leaves the window DXGI's swap chain, as with frame generation off.
        auto swap=frame_generation_->create_swapchain(window_,desc,factory_.Get(),queue_.Get());
        if(swap && frame_generation_->create_context(native_.Get(),width_,height_,hdr_on_)) {
            swapchain_=swap;
            std::cout << "Frame generation: on, " << frame_generation_->describe() << std::endl;
        } else {
            if(swap)frame_generation_->destroy(swap.Get());
            frame_generation_on_=false;
        }
    }
    if(dlssg_frames_) {
        // Loaded only for this swap chain, which Streamline makes and presents through (doc/dlss.md).
        streamline_->set_generation_loaded(true);
        swapchain_=streamline_->create_swapchain(factory_.Get(),streamline_queues_[0] ? streamline_queues_[0].Get() : queue_.Get(),window_,desc);
        if(swapchain_) {
            streamline_->set_low_latency(true);
            std::cout << "Frame generation: on, NVIDIA DLSS " << dlssg_frames_+1 << "x" << std::endl;
        } else {
            streamline_->set_generation_loaded(false);dlssg_frames_=0;hdr10_=false;desc.Format=swap_format();
            std::cout << "Frame generation: Streamline refused its swap chain" << std::endl;
        }
    }
    if(!swapchain_) {
        ComPtr<IDXGISwapChain1> swap;
        check(SUCCEEDED(factory_->CreateSwapChainForHwnd(queue_.Get(),window_,&desc,nullptr,nullptr,&swap)),"swapchain creation failed");
        check(SUCCEEDED(swap.As(&swapchain_)),"swapchain interface unavailable");
    }
    if(hdr_on_) {
        // scRGB: linear, sRGB's primaries, 1 at 80 nits. HDR10: PQ, BT.2020's primaries.
        const auto space=hdr10_ ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
        UINT support=0;
        if(FAILED(swapchain_->CheckColorSpaceSupport(space,&support)) || !(support&DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)
           || FAILED(swapchain_->SetColorSpace1(space))) {
            // HDR's buffers shown as standard colour would look wrong: this swap chain goes, and a standard one is made.
            std::cout << "HDR: the swap chain refused " << (hdr10_ ? "HDR10" : "scRGB") << "; output stays standard" << std::endl;
            if(frame_generation_on_)frame_generation_->destroy(swapchain_.Get());
            if(dlssg_frames_)streamline_->generate(nullptr,0);
            swapchain_=nullptr;
            if(dlssg_frames_) {streamline_->set_low_latency(false);streamline_->set_generation_loaded(false);}
            hdr_refused_=true;hdr_on_=false;
            make_swapchain();
            return;
        }
    }
    factory_->MakeWindowAssociation(window_,DXGI_MWA_NO_ALT_ENTER);
}

void Renderer::set_frame_generation(bool enabled,unsigned dlss_frames) {
    if(swap_chain_held())return; // asked again each frame
    // DLSS where Streamline runs it, AMD's otherwise.
    const unsigned dlss=enabled && dlss_frames && streamline_ ? std::min(dlss_frames,streamline_->frames_max()) : 0;
    const bool fsr=enabled && !dlss;
    if(fsr==frame_generation_wanted_ && dlss==dlssg_wanted_ && !dlssg_closing_)return;
    if(enabled && dlss_frames && !streamline_)std::cout << "Frame generation: NVIDIA DLSS unavailable (" << streamline_refusal_ << "), AMD FSR instead" << std::endl;
    frame_generation_wanted_=fsr;dlssg_wanted_=dlss;
    if(fsr && !frame_generation_) {
        frame_generation_=FrameGeneration::load();
        if(!frame_generation_)std::cout << "Frame generation: AMD's libraries are not beside prism.exe" << std::endl;
    }
    const bool fsr_on=fsr && frame_generation_;
    if(dlss)dlssg_closing_=0;
    if(fsr_on==frame_generation_on_ && dlss==dlssg_frames_)return;
    if(dlss && dlssg_frames_) {dlssg_frames_=dlss;std::cout << "Frame generation: NVIDIA DLSS " << dlss+1 << "x" << std::endl;return;} // the same swap chain
    // DLSS's swap chain presents a few frames with nothing generated before it goes (the draw counts them down).
    // Taken away while it generated, the driver went on pacing the window's own swap chain as if three frames
    // still reached the screen for each one drawn: with a driver frame-rate limit of 276 the viewer was held at
    // 92, Present waiting 8.7 ms a frame, until frame generation had been turned on and off again (2026-12-07).
    if(dlssg_frames_ && !dlss) {
        if(!dlssg_closing_) {dlssg_closing_=5;return;}
        if(dlssg_closing_>1)return;
        dlssg_closing_=0;
    }
    // A window has one swap chain at a time: the old one goes, every reference to its buffers with it, first.
    finish_pipelines(true);
    release_targets();
    if(frame_generation_on_)frame_generation_->destroy(swapchain_.Get());
    if(dlssg_frames_)streamline_->generate(nullptr,0);
    swapchain_=nullptr;
    if(dlssg_frames_) {streamline_->set_low_latency(false);streamline_->set_generation_loaded(false);}
    frame_generation_on_=fsr_on;dlssg_frames_=dlss;
    make_swapchain();
    make_targets();
    if(!frame_generation_on_ && !dlssg_frames_)std::cout << "Frame generation: off" << std::endl;
}

std::string Renderer::frame_generator() const {
    if(dlssg_frames_)return "dlss "+std::to_string(dlssg_frames_+1)+"x";
    return frame_generation_on_ ? "fsr" : "";
}

void Renderer::set_hdr(bool enabled,float paper_white,float peak) {
    hdr_paper_white_=std::isfinite(paper_white) ? std::clamp(paper_white,80.f,500.f) : 200.f;
    const bool automatic=!std::isfinite(peak) || peak<=0;
    // The display is looked at when HDR is turned on, then as the window moves or Windows' displays change.
    const auto now=std::chrono::steady_clock::now();
    if(enabled && (!hdr_wanted_ || now-hdr_checked_>=std::chrono::milliseconds(500))) {
        hdr_checked_=now;
        RECT rect{};GetWindowRect(window_,&rect);
        if(!hdr_wanted_ || !factory_->IsCurrent() || !EqualRect(&rect,&hdr_window_)) {
            hdr_window_=rect;
            const auto [display,nits]=display_in_hdr();
            if(display!=hdr_display_ || !hdr_wanted_)
                std::cout << "HDR: the window's display is " << (display ? "in HDR mode, peak " : "not in HDR mode (Windows display settings); output stays standard")
                          << (display ? std::to_string(int(nits))+" nits" : "") << std::endl;
            hdr_display_=display;hdr_display_peak_=nits;
        }
    }
    hdr_peak_=std::clamp(automatic ? (hdr_display_peak_>0 ? hdr_display_peak_ : 1000.f) : peak,hdr_paper_white_,10000.f);
    if(enabled && !hdr_wanted_)hdr_refused_=false;
    hdr_wanted_=enabled;
    const bool on=enabled && hdr_display_ && !hdr_refused_;
    if(on==hdr_on_ || swap_chain_held())return; // held: asked again each frame
    // A window has one swap chain at a time: the old one goes, every reference to its buffers with it, first.
    finish_pipelines(true);
    release_targets();
    if(frame_generation_on_)frame_generation_->destroy(swapchain_.Get());
    if(dlssg_frames_)streamline_->generate(nullptr,0);
    swapchain_=nullptr;
    if(dlssg_frames_) {streamline_->set_low_latency(false);streamline_->set_generation_loaded(false);}
    hdr_on_=on;
    make_swapchain();
    make_targets();
    std::cout << "HDR: " << (hdr_on_ ? "on" : "off") << std::endl;
}

// The display with most of the window. A factory made before Windows' displays last changed describes them as they were.
std::pair<bool,float> Renderer::display_in_hdr() {
    if(!factory_->IsCurrent()) {
        ComPtr<IDXGIFactory6> fresh;
        if(SUCCEEDED(CreateDXGIFactory2(0,IID_PPV_ARGS(&fresh))))factory_=fresh;
    }
    RECT window{};GetWindowRect(window_,&window);
    long most=0;std::pair<bool,float> result{false,0.f};
    ComPtr<IDXGIAdapter1> adapter;
    for(UINT a=0;factory_->EnumAdapters1(a,&adapter)!=DXGI_ERROR_NOT_FOUND;++a) {
        ComPtr<IDXGIOutput> output;
        for(UINT o=0;adapter->EnumOutputs(o,&output)!=DXGI_ERROR_NOT_FOUND;++o) {
            ComPtr<IDXGIOutput6> described;DXGI_OUTPUT_DESC1 desc{};
            if(FAILED(output.As(&described)) || FAILED(described->GetDesc1(&desc)))continue;
            const RECT& r=desc.DesktopCoordinates;
            const long area=std::max(0L,std::min(window.right,r.right)-std::max(window.left,r.left))*std::max(0L,std::min(window.bottom,r.bottom)-std::max(window.top,r.top));
            if(area>most) {most=area;result={desc.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020,desc.MaxLuminance};}
        }
    }
    return result;
}

void Renderer::make_hdr_output() {
    auto state=std::make_unique<HdrOutput>();
    const auto shader=[&](const char* file,nvrhi::ShaderType type) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/file).string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"HDR output shader creation failed");
        return result;
    };
    state->excess=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA16_FLOAT)
        .setIsRenderTarget(true).setDebugName("HDR excess").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(state->excess),"HDR excess allocation failed");
    state->excess_target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(state->excess));
    state->excess_shader=shader("tone_excess.dxil",nvrhi::ShaderType::Pixel);
    auto excess=tone_pipeline_->getDesc();excess.setPixelShader(state->excess_shader);
    state->excess_plain=device_->createGraphicsPipeline(excess,state->excess_target->getFramebufferInfo());
    state->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(HdrOutput::Parameters))));
    for(std::size_t i=0;i<swap_buffers_.size();++i) {
        state->targets[i]=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(swap_buffers_[i]));
        check(bool(state->targets[i]),"HDR output framebuffer creation failed");
    }
    nvrhi::RenderState render;render.rasterState.setCullNone().enableDepthClip();
    render.depthStencilState.disableDepthTest().disableDepthWrite();
    state->output=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("hdr_output_vs.dxil",nvrhi::ShaderType::Vertex))
        .setPixelShader(shader("hdr_output_ps.dxil",nvrhi::ShaderType::Pixel)).setRenderState(render).addBindingLayout(state->layout),state->targets[0]->getFramebufferInfo());
    state->picture=state->bind(device_,backbuffers_[0]);
    check(state->excess_target && state->excess_plain && state->layout && state->output && state->picture,"HDR output pipelines unavailable");
    hdr_output_=std::move(state);
}

void Renderer::draw_hdr_output(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,nvrhi::IBindingSet* source,bool excess) {
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(hdr_output_->output).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_)))).addBindingSet(source));
    const HdrOutput::Parameters parameters{hdr_paper_white_/80.f,excess ? 1u : 0u,hdr10_ ? 1u : 0u};
    commands->setPushConstants(&parameters,sizeof(parameters));
    commands->draw(nvrhi::DrawArguments().setVertexCount(3));
}

void Renderer::begin_latency_frame() {if(dlssg_frames_)streamline_->begin_frame();}

void Renderer::make_frame_generation_targets(nvrhi::ITexture* motion) {
    auto state=std::make_unique<FrameGenerationTargets>();
    const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/"frame_generation.dxil").string().c_str());
    auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
    const auto layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(1))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(FrameGenerationTargets::Parameters))));
    check(shader && layout,"Frame generation shader unavailable");
    state->pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layout));
    // Shader resources between frames: AMD's library reads them in that state when the frame is presented.
    // Under HDR output, scRGB or HDR10 as the back buffer is (HdrOutput::scene).
    state->hudless=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_)
        .setFormat(!hdr_on_ ? nvrhi::Format::RGBA8_UNORM : hdr10_ ? nvrhi::Format::R10G10B10A2_UNORM : nvrhi::Format::RGBA16_FLOAT).setIsTypeless(!hdr_on_).setIsRenderTarget(hdr_on_)
        .setDebugName("frame generation scene").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->motion=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::RG16_FLOAT)
        .setIsUAV(true).setDebugName("frame generation motion").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->depth=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R32_FLOAT)
        .setIsUAV(true).setDebugName("frame generation depth").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(state->pipeline && state->hudless && state->motion && state->depth,"Frame generation resources unavailable");
    state->binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,depth_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(1,motion)).addItem(nvrhi::BindingSetItem::Texture_UAV(0,state->motion))
        .addItem(nvrhi::BindingSetItem::Texture_UAV(1,state->depth))
        .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(FrameGenerationTargets::Parameters))),layout);
    check(bool(state->binding),"Frame generation bindings unavailable");
    state->source=motion;
    frame_generation_targets_=std::move(state);
}

void Renderer::make_dlss_inputs() {
    using Layout=nvrhi::BindingLayoutItem;
    auto state=std::make_unique<DlssInputs>();
    const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/"dlss_cs.dxil").string().c_str());
    auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
    state->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_SRV(1)).addItem(Layout::Texture_SRV(2)).addItem(Layout::StructuredBuffer_SRV(3))
        .addItem(Layout::StructuredBuffer_SRV(4)).addItem(Layout::Texture_UAV(0)).addItem(Layout::Texture_UAV(1)).addItem(Layout::Texture_UAV(2))
        .addItem(Layout::Texture_UAV(3)).addItem(Layout::PushConstants(0,sizeof(DlssInputs::Parameters))));
    check(shader && state->layout,"DLSS input shader unavailable");
    state->pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(state->layout));
    const auto texture=[&](unsigned width,unsigned height,nvrhi::Format format,const char* name) {
        return device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(format).setIsUAV(true)
            .setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    };
    state->motion=texture(scene_width_,scene_height_,nvrhi::Format::RG16_FLOAT,"DLSS motion");
    state->depth=texture(scene_width_,scene_height_,nvrhi::Format::R32_FLOAT,"DLSS depth");
    state->bias=texture(scene_width_,scene_height_,nvrhi::Format::R8_UNORM,"DLSS current colour bias");
    state->exposure=texture(1,1,nvrhi::Format::R32_FLOAT,"DLSS exposure");
    check(state->pipeline && state->motion && state->depth && state->bias && state->exposure,"DLSS input resources unavailable");
    dlss_inputs_=std::move(state);
}

void Renderer::make_screen_space(bool bounce,bool reflections) {
    using Layout=nvrhi::BindingLayoutItem;using Set=nvrhi::BindingSetItem;
    auto state=std::make_unique<ScreenSpace>();
    state->bounce=bounce;state->reflections=reflections;
    // At least two texels one way, so that every texture has a smaller level.
    state->width=std::max(2u,(scene_width_+1)/2);state->height=std::max(1u,(scene_height_+1)/2);
    const unsigned levels=unsigned(std::bit_width(std::max(state->width,state->height)));
    state->mips=std::min(ScreenSpace::depth_mips,levels);
    const auto texture=[&](nvrhi::Format format,const char* name,unsigned mips=1) {
        auto result=device_->createTexture(nvrhi::TextureDesc().setWidth(state->width).setHeight(state->height).setFormat(format).setMipLevels(mips)
            .setIsUAV(true).setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(result),"Screen-space light texture allocation failed");
        return result;
    };
    // Every pass reads the same constants, written once a frame.
    state->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(ScreenSpace::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("screen-space light constants"));
    const auto point=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(false).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    const auto linear=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    check(state->constants && point && linear,"Screen-space light resources unavailable");
    const auto layout=[&](std::initializer_list<nvrhi::BindingLayoutItem> items) {
        auto desc=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute).addItem(Layout::VolatileConstantBuffer(0));
        for(const auto& item:items)desc.addItem(item);
        auto result=device_->createBindingLayout(desc);
        check(bool(result),"Screen-space light layout unavailable");
        return result;
    };
    const auto pipeline=[&](const char* name,const nvrhi::BindingLayoutHandle& bindings) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("screen_space_")+name+".dxil")).string().c_str());
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
        check(bool(shader),"Screen-space light shader creation failed");
        auto result=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(bindings));
        check(bool(result),"Screen-space light pipeline creation failed");
        return result;
    };
    const auto binding=[&](const nvrhi::BindingLayoutHandle& bindings,nvrhi::BindingSetDesc desc) {
        auto result=device_->createBindingSet(desc.addItem(Set::ConstantBuffer(0,state->constants)),bindings);
        check(bool(result),"Screen-space light bindings unavailable");
        return result;
    };
    const auto level=[](unsigned mip) {return nvrhi::TextureSubresourceSet(mip,1,0,1);};
    state->depth=texture(nvrhi::Format::R32_FLOAT,"screen-space view depth",state->mips);
    state->color=texture(nvrhi::Format::R11G11B10_FLOAT,"screen-space colour",state->mips);
    state->normal=texture(nvrhi::Format::RGBA8_SNORM,"screen-space view normal",state->mips);
    // Only the reflections read the lit normals; without them the prepare pass writes none, into a stand-in.
    state->shading=reflections ? texture(nvrhi::Format::RGBA16_SNORM,"screen-space lit normal") :
        device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::RGBA16_SNORM).setIsUAV(true)
            .setDebugName("screen-space lit normal (none)").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(state->shading),"Screen-space light texture allocation failed");
    const auto prepare_bindings=layout({Layout::Texture_SRV(0),Layout::Texture_SRV(1),Layout::Texture_SRV(2),Layout::Sampler(0),
        Layout::Texture_UAV(0),Layout::Texture_UAV(1),Layout::Texture_UAV(2),Layout::Texture_UAV(3),
        Layout::Texture_UAV(4),Layout::Texture_UAV(5),Layout::Texture_UAV(6),Layout::Texture_UAV(7),
        Layout::Texture_UAV(8),Layout::Texture_UAV(9),Layout::Texture_UAV(10),Layout::Texture_UAV(11),Layout::Texture_UAV(12)});
    state->prepare=pipeline("prepare",prepare_bindings);
    auto prepare=nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,depth_)).addItem(Set::Texture_SRV(1,hdr_scene_)).addItem(Set::Texture_SRV(2,shading_normal_))
        .addItem(Set::Sampler(0,linear)).addItem(Set::Texture_UAV(12,state->shading));
    // A scene too small for every level writes the last one more than once.
    for(unsigned i=0;i<ScreenSpace::depth_mips;++i) {
        const auto mip=level(std::min(i,state->mips-1));
        prepare.addItem(Set::Texture_UAV(i,state->depth,nvrhi::Format::UNKNOWN,mip)).addItem(Set::Texture_UAV(4+i,state->color,nvrhi::Format::UNKNOWN,mip))
            .addItem(Set::Texture_UAV(8+i,state->normal,nvrhi::Format::UNKNOWN,mip));
    }
    state->prepare_binding=binding(prepare_bindings,prepare);
    if(bounce) {
        const auto trace=layout({Layout::Texture_SRV(0),Layout::Texture_SRV(1),Layout::Texture_SRV(2),Layout::Sampler(0),Layout::Texture_UAV(0)});
        const auto gather=layout({Layout::Texture_SRV(0),Layout::Texture_SRV(1),Layout::Texture_SRV(2),Layout::Texture_SRV(3),Layout::Sampler(0),
            Layout::Texture_UAV(0),Layout::Texture_UAV(1)});
        const auto smooth=layout({Layout::Texture_SRV(0),Layout::Texture_SRV(1),Layout::Texture_SRV(2),Layout::Texture_UAV(0)});
        state->trace=pipeline("bounce",trace);state->gather=pipeline("gather",gather);
        state->smooth=pipeline("smooth",smooth);state->smooth_wide=pipeline("smooth_wide",smooth);
        state->raw=texture(nvrhi::Format::RGBA16_FLOAT,"screen-space bounced light, one frame");
        for(unsigned i=0;i<2;++i) {
            state->history[i]=texture(nvrhi::Format::RGBA16_FLOAT,"screen-space bounced light, gathered");
            state->history_depth[i]=texture(nvrhi::Format::R32_FLOAT,"screen-space bounced light, gathered depth");
        }
        state->bounced=texture(nvrhi::Format::RGBA16_FLOAT,"screen-space bounced light");
        state->trace_binding=binding(trace,nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,state->depth)).addItem(Set::Texture_SRV(1,state->color))
            .addItem(Set::Texture_SRV(2,state->normal)).addItem(Set::Sampler(0,point)).addItem(Set::Texture_UAV(0,state->raw)));
        const auto smoothing=[&](const nvrhi::TextureHandle& from,const nvrhi::TextureHandle& to) {
            return binding(smooth,nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,from)).addItem(Set::Texture_SRV(1,state->depth))
                .addItem(Set::Texture_SRV(2,state->normal)).addItem(Set::Texture_UAV(0,to)));
        };
        for(unsigned i=0;i<2;++i) {
            state->gather_binding[i]=binding(gather,nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,state->raw)).addItem(Set::Texture_SRV(1,state->history[1-i]))
                .addItem(Set::Texture_SRV(2,state->depth)).addItem(Set::Texture_SRV(3,state->history_depth[1-i])).addItem(Set::Sampler(0,linear))
                .addItem(Set::Texture_UAV(0,state->history[i])).addItem(Set::Texture_UAV(1,state->history_depth[i])));
            state->smooth_binding[i]=smoothing(state->history[i],state->raw);
        }
        state->wide_binding=smoothing(state->raw,state->bounced);
    }
    if(reflections) {
        const unsigned mips=std::min(ScreenSpace::reflection_mips,levels);
        const auto trace=layout({Layout::Texture_SRV(0),Layout::Texture_SRV(1),Layout::Texture_SRV(2),Layout::Texture_SRV(3),Layout::Sampler(0),Layout::Sampler(1),Layout::Texture_UAV(0),Layout::Texture_UAV(1)});
        const auto pyramid=layout({Layout::Texture_SRV(0),Layout::Texture_UAV(0),Layout::Texture_UAV(1),Layout::Texture_UAV(2),Layout::Texture_UAV(3)});
        state->mirror=pipeline("reflect",trace);state->spread=pipeline("spread",pyramid);
        const auto join=layout({Layout::Texture_SRV(0),Layout::Texture_SRV(1),Layout::Texture_SRV(2),Layout::Texture_SRV(3),Layout::Texture_SRV(4),Layout::Sampler(0),
            Layout::Texture_UAV(0),Layout::Texture_UAV(1),Layout::Texture_UAV(2)});
        state->steady=pipeline("steady",join);
        state->reflected=texture(nvrhi::Format::RGBA16_FLOAT,"screen-space reflections",mips);
        state->found=texture(nvrhi::Format::RGBA16_FLOAT,"screen-space reflections, one frame");state->met=texture(nvrhi::Format::R16_FLOAT,"screen-space reflections, distance");
        for(unsigned i=0;i<2;++i) {
            state->kept[i]=texture(nvrhi::Format::RGBA16_FLOAT,"screen-space reflections, joined");
            state->kept_surface[i]=texture(nvrhi::Format::RG32_FLOAT,"screen-space reflections, joined depth and frames");
        }
        state->mirror_binding=binding(trace,nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,state->depth)).addItem(Set::Texture_SRV(1,hdr_scene_))
            .addItem(Set::Texture_SRV(2,state->normal)).addItem(Set::Texture_SRV(3,state->shading)).addItem(Set::Sampler(0,point)).addItem(Set::Sampler(1,linear))
            .addItem(Set::Texture_UAV(0,state->found)).addItem(Set::Texture_UAV(1,state->met)));
        for(unsigned i=0;i<2;++i)
            state->steady_binding[i]=binding(join,nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,state->found)).addItem(Set::Texture_SRV(1,state->met))
                .addItem(Set::Texture_SRV(2,state->depth)).addItem(Set::Texture_SRV(3,state->kept[1-i])).addItem(Set::Texture_SRV(4,state->kept_surface[1-i])).addItem(Set::Sampler(0,linear))
                .addItem(Set::Texture_UAV(0,state->reflected,nvrhi::Format::UNKNOWN,level(0))).addItem(Set::Texture_UAV(1,state->kept[i])).addItem(Set::Texture_UAV(2,state->kept_surface[i])));
        auto spread=nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,state->reflected,nvrhi::Format::UNKNOWN,level(0)));
        for(unsigned i=0;i<ScreenSpace::reflection_mips-1;++i)
            spread.addItem(Set::Texture_UAV(i,state->reflected,nvrhi::Format::UNKNOWN,level(std::min(i+1,mips-1))));
        state->spread_binding=binding(pyramid,spread);
    }
    screen_space_=std::move(state);
}

void Renderer::make_volumetric_fog() {
    auto state=std::make_unique<VolumetricFog>();
    state->columns=(scene_width_+VolumetricFog::tile-1)/VolumetricFog::tile;state->rows=(scene_height_+VolumetricFog::tile-1)/VolumetricFog::tile;
    const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/"fog_volume.dxil").string().c_str());
    auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
    const auto layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(1)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(1)).addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    // The sun's shadows as receivers read them (shadows.hlsli).
    const auto shadow_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute).setRegisterSpace(7)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::Sampler(1)));
    check(shader && layout && shadow_layout,"Volumetric fog shader unavailable");
    state->pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layout).addBindingLayout(shadow_layout));
    const auto volume=nvrhi::TextureDesc().setDimension(nvrhi::TextureDimension::Texture3D).setWidth(state->columns).setHeight(state->rows)
        .setDepth(VolumetricFog::slices).setIsUAV(true);
    state->shadow=device_->createTexture(nvrhi::TextureDesc(volume).setFormat(nvrhi::Format::RG16_FLOAT).setDebugName("fog volume shadow")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->light=device_->createTexture(nvrhi::TextureDesc(volume).setFormat(nvrhi::Format::R11G11B10_FLOAT).setDebugName("fog volume light")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(VolumetricFog::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("fog volume constants"));
    check(state->pipeline && state->shadow && state->light && state->constants,"Volumetric fog resources unavailable");
    state->layout=layout; // its binding is made where it is built, with the water's caustics
    const auto& shadow=*shadows_;
    state->shadow_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,shadow.constants))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,shadow.depth)).addItem(nvrhi::BindingSetItem::Sampler(0,shadow.comparison))
        .addItem(nvrhi::BindingSetItem::Sampler(1,shadow.point)),shadow_layout);
    check(bool(state->shadow_binding),"Volumetric fog bindings unavailable");
    volumetric_fog_=std::move(state);
}

void Renderer::make_physical_sky() {
    auto state=std::make_unique<PhysicalSky>();
    // Single-precision tables where the device filters them: the sun's light deep in twilight, per unit,
    // falls below what half floats hold, and the matched gain would magnify the steps.
    if(!(device_->queryFormatSupport(nvrhi::Format::RGBA32_FLOAT) & nvrhi::FormatSupport::ShaderSample))state->format=nvrhi::Format::RGBA16_FLOAT;
    const auto table=[&](unsigned width,unsigned height,unsigned slices,const char* name) {
        auto desc=nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(state->format).setIsUAV(true).setDebugName(name)
            .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource);
        if(slices>1)desc.setArraySize(slices).setDimension(nvrhi::TextureDimension::Texture2DArray);
        return device_->createTexture(desc);
    };
    state->transmittance=table(PhysicalSky::transmittance_width,PhysicalSky::transmittance_height,1,"physical sky transmittance");
    state->scattering=table(PhysicalSky::scattering_size,PhysicalSky::scattering_size,1,"physical sky multiple scattering");
    state->view=table(PhysicalSky::view_width,PhysicalSky::view_height,PhysicalSky::view_slices,"physical sky view");
    state->haze=table(PhysicalSky::haze_width,PhysicalSky::haze_height,PhysicalSky::haze_slices,"physical sky haze");
    state->summary=device_->createBuffer(nvrhi::BufferDesc().setByteSize(PhysicalSky::summary_size*sizeof(XMFLOAT4)).setStructStride(sizeof(XMFLOAT4)).setCanHaveUAVs(true)
        .setDebugName("physical sky summary").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    for(auto& readback:state->readback)readback=device_->createBuffer(nvrhi::BufferDesc().setByteSize(PhysicalSky::summary_size*sizeof(XMFLOAT4)).setCpuAccess(nvrhi::CpuAccessMode::Read)
        .setDebugName("physical sky summary readback").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
    state->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(PhysicalSky::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("physical sky constants"));
    state->sampler=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
    check(state->transmittance && state->scattering && state->view && state->haze && state->summary && state->readback[2] && state->constants && state->sampler,
          "Physical sky resources unavailable");
    using Item=nvrhi::BindingLayoutItem;using Set=nvrhi::BindingSetItem;
    const auto layout=[&](std::initializer_list<Item> items) {
        auto desc=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute).addItem(Item::VolatileConstantBuffer(0));
        for(const auto& item:items)desc.addItem(item);
        return device_->createBindingLayout(desc);
    };
    const std::array layouts{layout({Item::Texture_UAV(0)}),
        layout({Item::Texture_SRV(0),Item::Sampler(0),Item::Texture_UAV(1)}),
        layout({Item::Texture_SRV(0),Item::Texture_SRV(1),Item::Sampler(0),Item::Texture_UAV(2)}),
        layout({Item::Texture_SRV(2),Item::Sampler(0),Item::StructuredBuffer_UAV(3),Item::StructuredBuffer_SRV(4)}),
        layout({Item::Texture_SRV(0),Item::Texture_SRV(2),Item::StructuredBuffer_SRV(3),Item::StructuredBuffer_SRV(4),Item::Sampler(0),Item::Texture_UAV(4)})};
    const std::array<const char*,5> entries{"transmittance","multiple_scattering","sky_view","summary","haze"};
    for(unsigned i=0;i<5;++i) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("physical_sky_")+entries[i]+".dxil")).string().c_str());
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
        check(shader && layouts[i],"Physical sky shader unavailable");
        state->pipelines[i]=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(layouts[i]));
    }
    const auto constants=Set::ConstantBuffer(0,state->constants);
    state->bindings[0]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(constants).addItem(Set::Texture_UAV(0,state->transmittance)),layouts[0]);
    state->bindings[1]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(constants).addItem(Set::Texture_SRV(0,state->transmittance))
        .addItem(Set::Sampler(0,state->sampler)).addItem(Set::Texture_UAV(1,state->scattering)),layouts[1]);
    state->bindings[2]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(constants).addItem(Set::Texture_SRV(0,state->transmittance))
        .addItem(Set::Texture_SRV(1,state->scattering)).addItem(Set::Sampler(0,state->sampler))
        .addItem(Set::Texture_UAV(2,state->view,nvrhi::Format::UNKNOWN,
            nvrhi::TextureSubresourceSet(0,1,0,nvrhi::TextureSubresourceSet::AllArraySlices),nvrhi::TextureDimension::Texture2DArray)),layouts[2]);
    // The summary and the haze table also read the exposure in force, which is made after the tables; their
    // bindings are made at first use.
    state->summary_layout=layouts[3];state->haze_layout=layouts[4];
    for(unsigned i=0;i<3;++i)check(state->pipelines[i] && state->bindings[i],"Physical sky pipelines unavailable");
    check(state->pipelines[3] && state->pipelines[4],"Physical sky pipelines unavailable");
    physical_sky_=std::move(state);
}

void Renderer::make_sky_bodies() {
    auto state=std::make_unique<SkyBodies>();
    const auto shader=[&](const char* name,nvrhi::ShaderType type) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("sky_bodies_")+name+".dxil")).string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"Sky body shader creation failed");
        return result;
    };
    state->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All).setRegisterSpace(10)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(1)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(2))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)));
    state->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(SkyBodies::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(16).setDebugName("sky body constants"));
    state->sampler=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Clamp).setAllFilters(true));
    // Premultiplied: the sun and moon cover what is behind them by their alpha; stars, with none, add to it.
    // The scene target's alpha holds glow, which the sky does not change.
    nvrhi::RenderState state_desc;state_desc.rasterState.setCullNone();state_desc.depthStencilState.disableDepthTest().disableDepthWrite();
    state_desc.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
        .setSrcBlendAlpha(nvrhi::BlendFactor::Zero).setDestBlendAlpha(nvrhi::BlendFactor::One);
    state->pipeline=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("vs",nvrhi::ShaderType::Vertex))
        .setPixelShader(shader("ps",nvrhi::ShaderType::Pixel)).setRenderState(state_desc).addBindingLayout(state->layout)
        .addBindingLayout(lighting_layout_),hdr_framebuffer_->getFramebufferInfo());
    check(state->layout && state->constants && state->sampler && state->pipeline,"Sky body resources unavailable");
    sky_bodies_=std::move(state);
}

void Renderer::make_skin() {
    auto state=std::make_unique<SkinShading>();
    const auto shader=[&](const char* name,nvrhi::ShaderType type) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("skin_")+name+".dxil")).string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"Skin shader creation failed");
        return result;
    };
    const auto texture=nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setIsRenderTarget(true);
    state->irradiance=device_->createTexture(nvrhi::TextureDesc(texture).setFormat(nvrhi::Format::RGBA16_FLOAT).setDebugName("skin irradiance")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    state->surface=device_->createTexture(nvrhi::TextureDesc(texture).setFormat(nvrhi::Format::RGBA8_UNORM).setClearValue(nvrhi::Color(0.f))
        .setDebugName("skin colour and amount").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    state->spread=device_->createTexture(nvrhi::TextureDesc(texture).setFormat(nvrhi::Format::RGBA16_FLOAT).setDebugName("skin irradiance spread")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    state->change=device_->createTexture(nvrhi::TextureDesc(texture).setFormat(nvrhi::Format::RGBA16_FLOAT).setClearValue(nvrhi::Color(0.f))
        .setDebugName("skin diffusion change").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(state->irradiance && state->surface && state->spread && state->change,"Skin targets unavailable");
    state->framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_)
        .addColorAttachment(state->irradiance).addColorAttachment(state->surface).addColorAttachment(shading_normal_).setDepthAttachment(depth_));
    state->spread_target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(state->spread));
    state->scene_target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).addColorAttachment(state->change));
    check(state->framebuffer && state->spread_target && state->scene_target,"Skin framebuffers unavailable");
    auto opaque=hdr_pipeline_->getDesc();opaque.setPixelShader(shader("direct_ps",nvrhi::ShaderType::Pixel));
    state->opaque[0]=device_->createGraphicsPipeline(opaque,state->framebuffer->getFramebufferInfo());
    state->temporal_shader[0]=shader("taa_direct_ps",nvrhi::ShaderType::Pixel);
    if(indirect_) {
        opaque=indirect_->hdr_pipeline->getDesc();opaque.setPixelShader(shader("indirect_ps",nvrhi::ShaderType::Pixel));
        state->opaque[1]=device_->createGraphicsPipeline(opaque,state->framebuffer->getFramebufferInfo());
        state->temporal_shader[1]=shader("taa_indirect_ps",nvrhi::ShaderType::Pixel);
    }
    check(state->opaque[0] && (!indirect_ || state->opaque[1]),"Skin geometry pipelines unavailable");
    state->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(SkinShading::Parameters))));
    check(bool(state->layout),"Skin diffusion layout unavailable");
    nvrhi::RenderState render;render.rasterState.setCullNone().enableDepthClip();
    render.depthStencilState.disableDepthTest().disableDepthWrite();
    auto desc=nvrhi::GraphicsPipelineDesc().setVertexShader(shader("diffusion_vs",nvrhi::ShaderType::Vertex)).addBindingLayout(state->layout);
    state->across=device_->createGraphicsPipeline(desc.setPixelShader(shader("diffusion_across",nvrhi::ShaderType::Pixel)).setRenderState(render),
        state->spread_target->getFramebufferInfo());
    // The second pass adds its change to the scene and leaves the glow in the scene's alpha alone.
    render.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::One)
        .setSrcBlendAlpha(nvrhi::BlendFactor::Zero).setDestBlendAlpha(nvrhi::BlendFactor::One);
    state->down=device_->createGraphicsPipeline(desc.setPixelShader(shader("diffusion_down",nvrhi::ShaderType::Pixel)).setRenderState(render),
        state->scene_target->getFramebufferInfo());
    check(state->across && state->down,"Skin diffusion pipelines unavailable");
    const auto bind=[&](nvrhi::ITexture* light) {
        return device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,light))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,state->surface)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,depth_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(3,state->irradiance))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(SkinShading::Parameters))),state->layout);
    };
    state->across_binding=bind(state->irradiance);state->down_binding=bind(state->spread);
    check(state->across_binding && state->down_binding,"Skin diffusion bindings unavailable");
    skin_=std::move(state);
}

void Renderer::make_tone_binding() {
    make_bloom();
    tone_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,hdr_scene_))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,exposure_value_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(2,bloom_->levels[0].texture)).addItem(nvrhi::BindingSetItem::Sampler(0,bloom_->sampler))
        .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(ToneConstants))),tone_layout_);
    exposure_water_binding_=nullptr;exposure_water_depth_=nullptr;
    exposure_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,hdr_scene_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(1,depth_)).addItem(nvrhi::BindingSetItem::Sampler(0,exposure_sampler_)).addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(0,exposure_luminance_))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(1,exposure_value_)).addItem(nvrhi::BindingSetItem::PushConstants(0,16)),exposure_layout_);
    check(tone_binding_ && exposure_binding_,"tone resolve binding creation failed");
}

void Renderer::make_temporal_aa() {
    auto aa=std::make_unique<TemporalAA>();
    // The history is the window's size; the motion, drawn with the scene, the scene's.
    const auto texture=nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA16_FLOAT);
    aa->motion=device_->createTexture(nvrhi::TextureDesc(texture).setWidth(scene_width_).setHeight(scene_height_).setIsRenderTarget(true).setDebugName("TAA motion")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    for(auto& history:aa->history) history=device_->createTexture(nvrhi::TextureDesc(texture).setIsUAV(true)
        .setDebugName("TAA color and depth history").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    for(auto& flicker:aa->flicker) flicker=device_->createTexture(nvrhi::TextureDesc(texture).setIsUAV(true)
        .setDebugName("TAA sample variation").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    for(auto& matte:aa->matte) matte=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::R16_FLOAT)
        .setIsUAV(true).setDebugName("TAA avatar matte").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    aa->cover=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R16_FLOAT)
        .setIsRenderTarget(true).setDebugName("TAA spread cover").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(aa->motion && aa->history[0] && aa->history[1] && aa->flicker[0] && aa->flicker[1] && aa->matte[0] && aa->matte[1] && aa->cover,"TAA textures unavailable");
    aa->framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_)
        .addColorAttachment(aa->motion).addColorAttachment(shading_normal_).setDepthAttachment(depth_));
    aa->jitter=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(XMFLOAT4)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(8).setDebugName("TAA projection jitter"));
    aa->geometry_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All).setRegisterSpace(9)
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2)).addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)));
    check(aa->framebuffer && aa->jitter && aa->geometry_layout,"TAA geometry resources unavailable");

    const auto shader=[&](const std::string& name,nvrhi::ShaderType type) {
        const auto path=std::filesystem::path(PRISM_TAA_SHADER_DIR)/("taa_"+name+".dxil");
        const auto bytes=read_binary(path.string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"TAA shader creation failed");
        return result;
    };
    const auto make_geometry=[&](unsigned mode,const std::string& name,nvrhi::IGraphicsPipeline* opaque,nvrhi::IGraphicsPipeline* blend) {
        const auto vs=shader(name+"_vs",nvrhi::ShaderType::Vertex);
        const auto ps=shader(name+"_ps",nvrhi::ShaderType::Pixel);
        const auto blend_ps=shader(name+"_blend",nvrhi::ShaderType::Pixel);
        auto desc=opaque->getDesc();
        desc.setVertexShader(vs).setPixelShader(ps).addBindingLayout(aa->geometry_layout);
        aa->opaque[mode]=device_->createGraphicsPipeline(desc,aa->framebuffer->getFramebufferInfo());
        desc=blend->getDesc();
        desc.setVertexShader(vs).setPixelShader(blend_ps).addBindingLayout(aa->geometry_layout);
        // Blended fragments leave the motion and history weight of what is behind them untouched.
        desc.renderState.blendState.targets[1].enableBlend().setSrcBlend(nvrhi::BlendFactor::Zero).setDestBlend(nvrhi::BlendFactor::One)
            .setSrcBlendAlpha(nvrhi::BlendFactor::Zero).setDestBlendAlpha(nvrhi::BlendFactor::One);
        // Nor the normal it was lit with (ps_temporal_blend writes none).
        desc.renderState.blendState.targets[2].setColorWriteMask(nvrhi::ColorMask(0));
        aa->blend[mode]=device_->createGraphicsPipeline(desc,aa->framebuffer->getFramebufferInfo());
        check(aa->opaque[mode] && aa->blend[mode],"TAA geometry pipelines unavailable");
    };
    make_geometry(0,"direct",hdr_pipeline_,hdr_blend_pipeline_);
    if(indirect_)make_geometry(1,"indirect",indirect_->hdr_pipeline,indirect_->hdr_blend_pipeline);

    aa->resolve_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(4)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(5))
        .addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(6)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(7))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(8))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(1)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(2))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(TemporalAA::Resolve))));
    aa->no_heads=device_->createTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::R32_UINT)
        .setDebugName("TAA without transparency lists").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    aa->no_nodes=device_->createBuffer(nvrhi::BufferDesc().setByteSize(Transparency::node_bytes).setStructStride(Transparency::node_bytes)
        .setDebugName("TAA without transparency fragments").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(aa->no_heads && aa->no_nodes,"TAA transparency inputs unavailable");
    aa->sampler=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    check(aa->resolve_layout && aa->sampler,"TAA resolve layout unavailable");
    aa->resolve=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader("resolve",nvrhi::ShaderType::Compute))
        .addBindingLayout(aa->resolve_layout));
    check(bool(aa->resolve),"TAA resolve pipeline unavailable");
    aa->tone_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(4))
        .addItem(nvrhi::BindingLayoutItem::Sampler(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(ToneConstants))));
    auto tone=tone_pipeline_->getDesc();tone.setPixelShader(shader("sharpen",nvrhi::ShaderType::Pixel));
    tone.bindingLayouts.resize(0);tone.addBindingLayout(aa->tone_layout);
    aa->tone=device_->createGraphicsPipeline(tone,framebuffers_[0]->getFramebufferInfo());
    check(aa->tone_layout && aa->tone,"TAA sharpening pipeline unavailable");
    for(unsigned i=0;i<2;++i) {
        aa->resolve_bindings[i]=aa->bind_resolve(device_,hdr_scene_,depth_,i);
        aa->tone_bindings[i]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,aa->history[i]))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,exposure_value_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(2,bloom_->levels[0].texture)).addItem(nvrhi::BindingSetItem::Texture_SRV(3,aa->motion))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(4,aa->matte[i])).addItem(nvrhi::BindingSetItem::Sampler(0,bloom_->sampler))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(ToneConstants))),aa->tone_layout);
        aa->bloom_bindings[i]=bloom_->bind(device_,aa->history[i],hdr_scene_,exposure_value_);
        check(aa->resolve_bindings[i] && aa->tone_bindings[i] && aa->bloom_bindings[i],"TAA resolve bindings unavailable");
    }
    if(display_depth_) {
        const auto layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(XMFLOAT2))));
        aa->depth_target=device_->createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(display_depth_));
        check(layout && aa->depth_target,"Depth upscale resources unavailable");
        nvrhi::RenderState state;state.rasterState.setCullNone();
        state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Always);
        aa->depth_upscale=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("depth_vs",nvrhi::ShaderType::Vertex))
            .setPixelShader(shader("depth_ps",nvrhi::ShaderType::Pixel)).setRenderState(state).addBindingLayout(layout),aa->depth_target->getFramebufferInfo());
        aa->depth_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,depth_))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(XMFLOAT2))),layout);
        check(aa->depth_upscale && aa->depth_binding,"Depth upscale pipeline unavailable");
    }
    aa->canvas=device_->createTexture(nvrhi::TextureDesc(texture).setIsRenderTarget(true).setDebugName("TAA particle canvas")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(aa->canvas),"TAA particle canvas unavailable");
    aa->canvas_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(aa->canvas).setDepthAttachment(display_depth()));
    aa->canvas_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(XMFLOAT4))));
    check(aa->canvas_framebuffer && aa->canvas_layout,"TAA particle canvas target unavailable");
    {
        nvrhi::RenderState state;state.rasterState.setCullNone();state.depthStencilState.disableDepthTest().disableDepthWrite();
        aa->canvas_fill=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("canvas_vs",nvrhi::ShaderType::Vertex))
            .setPixelShader(shader("canvas_ps",nvrhi::ShaderType::Pixel)).setRenderState(state).addBindingLayout(aa->canvas_layout),
            aa->canvas_framebuffer->getFramebufferInfo());
    }
    for(unsigned i=0;i<2;++i)
        aa->canvas_fill_bindings[i]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,aa->history[i]))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,hdr_scene_)).addItem(nvrhi::BindingSetItem::Sampler(0,aa->sampler))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(XMFLOAT4))),aa->canvas_layout);
    aa->canvas_tone=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,aa->canvas))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,exposure_value_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(2,bloom_->levels[0].texture)).addItem(nvrhi::BindingSetItem::Texture_SRV(3,aa->motion))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(4,aa->matte[0])).addItem(nvrhi::BindingSetItem::Sampler(0,bloom_->sampler))
        .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(ToneConstants))),aa->tone_layout);
    aa->canvas_bloom=bloom_->bind(device_,aa->canvas,aa->canvas,exposure_value_);
    check(aa->canvas_fill && aa->canvas_fill_bindings[0] && aa->canvas_fill_bindings[1] && aa->canvas_tone && aa->canvas_bloom,"TAA particle canvas pipeline unavailable");
    temporal_aa_=std::move(aa);
}

// Made when photo mode opens its lens and let go when it closes it. The antialiasing is there first: the gather
// draws into its cover target.
void Renderer::make_depth_of_field() {
    using Layout=nvrhi::BindingLayoutItem;using Set=nvrhi::BindingSetItem;
    auto lens=std::make_unique<DepthOfField>();
    lens->mips=std::min(DepthOfField::levels,unsigned(std::bit_width(std::min(scene_width_,scene_height_))));
    const unsigned tiles_x=(scene_width_+7)/8,tiles_y=(scene_height_+7)/8;
    const auto texture=[&](nvrhi::Format format,const char* name,unsigned width,unsigned height,unsigned mips=1) {
        auto result=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(format).setMipLevels(mips)
            .setIsUAV(true).setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(result),"Depth of field texture allocation failed");
        return result;
    };
    lens->circle=texture(nvrhi::Format::R16_FLOAT,"depth of field circles",scene_width_,scene_height_);
    lens->rest=texture(nvrhi::Format::RGBA16_FLOAT,"depth of field scene",scene_width_,scene_height_,lens->mips);
    lens->rest_more=texture(nvrhi::Format::RG16_FLOAT,"depth of field scene radius and cover",scene_width_,scene_height_,lens->mips);
    lens->front=texture(nvrhi::Format::RGBA16_FLOAT,"depth of field foreground",scene_width_,scene_height_,lens->mips);
    lens->front_cover=texture(nvrhi::Format::R16_FLOAT,"depth of field foreground cover",scene_width_,scene_height_,lens->mips);
    lens->tiles=texture(nvrhi::Format::R16_FLOAT,"depth of field foreground circles by tile",tiles_x,tiles_y);
    lens->reach=texture(nvrhi::Format::R16_FLOAT,"depth of field foreground reach",tiles_x,tiles_y);
    const auto shader=[&](const char* name,nvrhi::ShaderType type) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("taa_")+name+".dxil")).string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"Depth of field shader creation failed");
        return result;
    };
    const auto constants=Layout::PushConstants(0,sizeof(DepthOfField::Constants));
    auto setup=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute).addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_SRV(1))
        .addItem(Layout::Texture_SRV(2)).addItem(Layout::Texture_SRV(3)).addItem(Layout::StructuredBuffer_SRV(4)).addItem(constants);
    for(unsigned i=0;i<2+4*DepthOfField::levels;++i)setup.addItem(Layout::Texture_UAV(i));
    lens->setup_layout=device_->createBindingLayout(setup);
    const auto spread_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_UAV(0)).addItem(constants));
    auto gather=nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).addItem(Layout::Sampler(0)).addItem(constants);
    for(unsigned i=0;i<6;++i)gather.addItem(Layout::Texture_SRV(i));
    const auto gather_layout=device_->createBindingLayout(gather);
    check(lens->setup_layout && spread_layout && gather_layout,"Depth of field layouts unavailable");
    lens->setup=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader("dof_setup",nvrhi::ShaderType::Compute)).addBindingLayout(lens->setup_layout));
    lens->spread=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader("dof_spread",nvrhi::ShaderType::Compute)).addBindingLayout(spread_layout));
    // The scene target's alpha is its glow, which stays as drawn.
    lens->target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).addColorAttachment(temporal_aa_->cover));
    check(lens->setup && lens->spread && lens->target,"Depth of field passes unavailable");
    nvrhi::RenderState state;state.rasterState.setCullNone();state.depthStencilState.disableDepthTest().disableDepthWrite();
    state.blendState.targets[0].setColorWriteMask(nvrhi::ColorMask::Red|nvrhi::ColorMask::Green|nvrhi::ColorMask::Blue);
    lens->gather=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("depth_vs",nvrhi::ShaderType::Vertex))
        .setPixelShader(shader("dof_gather",nvrhi::ShaderType::Pixel)).setRenderState(state).addBindingLayout(gather_layout),lens->target->getFramebufferInfo());
    const auto sampler=device_->createSampler(nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp));
    lens->spread_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,lens->tiles)).addItem(Set::Texture_UAV(0,lens->reach))
        .addItem(Set::PushConstants(0,sizeof(DepthOfField::Constants))),spread_layout);
    lens->gather_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::Sampler(0,sampler)).addItem(Set::PushConstants(0,sizeof(DepthOfField::Constants)))
        .addItem(Set::Texture_SRV(0,lens->circle)).addItem(Set::Texture_SRV(1,lens->rest)).addItem(Set::Texture_SRV(2,lens->rest_more))
        .addItem(Set::Texture_SRV(3,lens->front)).addItem(Set::Texture_SRV(4,lens->front_cover)).addItem(Set::Texture_SRV(5,lens->reach)),gather_layout);
    check(lens->gather && sampler && lens->spread_binding && lens->gather_binding,"Depth of field gather unavailable");
    depth_of_field_=std::move(lens);
}

// Tiles are a 48th of the window's height, and a blur reaches at most two of them.
void Renderer::make_motion_blur() {
    using Layout=nvrhi::BindingLayoutItem;using Set=nvrhi::BindingSetItem;
    auto& taa=*temporal_aa_;
    auto blur=std::make_unique<MotionBlurState>();
    blur->tile=std::max(8u,(height_+47)/48);blur->tiles_x=(width_+blur->tile-1)/blur->tile;blur->tiles_y=(height_+blur->tile-1)/blur->tile;
    const auto texture=[&](nvrhi::Format format,const char* name,unsigned width,unsigned height) {
        auto result=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(format)
            .setIsUAV(true).setDebugName(name).enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(result),"Motion blur texture allocation failed");
        return result;
    };
    blur->vectors=texture(nvrhi::Format::RGBA16_FLOAT,"motion blur vectors",scene_width_,scene_height_);
    blur->rows=texture(nvrhi::Format::RG16_FLOAT,"motion blur rows",blur->tiles_x,scene_height_);
    blur->tiles=texture(nvrhi::Format::RG16_FLOAT,"motion blur tiles",blur->tiles_x,blur->tiles_y);
    blur->reach=texture(nvrhi::Format::RG16_FLOAT,"motion blur reach",blur->tiles_x,blur->tiles_y);
    blur->constants=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(MotionBlurState::Constants)).setIsConstantBuffer(true)
        .setIsVolatile(true).setMaxVersions(8).setDebugName("motion blur constants"));
    const auto shader=[&](const char* name,nvrhi::ShaderType type) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("taa_")+name+".dxil")).string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"Motion blur shader creation failed");
        return result;
    };
    const auto two=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(Layout::VolatileConstantBuffer(0)).addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_SRV(1)).addItem(Layout::Texture_UAV(0)));
    const auto one=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
        .addItem(Layout::VolatileConstantBuffer(0)).addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_UAV(0)));
    const auto gather=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(Layout::VolatileConstantBuffer(0)).addItem(Layout::Texture_SRV(0)).addItem(Layout::Texture_SRV(1))
        .addItem(Layout::Texture_SRV(2)).addItem(Layout::Texture_SRV(3)).addItem(Layout::Sampler(0)));
    check(blur->constants && two && one && gather,"Motion blur layouts unavailable");
    const auto compute=[&](const char* name,nvrhi::IBindingLayout* layout) {
        return device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader(name,nvrhi::ShaderType::Compute)).addBindingLayout(layout));
    };
    blur->prepare=compute("blur_prepare",two);blur->rows_pass=compute("blur_rows",one);
    blur->columns=compute("blur_columns",one);blur->spread=compute("blur_spread",one);
    nvrhi::RenderState state;state.rasterState.setCullNone();state.depthStencilState.disableDepthTest().disableDepthWrite();
    blur->gather=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("blur_vs",nvrhi::ShaderType::Vertex))
        .setPixelShader(shader("blur_gather",nvrhi::ShaderType::Pixel)).setRenderState(state).addBindingLayout(gather),taa.canvas_framebuffer->getFramebufferInfo());
    check(blur->prepare && blur->rows_pass && blur->columns && blur->spread && blur->gather,"Motion blur pipelines unavailable");
    const auto pass=[&](nvrhi::ITexture* in,nvrhi::ITexture* out,nvrhi::IBindingLayout* layout) {
        return device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::ConstantBuffer(0,blur->constants))
            .addItem(Set::Texture_SRV(0,in)).addItem(Set::Texture_UAV(0,out)),layout);
    };
    blur->prepare_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::ConstantBuffer(0,blur->constants))
        .addItem(Set::Texture_SRV(0,depth_)).addItem(Set::Texture_SRV(1,taa.motion)).addItem(Set::Texture_UAV(0,blur->vectors)),two);
    blur->rows_binding=pass(blur->vectors,blur->rows,one);
    blur->columns_binding=pass(blur->rows,blur->tiles,one);
    blur->spread_binding=pass(blur->tiles,blur->reach,one);
    for(unsigned i=0;i<2;++i)
        blur->gather_binding[i]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::ConstantBuffer(0,blur->constants))
            .addItem(Set::Texture_SRV(0,taa.history[i])).addItem(Set::Texture_SRV(1,hdr_scene_)).addItem(Set::Texture_SRV(2,blur->vectors))
            .addItem(Set::Texture_SRV(3,blur->reach)).addItem(Set::Sampler(0,taa.sampler)),gather);
    check(blur->prepare_binding && blur->rows_binding && blur->columns_binding && blur->spread_binding && blur->gather_binding[0] && blur->gather_binding[1],
        "Motion blur bindings unavailable");
    taa.blur=std::move(blur);
}

// The TAA sampler's mip bias follows the resolution scale, so textures keep the window's detail.
void Renderer::make_taa_sampler() {
    texture_sampler_taa_=device_->createSampler(nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::Wrap).setAllFilters(true).setMaxAnisotropy(16)
        .setMipBias(taa_mip_bias+std::log2(resolution_scale_)));
    material_sampler_binding_taa_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Sampler(0,texture_sampler_taa_)),material_sampler_layout_);
    check(texture_sampler_taa_ && material_sampler_binding_taa_,"TAA sampler creation failed");
    ++taa_sampler_generation_;
}

void Renderer::make_shading_rates() {
    auto rates=std::make_unique<ShadingRates>();
    nvrhi::VariableRateShadingFeatureInfo support{};
    if(device_->queryFeatureSupport(nvrhi::Feature::VariableRateShading,&support,sizeof(support)) && support.shadingRateImageTileSize) {
        const auto tile=rates->tile=support.shadingRateImageTileSize;
        auto desc=nvrhi::TextureDesc().setWidth((scene_width_+tile-1)/tile).setHeight((scene_height_+tile-1)/tile).setFormat(nvrhi::Format::R8_UINT)
            .setIsUAV(true).setDebugName("opaque shading rates").enableAutomaticStateTracking(nvrhi::ResourceStates::ShadingRateSurface);
        desc.isShadingRateSurface=true;
        rates->rate=device_->createTexture(desc);
        rates->layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1))
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,16)));
        check(rates->rate && rates->layout,"Opaque shading rates unavailable");
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/"opaque_rate_cs.dxil").string().c_str());
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),bytes.data(),bytes.size());
        check(bool(shader),"Opaque shading rate pass unavailable");
        rates->pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(rates->layout));
        check(bool(rates->pipeline),"Opaque shading rate pass unavailable");
    }
    shading_rates_=std::move(rates);
}

void Renderer::make_transparency() {
    auto oit=std::make_unique<Transparency>();
    // From four to sixteen layers per pixel (oit.hlsl sorts sixteen), fewer where the view is very large.
    const auto pixels=std::max<std::uint64_t>(std::uint64_t(scene_width_)*scene_height_,1);
    oit->floor=unsigned(std::clamp<std::uint64_t>((32u<<20)/pixels,1,4));
    oit->ceiling=unsigned(std::clamp<std::uint64_t>((96u<<20)/pixels,oit->floor,16));
    oit->heads=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R32_UINT)
        .setIsUAV(true).setDebugName("transparency layer counts").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    oit->counts=device_->createBuffer(nvrhi::BufferDesc().setByteSize(16).setCanHaveRawViews(true).setCanHaveUAVs(true)
        .setDebugName("transparency counts").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    for(auto& readback:oit->readback)readback=device_->createBuffer(nvrhi::BufferDesc().setByteSize(16).setCpuAccess(nvrhi::CpuAccessMode::Read)
        .setDebugName("transparency counts readback").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
    oit->far_flags=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R8_UINT)
        .setIsUAV(true).setDebugName("transparency far flags").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    oit->deep_flags=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R8_UINT)
        .setIsUAV(true).setDebugName("transparency deep lists").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    oit->tail=device_->createTexture(nvrhi::TextureDesc().setWidth(scene_width_).setHeight(scene_height_).setFormat(nvrhi::Format::R32_UINT)
        .setIsUAV(true).setDebugName("transparency tail").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    check(oit->heads && oit->tail && oit->far_flags && oit->deep_flags && oit->counts && oit->readback[0] && oit->readback[1] && oit->readback[2],"Transparency lists unavailable");
    oit->depth=device_->createTexture(nvrhi::TextureDesc(depth_->getDesc()).setDebugName("transparency depth"));
    check(bool(oit->depth),"Transparency depth unavailable");
    oit->framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).setDepthAttachment(oit->depth));
    oit->depth_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(oit->depth));
    check(oit->framebuffer && oit->depth_framebuffer,"Transparency target unavailable");
    oit->store_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel).setRegisterSpace(7)
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Sampler(0))
        .addItem(nvrhi::BindingLayoutItem::Sampler(1)).addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
        .addItem(nvrhi::BindingLayoutItem::VolatileConstantBuffer(3)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_UAV(1)).addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(2))
        .addItem(nvrhi::BindingLayoutItem::Texture_UAV(3)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(4)));
    oit->resolve_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1)).addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(0))
        .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(1)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(3)));
    check(oit->store_layout && oit->resolve_layout,"Transparency layouts unavailable");
    transparency_pool(*oit,oit->floor);
    oit->resolve_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_));
    check(bool(oit->resolve_framebuffer),"Transparency resolve target unavailable");
    const auto shader=[&](const char* name,nvrhi::ShaderType type) {
        const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("oit_")+name+".dxil")).string().c_str());
        auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
        check(bool(result),"Transparency shader creation failed");
        return result;
    };
    check(bool(oit->framebuffer),"Transparency framebuffer unavailable");
    oit->store[0]=transparency_store(*oit,hdr_blend_pipeline_,oit->framebuffer,"direct_ps",false);
    oit->cover[0]=transparency_store(*oit,hdr_blend_pipeline_,oit->framebuffer,"direct_depth",true);
    if(indirect_) {
        oit->store[1]=transparency_store(*oit,indirect_->hdr_blend_pipeline,oit->framebuffer,"indirect_ps",false);
        oit->cover[1]=transparency_store(*oit,indirect_->hdr_blend_pipeline,oit->framebuffer,"indirect_depth",true);
        oit->store_culled=transparency_store(*oit,indirect_->hdr_blend_pipeline,oit->framebuffer,"indirect_ps",false,true);
        oit->cover_culled=transparency_store(*oit,indirect_->hdr_blend_pipeline,oit->framebuffer,"indirect_depth",true,true);
    }
    nvrhi::RenderState state;state.rasterState.setCullNone().enableDepthClip();
    state.depthStencilState.disableDepthTest().disableDepthWrite();
    // The resolve returns premultiplied colour with the glow of the blended faces as alpha, and as a
    // second output what remains visible of the scene behind them, which scales the target's colour and glow.
    state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::One).setDestBlend(nvrhi::BlendFactor::Src1Color)
        .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::Src1Alpha);
    oit->resolve=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("resolve_vs",nvrhi::ShaderType::Vertex))
        .setPixelShader(shader("resolve_ps",nvrhi::ShaderType::Pixel)).setRenderState(state).addBindingLayout(oit->resolve_layout),
        oit->resolve_framebuffer->getFramebufferInfo());
    oit->resolve_far=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(shader("resolve_vs",nvrhi::ShaderType::Vertex))
        .setPixelShader(shader("resolve_far_ps",nvrhi::ShaderType::Pixel)).setRenderState(state).addBindingLayout(oit->resolve_layout),
        oit->resolve_framebuffer->getFramebufferInfo());
    check(oit->resolve && oit->resolve_far,"Transparency resolve pipeline unavailable");
    nvrhi::VariableRateShadingFeatureInfo shading_rates{};
    if(device_->queryFeatureSupport(nvrhi::Feature::VariableRateShading,&shading_rates,sizeof(shading_rates)) && shading_rates.shadingRateImageTileSize) {
        const auto tile=oit->rate_tile=shading_rates.shadingRateImageTileSize;
        auto desc=nvrhi::TextureDesc().setWidth((scene_width_+tile-1)/tile).setHeight((scene_height_+tile-1)/tile).setFormat(nvrhi::Format::R8_UINT)
            .setIsUAV(true).setDebugName("transparency shading rates").enableAutomaticStateTracking(nvrhi::ResourceStates::ShadingRateSurface);
        desc.isShadingRateSurface=true;
        oit->rate=device_->createTexture(desc);
        oit->rate_layout=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_UAV(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,16)));
        check(oit->rate && oit->rate_layout,"Transparency shading rates unavailable");
        oit->rate_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,oit->deep_flags))
            .addItem(nvrhi::BindingSetItem::Texture_UAV(0,oit->rate)).addItem(nvrhi::BindingSetItem::PushConstants(0,16)),oit->rate_layout);
        oit->rate_pipeline=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader("rate_cs",nvrhi::ShaderType::Compute)).addBindingLayout(oit->rate_layout));
        oit->coarse_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).setDepthAttachment(oit->depth).setShadingRateAttachment(oit->rate));
        check(oit->rate_binding && oit->rate_pipeline && oit->coarse_framebuffer,"Transparency shading rate pass unavailable");
        oit->bytes+=std::uint64_t(desc.width)*desc.height;
    }
    transparency_=std::move(oit);
}

// Allocates the fragment pool for a number of layers per pixel. Frames already recorded keep the pool they drew with.
void Renderer::transparency_pool(Transparency& oit,unsigned layers) {
    oit.layers=layers;oit.capacity=unsigned(std::uint64_t(layers)*scene_width_*scene_height_);
    const auto capacity=oit.capacity;
    oit.nodes=device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::uint64_t(capacity)*Transparency::node_bytes)
        .setStructStride(Transparency::node_bytes).setCanHaveUAVs(true).setDebugName("transparency fragments")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    check(bool(oit.nodes),"Transparency fragment pool unavailable");
    oit.bytes=std::uint64_t(capacity)*Transparency::node_bytes+std::uint64_t(scene_width_)*scene_height_*(4+4+8+1+1)+
        (oit.rate ? std::uint64_t(oit.rate->getDesc().width)*oit.rate->getDesc().height : 0);
    oit.store_binding=device_->createBindingSet(oit.store_items(shadow_receive_items()),oit.store_layout);
    oit.resolve_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,oit.heads))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,oit.nodes)).addItem(nvrhi::BindingSetItem::RawBuffer_UAV(0,oit.counts))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(2,oit.far_flags)).addItem(nvrhi::BindingSetItem::Texture_UAV(1,oit.deep_flags))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(3,oit.tail)),oit.resolve_layout);
    check(oit.store_binding && oit.resolve_binding,"Transparency bindings unavailable");
    oit.temporal_resolve[0]=oit.temporal_resolve[1]=nullptr; // they read the old pool; remade before the next resolve
}

nvrhi::BindingSetDesc Renderer::shadow_receive_items() const {
    const auto& shadow=*shadows_;const auto& projector=*projector_shadows_;
    return nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,shadow.constants))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,shadow.depth)).addItem(nvrhi::BindingSetItem::Sampler(0,shadow.comparison))
        .addItem(nvrhi::BindingSetItem::Sampler(1,shadow.point)).addItem(nvrhi::BindingSetItem::ConstantBuffer(2,projector.constants))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(1,projector.atlas)).addItem(nvrhi::BindingSetItem::ConstantBuffer(3,hair_depth_->constants))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(2,hair_depth_->depth)).addItem(nvrhi::BindingSetItem::Texture_SRV(3,hair_depth_->density));
}
void Renderer::make_receive_bindings() {
    shadows_->receive_binding=device_->createBindingSet(shadow_receive_items(),shadows_->receive_layout);
    check(bool(shadows_->receive_binding),"Shadow receive binding creation failed");
    if(transparency_) {
        auto& oit=*transparency_;
        oit.store_binding=device_->createBindingSet(oit.store_items(shadow_receive_items()),oit.store_layout);
        check(bool(oit.store_binding),"Transparency bindings unavailable");
    }
}
// Frames already recorded keep the atlas and bindings they drew with.
void Renderer::make_hair_depth_atlas(bool full) {
    auto& hair=*hair_depth_;const unsigned size=full ? hair_depth::atlas_size : 1;
    hair.depth=device_->createTexture(nvrhi::TextureDesc().setWidth(size).setHeight(size).setFormat(nvrhi::Format::D32)
        .setIsTypeless(true).setIsRenderTarget(true).setClearValue(nvrhi::Color(1.f)).setDebugName("hair depth atlas")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    hair.density=device_->createTexture(nvrhi::TextureDesc().setWidth(size).setHeight(size).setFormat(nvrhi::Format::RGBA16_FLOAT)
        .setIsRenderTarget(true).setClearValue(nvrhi::Color(0.f)).setDebugName("hair density atlas")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(hair.depth && hair.density,"Hair depth atlas allocation failed");
    hair.depth_target=device_->createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(nvrhi::FramebufferAttachment().setTexture(hair.depth)));
    hair.density_target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hair.density));
    hair.caster_binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,hair.caster))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,hair.depth)),hair.caster_layout);
    check(hair.depth_target && hair.density_target && hair.caster_binding,"Hair depth targets failed");
    hair.full=full;
    hair.allocation_bytes=device_->getTextureMemoryRequirements(hair.depth).size+device_->getTextureMemoryRequirements(hair.density).size;
    if(shadows_->receive_binding)make_receive_bindings();
}

// Frames already recorded keep the atlas and bindings they drew with.
void Renderer::make_projector_atlas(unsigned width,unsigned height) {
    auto& projector=*projector_shadows_;
    projector.atlas=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setFormat(nvrhi::Format::D32)
        .setIsTypeless(true).setIsRenderTarget(true).setClearValue(nvrhi::Color(1.f)).setDebugName("projector shadow atlas")
        .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
    check(bool(projector.atlas),"Projector shadow atlas allocation failed");
    projector.target=device_->createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(nvrhi::FramebufferAttachment().setTexture(projector.atlas)));
    check(bool(projector.target),"Projector shadow framebuffer failed");
    projector.size={width,height};projector.allocation_bytes=device_->getTextureMemoryRequirements(projector.atlas).size;
    make_receive_bindings();
}
void Renderer::set_projector_shadow_fade(bool enabled) {projector_shadows_->fade=enabled;}
void Renderer::set_projector_coverage(bool enabled) {projector_shadows_->selector.rank_by_coverage(enabled);}

// The blended pipeline with the list-writing pixel shader: colour is left untouched until the resolve.
// With cover set it is instead the depth-only pass for faces that are opaque where they are drawn. With cull set
// back faces are culled, for the faces scene.hlsl would reject on that side.
nvrhi::GraphicsPipelineHandle Renderer::transparency_store(Transparency& oit,nvrhi::IGraphicsPipeline* blend,nvrhi::IFramebuffer* target,const char* name,bool cover,bool cull) {
    const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/(std::string("oit_")+name+".dxil")).string().c_str());
    auto desc=blend->getDesc();
    desc.setPixelShader(device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),bytes.data(),bytes.size()));
    bool replaced=false;
    for(auto& layout:desc.bindingLayouts)if(layout==shadows_->receive_layout) {layout=oit.store_layout;replaced=true;}
    desc.renderState.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::Zero).setDestBlend(nvrhi::BlendFactor::One)
        .setSrcBlendAlpha(nvrhi::BlendFactor::Zero).setDestBlendAlpha(nvrhi::BlendFactor::One);
    if(cover) {
        // Under temporal antialiasing the second target is motion, which these faces write as surfaces.
        desc.renderState.blendState.targets[1].disableBlend();
        // Pushed back a little: the covering fragments themselves, and faces coplanar with them, must
        // still reach the lists, where coplanar faces are ordered consistently instead of by depth noise.
        desc.renderState.depthStencilState.enableDepthWrite();desc.renderState.rasterState.setDepthBias(64);
    }
    if(cull)desc.renderState.rasterState.setCullBack();
    auto pipeline=device_->createGraphicsPipeline(desc,target->getFramebufferInfo());
    check(desc.PS && replaced && pipeline,"Transparency store pipeline unavailable");
    return pipeline;
}

// Under temporal antialiasing the blended faces also write the motion target.
void Renderer::make_transparency_temporal(Transparency& oit,TemporalAA& taa) {
    oit.temporal_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_)
        .addColorAttachment(taa.motion).setDepthAttachment(oit.depth));
    for(unsigned i=0;i<2;++i)oit.temporal_resolve[i]=taa.bind_resolve(device_,hdr_scene_,oit.depth,i,oit.heads,oit.nodes);
    check(oit.temporal_framebuffer && oit.temporal_resolve[0] && oit.temporal_resolve[1],"Transparency temporal targets unavailable");
    if(oit.rate) {
        oit.coarse_temporal_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_)
            .addColorAttachment(taa.motion).setDepthAttachment(oit.depth).setShadingRateAttachment(oit.rate));
        check(bool(oit.coarse_temporal_framebuffer),"Transparency temporal targets unavailable");
    }
    oit.temporal_store[0]=transparency_store(oit,taa.blend[0],oit.temporal_framebuffer,"taa_direct_ps",false);
    oit.temporal_cover[0]=transparency_store(oit,taa.blend[0],oit.temporal_framebuffer,"taa_direct_depth",true);
    if(indirect_) {
        oit.temporal_store[1]=transparency_store(oit,taa.blend[1],oit.temporal_framebuffer,"taa_indirect_ps",false);
        oit.temporal_cover[1]=transparency_store(oit,taa.blend[1],oit.temporal_framebuffer,"taa_indirect_depth",true);
        oit.temporal_store_culled=transparency_store(oit,taa.blend[1],oit.temporal_framebuffer,"taa_indirect_ps",false,true);
        oit.temporal_cover_culled=transparency_store(oit,taa.blend[1],oit.temporal_framebuffer,"taa_indirect_depth",true,true);
    }
}

// Skin under temporal antialiasing: the motion target beside the skin's own.
void Renderer::make_skin_temporal(SkinShading& skin,TemporalAA& taa) {
    skin.temporal_framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(hdr_scene_).addColorAttachment(taa.motion)
        .addColorAttachment(skin.irradiance).addColorAttachment(skin.surface).addColorAttachment(shading_normal_).setDepthAttachment(depth_));
    check(bool(skin.temporal_framebuffer),"Skin framebuffer unavailable");
    for(unsigned mode=0;mode<=unsigned(bool(indirect_));++mode) {
        auto desc=taa.opaque[mode]->getDesc();desc.setPixelShader(skin.temporal_shader[mode]);
        skin.temporal[mode]=device_->createGraphicsPipeline(desc,skin.temporal_framebuffer->getFramebufferInfo());
        check(bool(skin.temporal[mode]),"Skin geometry pipeline unavailable");
    }
    skin.motion=taa.motion.Get();
}

void Renderer::make_impostor_pipelines(ImpostorState& state) {
    const auto code=read_binary(PRISM_IMPOSTOR_PS_PATH);
    auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),code.data(),code.size());
    auto desc=hdr_pipeline_->getDesc();desc.setPixelShader(shader);
    state.opaque=device_->createGraphicsPipeline(desc,hdr_framebuffer_->getFramebufferInfo());
    // Impostor textures hold coverage in alpha, where the main view's blended pipeline keeps glow.
    desc=hdr_blend_pipeline_->getDesc();desc.renderState.blendState.targets[0].setSrcBlendAlpha(nvrhi::BlendFactor::One);
    state.blend=device_->createGraphicsPipeline(desc,hdr_framebuffer_->getFramebufferInfo());
    check(shader && state.opaque && state.blend,"Avatar impostor capture pipeline creation failed");
}

// Pictures shade as impostors do, without sun shadows or the fog volume, which belong to the main view.
void Renderer::make_picture_pipelines(ImpostorState& state) {
    const auto opaque_code=read_binary(PRISM_PICTURE_PS_PATH),blend_code=read_binary(PRISM_PICTURE_BLEND_PS_PATH);
    auto opaque=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),opaque_code.data(),opaque_code.size());
    auto blend=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),blend_code.data(),blend_code.size());
    auto desc=hdr_pipeline_->getDesc();desc.setPixelShader(opaque);
    state.picture_opaque=device_->createGraphicsPipeline(desc,hdr_framebuffer_->getFramebufferInfo());
    desc=hdr_blend_pipeline_->getDesc();desc.setPixelShader(blend);desc.renderState.blendState.targets[0].setSrcBlendAlpha(nvrhi::BlendFactor::One);
    state.picture_blend=device_->createGraphicsPipeline(desc,hdr_framebuffer_->getFramebufferInfo());
    check(opaque && blend && state.picture_opaque && state.picture_blend,"Avatar picture pipeline creation failed");
}

std::array<nvrhi::BindingLayoutHandle,6> Renderer::hud_layouts() const {
    return {binding_layout_,lighting_layout_,skin_layout_,material_sampler_layout_,terrain_layout_,shadows_->receive_layout};
}

// HUD attachments drawn from the retained scene's tables.
void Renderer::make_retained_hud(nvrhi::IFramebuffer* hud_framebuffer) {
    auto& state=*indirect_;
    const auto code=read_binary(PRISM_HUD_INDIRECT_PS_PATH);
    const auto pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),code.data(),code.size());
    check(bool(pixel),"Retained HUD shader unavailable");
    nvrhi::RenderState render;render.rasterState.setCullNone().setFrontCounterClockwise(true).enableDepthClip();
    render.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Less);
    auto desc=nvrhi::GraphicsPipelineDesc().setInputLayout(state.input).setVertexShader(state.vs).setPixelShader(pixel).setRenderState(render)
        .addBindingLayout(state.hud_layout).addBindingLayout(lighting_layout_).addBindingLayout(state.vertex_layout).addBindingLayout(state.texture_layout)
        .addBindingLayout(skin_layout_).addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout);
    state.hud_pipeline=device_->createGraphicsPipeline(desc,hud_framebuffer->getFramebufferInfo());
    desc.renderState.depthStencilState.disableDepthWrite();
    desc.renderState.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
        .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
    state.hud_blend_pipeline=device_->createGraphicsPipeline(desc,hud_framebuffer->getFramebufferInfo());
    check(state.hud_pipeline && state.hud_blend_pipeline,"Retained HUD pipelines unavailable");
}

// The passes the world makes on first use, made here too while the startup build runs, so their pipelines are
// built with the rest and wait in the driver's cache for the world. Those sized to the view are made at a token
// size and dropped at once (the build holds their pipelines until it is done); the world makes them again at its
// own size, from that cache. Pipelines that do not depend on the view's size are kept.
void Renderer::warm_pipelines() {
    const auto sizes=std::tuple(width_,height_,scene_width_,scene_height_);
    width_=height_=scene_width_=scene_height_=8;
    make_ambient_occlusion();make_contact_shadows();make_screen_space(true,true);make_volumetric_fog();make_skin();make_temporal_aa();make_transparency();
    make_skin_temporal(*skin_,*temporal_aa_);make_transparency_temporal(*transparency_,*temporal_aa_);
    make_depth_of_field();
    make_clouds();
    std::make_unique<WaterRenderer>(device_)->warm(hdr_framebuffer_,temporal_aa_->framebuffer,lighting_layout_,shadows_->receive_layout); // a megabyte of heights
    {ImpostorState impostors;make_impostor_pipelines(impostors);make_picture_pipelines(impostors);}
    const auto hud=prepare_hud(framebuffers_[0],hud_layouts());
    if(indirect_)make_retained_hud(hud);
    attachment_hud_.depth=nullptr;attachment_hud_.picks=nullptr;attachment_hud_.framebuffers.clear();
    ambient_occlusion_.reset();contact_shadows_.reset();screen_space_.reset();volumetric_fog_.reset();skin_.reset();depth_of_field_.reset();temporal_aa_.reset();transparency_.reset();clouds_.reset();
    std::tie(width_,height_,scene_width_,scene_height_)=sizes;
    make_sky_bodies();
}

std::optional<std::uint64_t> Renderer::add_mesh(const MeshData& mesh, Admission* admission)
{
    return add_mesh(std::make_shared<MeshData>(mesh),admission);
}

std::optional<std::uint64_t> Renderer::add_mesh(std::shared_ptr<const MeshData> data, Admission* admission,
                                                 std::shared_ptr<const std::vector<mesh::Influence>> influences,float skin_reach)
{
    check(bool(data), "mesh data missing");
    const auto& mesh = *data;
    if(!influences || !(skin_reach>0) || !is_finite(skin_reach))skin_reach=0;
    const auto bytes = mesh.vertices.size() * sizeof(Vertex) + mesh.indices.size() * sizeof(std::uint32_t) +
                       (influences ? influences->size()*sizeof(mesh::Influence) : 0)+(mesh.morphs ? mesh.morphs->bytes() : 0)+
                       (skin_reach ? mesh.vertices.size()*sizeof(float) : 0);
    check(!influences || influences->size()==mesh.vertices.size(),"skin weight count differs from vertices");
    check(!mesh.morphs || (influences && valid_morph_data(*mesh.morphs,mesh.vertices.size())),"invalid mesh morphs");
    check(!mesh.vertices.empty() && !mesh.indices.empty() && bytes <= max_mesh_geometry_bytes, "individual mesh exceeds geometry limit");
    std::lock_guard lock(resources_);
    const auto upload_limit=mesh_upload_budget();
    if (bytes>upload_limit || pending_bytes_>upload_limit-bytes) {
        if (admission) *admission = Admission::upload_busy; ++upload_deferrals_; return std::nullopt;
    }
    const auto mesh_used=live_bytes_+retired_bytes_;
    if (mesh_used>mesh_budget_ || bytes>mesh_budget_-mesh_used) {
        if (admission) *admission = Admission::memory_pressure; ++upload_deferrals_; return std::nullopt;
    }
    auto position = std::find_if(meshes_.begin(), meshes_.end(), [](const auto& item) { return !item.mesh; });
    const unsigned index = unsigned(position - meshes_.begin());
    if (position == meshes_.end()) {
        if (meshes_.size() >= mesh_limit_) {
            if (admission) *admission = Admission::residency_full; ++upload_deferrals_; return std::nullopt;
        }
        meshes_.emplace_back();
    }
    GpuMesh gpu;
    if(mesh.morphs) {
        gpu.morph_ranges=std::uint32_t(influences->size()*sizeof(mesh::Influence));
        gpu.morph_deltas=gpu.morph_ranges+std::uint32_t(mesh.morphs->ranges.size()*sizeof(MorphRange));
    }
    gpu.bytes = bytes;
    gpu.index_count = static_cast<std::uint32_t>(mesh.indices.size());
    gpu.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size());
    auto request=std::make_shared<GpuUploads::Request>(); request->mesh=std::move(data); request->bytes=bytes;
    request->raw_vertices=indexed_indirect_; request->influences=std::move(influences); request->skin_reach=skin_reach;
    if(!uploader_->submit(request)) {if(admission) *admission=Admission::upload_busy; ++upload_deferrals_; return std::nullopt;}
    gpu.upload=request;
    meshes_[index].mesh=std::move(gpu); uploads_.push_back({index,std::move(request)});
    pending_bytes_ += bytes;
    remaining_upload_bytes_ += bytes;
    live_bytes_ += bytes;
    if (admission) *admission = Admission::accepted;
    return (std::uint64_t(meshes_[index].generation) << 32) | index;
}

bool Renderer::has_mesh(std::uint64_t handle) const
{
    const auto index = std::uint32_t(handle);
    return index < meshes_.size() && meshes_[index].mesh && meshes_[index].generation == std::uint32_t(handle >> 32);
}

bool Renderer::mesh_ready(std::uint64_t handle) const
{
    return has_mesh(handle) && meshes_[std::uint32_t(handle)].mesh->ready;
}

bool Renderer::index_page_ready(std::uint64_t handle) const
{
    return mesh_ready(handle) && bool(meshes_[std::uint32_t(handle)].mesh->index_page);
}

bool Renderer::same_index_page(std::uint64_t a,std::uint64_t b) const
{
    return index_page_ready(a) && index_page_ready(b) &&
           meshes_[std::uint32_t(a)].mesh->index_page==meshes_[std::uint32_t(b)].mesh->index_page;
}

Renderer::StreamingBounds Renderer::streaming_bounds(const Instance& instance) const {
    if(!has_mesh(instance.mesh))return {instance.position};
    const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
    const auto rotation=instance.use_rotation ? XMMatrixRotationQuaternion(XMLoadFloat4(&instance.rotation)) : XMMatrixRotationY(instance.yaw);
    const auto world=XMMatrixScaling(instance.scale.x,instance.scale.y,instance.scale.z)*rotation*
                     XMMatrixTranslation(instance.position.x,instance.position.y,instance.position.z);
    // A mesh still uploading has no bounds yet, and they are written by the thread that draws.
    const bool ready=mesh.ready;
    const auto local_center=instance.skin ? instance.skin->bounds_center : ready ? mesh.bounds_center : XMFLOAT3{};
    StreamingBounds result;XMStoreFloat3(&result.center,XMVector3TransformCoord(XMLoadFloat3(&local_center),world));
    const auto scale=std::max({std::abs(instance.scale.x),std::abs(instance.scale.y),std::abs(instance.scale.z)});
    result.radius=(instance.skin ? instance.skin->bounds_radius : ready ? mesh.bounds_radius : 0.f)*scale;
    result.texture_span=(ready ? mesh.texture_span : 0.f)*scale;
    result.known=true;return result;
}
bool Renderer::mesh_visible(const Instance& instance,const Camera& camera) const
{
    if(instance.hud)return true;
    if (!has_mesh(instance.mesh) || instance.animated || !width_ || !height_) return true;
    const auto bounds=streaming_bounds(instance);const auto& center=bounds.center;
    return ViewFrustum(camera_view(camera)*camera_projection(camera,width_,height_),camera).intersects({center.x,center.y,center.z,bounds.radius});
}

unsigned Renderer::texture_dimension(const Instance& instance,const Camera& camera) const {
    // HUD controls often use small atlas regions; object size cannot predict text detail.
    if(instance.hud || !has_mesh(instance.mesh)) return 2048;
    const auto bounds=streaming_bounds(instance);const auto& center=bounds.center;const auto radius=bounds.radius;
    const auto dx=center.x-camera.position.x,dy=center.y-camera.position.y,dz=center.z-camera.position.z;
    const auto distance=std::max(.1f,std::sqrt(dx*dx+dy*dy+dz*dz)-radius);
    const auto pixels=2.f*radius*float(height_)/(distance*.57735f);
    unsigned dimension=128; while(dimension<2048 && dimension<pixels) dimension*=2;
    return dimension;
}

std::optional<std::uint64_t> Renderer::add_texture(std::shared_ptr<const texture::Image> image, Admission* admission, bool urgent, bool refines)
{
    check(bool(image) && image->width && image->height && image->width<=2048 && image->height<=2048 &&
          image->rgba.size()==std::uint64_t(image->width)*image->height*4,"invalid decoded texture");
    unsigned max_mips=0; for(auto size=std::max(image->width,image->height);size>1;size/=2) ++max_mips;
    check(image->mips.size()<=max_mips,"too many texture mips");
    // Compressed images carry blocks for every level and no mip RGBA; the base level must
    // be a whole number of blocks.
    const auto blocks=image->blocks.empty() ? texture::Blocks::none : image->block_format;
    const bool compressed=blocks!=texture::Blocks::none;
    check(!compressed || (image->width%4==0 && image->height%4==0),"block texture is not block aligned");
    unsigned mip_width=image->width,mip_height=image->height;
    std::uint64_t block_bytes=texture::level_bytes(blocks,mip_width,mip_height);
    for(const auto& mip:image->mips) {
        mip_width=std::max(1u,mip_width/2); mip_height=std::max(1u,mip_height/2);
        check(mip.width==mip_width && mip.height==mip_height &&
              mip.rgba.size()==(compressed ? 0 : std::uint64_t(mip_width)*mip_height*4),"invalid texture mip");
        block_bytes+=texture::level_bytes(blocks,mip_width,mip_height);
    }
    check(!compressed || image->blocks.size()==block_bytes,"invalid block texture");
    const auto bytes=std::uint64_t(texture::upload_bytes(*image));
    const auto allocation=texture_allocation_bytes(image->width,image->height,unsigned(image->mips.size()+1),blocks);
    std::lock_guard lock(resources_);
    const auto upload_limit=texture_upload_budget();
    if (bytes>upload_limit || queued_texture_bytes_>upload_limit-bytes) {
        if (admission) *admission=Admission::upload_busy; return std::nullopt;
    }
    if (!can_admit_texture(allocation)) {
        if (admission) *admission=Admission::residency_full; return std::nullopt;
    }
    auto position=std::find_if(textures_.begin(),textures_.end(),[](const auto& slot) { return !slot.texture; });
    const auto index=unsigned(position-textures_.begin());
    if (position==textures_.end()) {
        if (textures_.size()>=texture_capacity_) { if (admission) *admission=Admission::residency_full; return std::nullopt; }
        textures_.emplace_back();
    }
    GpuTexture gpu; gpu.bytes=bytes; gpu.allocation_bytes=allocation; gpu.refines=refines;
    auto request=std::make_shared<GpuUploads::Request>(); request->image=std::move(image); request->bytes=bytes; request->urgent=urgent;
    if(!uploader_->submit(request)) {if(admission) *admission=Admission::upload_busy; return std::nullopt;}
    gpu.upload=request;
    if(!textures_[index].texture) ++live_textures_;
    textures_[index].texture=std::move(gpu); texture_uploads_.push_back({index,std::move(request)});
    queued_texture_bytes_+=bytes; live_texture_bytes_+=bytes; live_texture_allocation_bytes_+=allocation;
    if (admission) *admission=Admission::accepted;
    return (std::uint64_t(textures_[index].generation)<<32)|index;
}

bool Renderer::texture_ready(std::uint64_t handle) const
{
    const auto index=std::uint32_t(handle);
    return index<textures_.size() && textures_[index].texture && textures_[index].generation==std::uint32_t(handle>>32) &&
           textures_[index].texture->ready;
}

XMFLOAT2 Renderer::texture_arrival(std::uint64_t handle)
{
    const auto index=std::uint32_t(handle);
    auto& gpu=*textures_[index].texture;
    if (gpu.shown_at<0) {
        // Drawn first well after its upload: it waited out of sight, or for a face that wanted it later, and
        // shows as it is. The rez clock is world_clock::raw(), which a world freeze does not hold.
        const float now=float(world_clock::raw());
        gpu.shown_at=now;
        texture_arrival_values_[index]={now-gpu.ready_at<1 ? now : -1e6f,gpu.refines ? 1.f : 0.f};
        if(indirect_)texture_arrivals_changed_.push_back(index);
    }
    return texture_arrival_values_[index];
}

// Drops the material bindings that name a texture removed since this last ran (dead_textures_), in one walk.
void Renderer::drop_dead_bindings() {
    std::vector<std::uint64_t> dead;
    {std::lock_guard lock(resources_);dead.swap(dead_textures_);}
    if(dead.empty())return;
    std::sort(dead.begin(),dead.end());
    std::vector<nvrhi::BindingSetHandle> dropped;
    std::erase_if(material_bindings_,[&](auto& entry) {
        if(std::none_of(entry.first.begin(),entry.first.begin()+6,[&](const auto texture){return std::binary_search(dead.begin(),dead.end(),texture);}))return false;
        material_binding_lru_.erase(entry.second.used);++material_binding_invalidations_;
        dropped.push_back(std::move(entry.second.binding));return true;
    });
    if(!dropped.empty()) deferred_release_.release(std::move(dropped));
    material_binding_memory_.usage(material_bindings_.size()*material_binding_bytes);
}
void Renderer::trim_material_bindings(std::size_t limit) {
    material_binding_limit_=std::max<std::size_t>(1,limit);
    while(material_bindings_.size()>material_binding_limit_) {
        material_bindings_.erase(material_binding_lru_.back());material_binding_lru_.pop_back();++material_binding_evictions_;
    }
    material_binding_memory_.usage(material_bindings_.size()*material_binding_bytes);
}
nvrhi::IBindingSet* Renderer::material_binding(const FaceMaterial& material)
{
    std::array<std::uint64_t,7> key; key.fill(no_texture);
    key[6]=material.surface ? 0 : 1;
    if (material.surface) {
        for (unsigned slot=0;slot<6;++slot) {
            if (texture_ready(material.surface->textures[slot].handle)) key[slot]=material.surface->textures[slot].handle;
            if (material.surface->textures[slot].sampling==material::SamplingClass::color) key[6]|=2ull<<slot;
        }
    } else if (texture_ready(material.texture)) key[0]=material.texture;
    auto found=material_bindings_.find(key);
    if (found!=material_bindings_.end()) {
        ++material_binding_hits_;
        material_binding_lru_.splice(material_binding_lru_.begin(),material_binding_lru_,found->second.used);
        return found->second.binding.Get();
    }
    ++material_binding_misses_;
    auto desc=nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(Constants)))
        .addItem(nvrhi::BindingSetItem::ConstantBuffer(1,material_buffer_));
    for (unsigned slot=0;slot<6;++slot) {
        auto* texture=key[slot]==no_texture ? white_texture_.Get() : textures_[std::uint32_t(key[slot])].texture->texture.Get();
        const bool color=material.surface && material.surface->textures[slot].sampling==material::SamplingClass::color;
        desc.addItem(nvrhi::BindingSetItem::Texture_SRV(slot,texture,sampled_format(texture,color)));
    }
    auto binding=device_->createBindingSet(desc,binding_layout_);
    check(bool(binding),"material binding creation failed");
    // Submitted command lists retain their own references when a cold entry is evicted.
    if(material_bindings_.size()>=material_binding_limit_) {
        material_bindings_.erase(material_binding_lru_.back());material_binding_lru_.pop_back();++material_binding_evictions_;
    }
    material_binding_lru_.push_front(key);
    auto entry=material_bindings_.emplace(key,MaterialBinding{std::move(binding),material_binding_lru_.begin()}).first;
    material_binding_memory_.usage(material_bindings_.size()*material_binding_bytes);
    return entry->second.binding.Get();
}

std::uint64_t Renderer::texture_allocation_bytes(unsigned width,unsigned height,unsigned mip_levels,texture::Blocks blocks) const
{
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width=width; desc.Height=height;
    desc.DepthOrArraySize=1; desc.MipLevels=UINT16(mip_levels); desc.Format=blocks==texture::Blocks::bc1 ? DXGI_FORMAT_BC1_TYPELESS : blocks==texture::Blocks::bc7 ? DXGI_FORMAT_BC7_TYPELESS : DXGI_FORMAT_R8G8B8A8_TYPELESS;
    desc.SampleDesc.Count=1; desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
    const auto info=native_->GetResourceAllocationInfo(1,1,&desc);
    check(info.SizeInBytes && info.SizeInBytes!=UINT64_MAX,"texture allocation size unavailable");
    return info.SizeInBytes;
}

bool Renderer::can_admit_texture(std::uint64_t bytes) const
{
    std::lock_guard lock(resources_);
    const auto used=live_texture_allocation_bytes_+retired_texture_allocation_bytes_;
    // A texture's floor (64 pixels: WorldScene's floor_side) is admitted over a full budget, so that what has no
    // room still shows at some level, as in the old viewer; WorldScene::press_textures takes levels off the rest for it.
    constexpr std::uint64_t floor_bytes=std::uint64_t(128)<<10;
    if(bytes<=floor_bytes)return live_texture_count()<texture_capacity_;
    return used<=texture_budget_ && bytes<=texture_budget_-used && live_texture_count()<texture_capacity_;
}

void Renderer::set_test_texture_budget(std::optional<std::uint64_t> bytes)
{
    test_texture_budget_=bytes.has_value();
    if (bytes) texture_budget_=*bytes;
    else next_texture_budget_sample_={};
}

void Renderer::update_texture_budget()
{
    if ((test_texture_budget_ && test_mesh_budget_) || Clock::now()<next_texture_budget_sample_) return;
    next_texture_budget_sample_=Clock::now()+std::chrono::seconds(1);
    std::lock_guard lock(resources_);
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (!memory_adapter_ || FAILED(memory_adapter_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))) {
        texture_budget_sampled_=false; return;
    }
    info.Budget=memory::video_budget(info.Budget);
    texture_budget_sampled_=true; texture_budget_reported_=info.Budget; texture_budget_usage_=info.CurrentUsage;
    const auto capacity=std::size_t(std::min<std::uint64_t>(resource_slot_ceiling,info.Budget/65536));
    texture_capacity_=std::max(texture_capacity_,capacity);
    if(automatic_mesh_limit_)mesh_limit_=std::max(mesh_limit_,capacity);
    // Video memory is charged against the system's commit like any other allocation. A crowd that
    // filled 12 GB of it took as much from what the machine had left (19 GB of commit free on
    // arriving, 8 GB ten minutes later, 2026-11-13), while the budgets below saw only the 30 GB the
    // adapter offered; every pool sized from free memory shrank to make room for it. So the texture
    // budget grows only into half of what commit is free above a reserve, and comes down by the
    // shortfall below it, which has the scene step textures down and ask for smaller ones
    // (WorldScene::press_textures).
    // Meshes are not given up for commit, and go on growing down to a lower floor. Squeezed as the
    // textures are, their budget fell to what was held and the index pages' quarter of it below
    // what the pages already took: 1,700 meshes waited for a page they could not have, and 870
    // instances were drawn and shadowed one at a time (2026-11-14). A texture can be had smaller;
    // a mesh without its page costs the frame more than it saves.
    // Commit here is what can still be had, which counts the room the page files have left to grow
    // (memory::Host::commit_growth): the limit Windows reports moves when it is reached, and holding
    // to it kept a machine with 20 GB of RAM and 25 GB of video memory free at 3 GB of textures
    // (2026-11-15). Where the page files cannot grow, the squeeze stops at texture_floor: the
    // shortfall came off what was held again every second for as long as other programs kept commit
    // under the reserve, down to nothing, and every avatar in view lost its textures and asked for
    // them again. At the floor, with levels taken off by pressure (WorldScene::press_textures), a crowd
    // still fits.
    const auto commit=memory::status().host.commit_headroom();
    constexpr std::uint64_t commit_reserve=std::uint64_t(6)<<30,commit_floor=std::uint64_t(2)<<30,texture_floor=std::uint64_t(1)<<30;
    const auto within_commit=[&](std::uint64_t target,std::uint64_t held) {
        if(commit>=commit_reserve)return std::min(target,held+(commit-commit_reserve)/2);
        const auto shortfall=commit_reserve-commit;
        return std::min(target,std::max(texture_floor,held>shortfall ? held-shortfall : std::uint64_t(0)));
    };
    const auto mesh_growth=commit>commit_floor ? (commit-commit_floor)/2 : std::uint64_t(0);
    const auto texture_held=live_texture_allocation_bytes_+retired_texture_allocation_bytes_;
    if(!test_texture_budget_) texture_budget_=adjust_texture_budget(texture_budget_,within_commit(texture_budget_target(info.Budget,info.CurrentUsage,
                                                        live_texture_allocation_bytes_,retired_texture_allocation_bytes_),texture_held),commit>=commit_reserve ? texture_held : 0);
    const auto mesh_target=mesh_budget_target(info.Budget,info.CurrentUsage,live_bytes_,retired_bytes_,texture_held);
    if(!test_mesh_budget_) mesh_budget_=adjust_texture_budget(mesh_budget_,std::min(mesh_target,live_bytes_+retired_bytes_+mesh_growth));
    if(!test_index_page_budget_)index_page_budget_=test_mesh_budget_ ? mesh_budget_/4 : std::min(mesh_target/4,index_page_allocation_bytes_+mesh_growth);
}

std::size_t Renderer::live_texture_count() const
{
    std::lock_guard lock(resources_);
    return live_textures_;
}

bool Renderer::water_query_ready() {
    if(water_query_data_)return true;
    if(water_query_failed_ || !native_)return false;
    water_query_failed_=true;
    const D3D12_QUERY_HEAP_DESC heap{D3D12_QUERY_HEAP_TYPE_OCCLUSION,UINT(frames_.size()),0};
    if(FAILED(native_->CreateQueryHeap(&heap,IID_PPV_ARGS(&water_query_heap_))))return false;
    D3D12_HEAP_PROPERTIES properties{};properties.Type=D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=frames_.size()*sizeof(std::uint64_t);
    desc.Height=1;desc.DepthOrArraySize=1;desc.MipLevels=1;desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if(FAILED(native_->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&water_query_results_))))return false;
    // A readback buffer may stay mapped; each slot's value is read only after its frame's work is done.
    void* data=nullptr;
    if(FAILED(water_query_results_->Map(0,nullptr,&data)) || !data)return false;
    water_query_data_=static_cast<const std::uint64_t*>(data);water_query_failed_=false;
    return true;
}

void Renderer::invalidate_indirect_resources() {if(indirect_)indirect_->advance(IndirectState::page_published);}

void Renderer::invalidate_indirect_texture(std::uint64_t handle)
{
    if(impostors_)for(auto& [id,group]:impostors_->groups)
        if(std::binary_search(group.textures.begin(),group.textures.end(),handle))group.textures_dirty=true;
    probe_content_pending_=true; // Includes eviction as well as newly resident alpha masks.
    if(!indirect_)return;
    indirect_->texture_event(handle,IndirectState::texture_changed);
    const auto users=indirect_->texture_users.find(handle);
    if(users==indirect_->texture_users.end())return;
    for(const auto identity:users->second) {
        const auto object=indirect_->retained_objects.find(identity);
        if(object!=indirect_->retained_objects.end())++object->second.content_revision;
    }
}

std::optional<Renderer::TextureStep> Renderer::step_down_texture(std::uint64_t handle)
{
    std::lock_guard lock(resources_);
    const auto source_index=std::uint32_t(handle);
    if(source_index>=textures_.size() || !textures_[source_index].texture || textures_[source_index].generation!=std::uint32_t(handle>>32))return std::nullopt;
    const auto& source=*textures_[source_index].texture;
    if(!source.ready || !source.texture)return std::nullopt;
    const auto& desc=source.texture->getDesc();
    const bool compressed=desc.format==nvrhi::Format::BC7_UNORM || desc.format==nvrhi::Format::BC1_UNORM;
    const auto width=desc.width/2,height=desc.height/2;
    if(desc.mipLevels<2 || !width || !height || (compressed && (width%4 || height%4)))return std::nullopt;
    auto position=std::find_if(textures_.begin(),textures_.end(),[](const auto& slot) { return !slot.texture; });
    const auto index=unsigned(position-textures_.begin());
    if(position==textures_.end() && textures_.size()>=texture_capacity_)return std::nullopt;
    auto texture=device_->createTexture(nvrhi::TextureDesc().setWidth(width).setHeight(height).setMipLevels(desc.mipLevels-1)
        .setFormat(desc.format).setIsTypeless(true).setDebugName("stepped texture")
        .setInitialState(nvrhi::ResourceStates::CopyDest).setKeepInitialState(true));
    if(!texture)return std::nullopt;
    const auto allocation=device_->getTextureMemoryRequirements(texture).size;
    if(position==textures_.end())textures_.emplace_back();
    GpuTexture gpu; gpu.texture=std::move(texture); gpu.bytes=allocation; gpu.allocation_bytes=allocation; gpu.refines=true;
    const auto freed=source.allocation_bytes>allocation ? source.allocation_bytes-allocation : 0;
    texture_steps_.push_back({index,source.texture});
    if(!textures_[index].texture) ++live_textures_;
    textures_[index].texture=std::move(gpu);
    live_texture_bytes_+=allocation; live_texture_allocation_bytes_+=allocation;
    return TextureStep{(std::uint64_t(textures_[index].generation)<<32)|index,freed};
}

bool Renderer::try_remove_texture(std::uint64_t handle)
{
    // A frame being drawn may still read it; the caller tries again between draws.
    if(beside_draw())return false;
    std::lock_guard lock(resources_);
    const auto index=std::uint32_t(handle);
    check(index<textures_.size() && textures_[index].texture && textures_[index].generation==std::uint32_t(handle>>32),
          "invalid or stale texture removal");
    const auto upload=std::find_if(texture_uploads_.begin(),texture_uploads_.end(),[=](const auto& value) { return value.index==index; });
    const auto bytes=textures_[index].texture->bytes;
    const auto allocation=textures_[index].texture->allocation_bytes;
    const bool submitted_upload=textures_[index].texture->ready;
    const bool copying=bool(textures_[index].texture->upload);
    if (copying || (submitted_upload && submitted_>completed_)) {
        collect_retired();
        const auto retirement_limit=std::max(allocation,texture_budget_/8);
        if (retired_texture_allocation_bytes_>retirement_limit-allocation) return false;
    }
    if (upload!=texture_uploads_.end()) { upload->request->cancelled=true; queued_texture_bytes_-=bytes; texture_uploads_.erase(upload); }
    std::erase_if(texture_steps_,[=](const auto& step) { return step.index==index; });
    // References to this generation are dropped without invalidating unrelated materials, when the next frame begins.
    dead_textures_.push_back(handle);
    if (copying || (submitted_upload && submitted_>completed_)) {
        retired_textures_.push_back({submitted_,std::move(*textures_[index].texture)});
        retired_texture_bytes_+=bytes; retired_texture_allocation_bytes_+=allocation;
    } else deferred_release_.release(std::move(*textures_[index].texture));
    invalidate_indirect_texture(handle);
    textures_[index].texture.reset(); --live_textures_; live_texture_bytes_-=bytes; live_texture_allocation_bytes_-=allocation;
    check(textures_[index].generation!=UINT32_MAX,"texture generation exhausted"); ++textures_[index].generation;
    collect_retired(); return true;
}

std::size_t Renderer::live_mesh_count() const
{
    std::lock_guard lock(resources_);
    return std::count_if(meshes_.begin(),meshes_.end(),[](const auto& slot) { return slot.mesh.has_value(); });
}

void Renderer::remove_mesh(std::uint64_t handle)
{
    if (try_remove_mesh(handle)) return;
    for (auto& frame : frames_) complete(frame, true);
    const auto deadline=Clock::now()+std::chrono::seconds(10);
    while(!try_remove_mesh(handle)) {
        check(Clock::now()<deadline,"retired mesh limit reached");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

bool Renderer::try_remove_mesh(std::uint64_t handle)
{
    // A frame being drawn may still read it; the caller tries again between draws.
    if(beside_draw())return false;
    std::lock_guard lock(resources_);
    check(has_mesh(handle), "invalid or stale mesh removal");
    const auto index = std::uint32_t(handle);
    const auto upload = std::find_if(uploads_.begin(), uploads_.end(), [=](const auto& item) { return item.index == index; });
    const auto bytes = meshes_[index].mesh->bytes;
    const bool submitted_upload=meshes_[index].mesh->ready;
    const bool copying=bool(meshes_[index].mesh->upload);
    if (copying || (submitted_upload && submitted_ > completed_)) {
        collect_retired();
        const auto retirement_limit=std::max(bytes,mesh_budget_/8);
        if (retired_bytes_>retirement_limit-bytes) return false;
    }
    if (upload != uploads_.end()) {
        pending_bytes_ -= bytes;
        remaining_upload_bytes_ -= bytes;
        upload->request->cancelled=true;
        uploads_.erase(upload);
    }
    if (indexed_indirect_) {
        std::erase(index_page_pending_,handle);
        if (index_page_building_) {
            for (auto& entry:index_page_building_->entries) if (entry.mesh==handle) entry.mesh=no_texture;
            if (std::none_of(index_page_building_->entries.begin(),index_page_building_->entries.end(),[&](const auto& entry) {
                return entry.mesh!=no_texture && has_mesh(entry.mesh);
            })) index_page_building_.reset();
        }
    }
    if (meshes_[index].mesh->index_page) --meshes_[index].mesh->index_page->users;
    if (copying || (submitted_upload && submitted_ > completed_)) {
        retired_.push_back({submitted_,std::move(*meshes_[index].mesh)});
        retired_bytes_ += bytes;
    } else deferred_release_.release(std::move(*meshes_[index].mesh));
    meshes_[index].mesh.reset();
    // An event, not a new epoch: a new epoch has every frame slot walk the whole scene again, and a
    // camera crossing a region removes meshes on many frames. Each slot lets go of the mesh's
    // vertex buffers, and of an index page no mesh is left in, when it next records (the mesh_events
    // loop of indirect preparation); an index buffer of its own, if it had no page, is held until
    // the next clean-up walk (IndirectState::loose).
    if(indirect_)indirect_->mesh_event(handle,IndirectState::mesh_removed);
    // Command lists retain bindings needed by submitted frames; the cache must
    // not keep a removed generation alive after its retirement fence.
    for(auto& frame:frames_) frame.skin_bindings.erase(handle);
    live_bytes_ -= bytes;
    check(meshes_[index].generation != UINT32_MAX, "mesh generation exhausted");
    ++meshes_[index].generation;
    collect_retired();
    return true;
}

void Renderer::collect_retired()
{
    std::lock_guard lock(resources_);
    while (!retired_.empty() && retired_.front().serial <= completed_ &&
           (!retired_.front().mesh.upload || retired_.front().mesh.upload->state.load()!=GpuUploads::State::pending)) {
        retired_bytes_ -= retired_.front().mesh.bytes;
        deferred_release_.release(std::move(retired_.front().mesh)); retired_.pop_front();
    }
    while (!retired_textures_.empty() && retired_textures_.front().serial<=completed_ &&
           (!retired_textures_.front().texture.upload || retired_textures_.front().texture.upload->state.load()!=GpuUploads::State::pending)) {
        retired_texture_bytes_-=retired_textures_.front().texture.bytes;
        retired_texture_allocation_bytes_-=retired_textures_.front().texture.allocation_bytes;
        deferred_release_.release(std::move(retired_textures_.front().texture)); retired_textures_.pop_front();
    }
    collect_index_pages();
}

void Renderer::collect_index_pages()
{
    for (auto it=index_pages_.begin();it!=index_pages_.end();) {
        if (it->use_count()==1) {
            index_page_allocation_bytes_-=(*it)->allocation;
            it=index_pages_.erase(it);
        } else ++it;
    }
}

std::size_t Renderer::index_page_pending() const
{
    return index_page_pending_.size()+(index_page_building_ ? std::count_if(index_page_building_->entries.begin(),
        index_page_building_->entries.end(),[](const auto& entry){return entry.mesh!=no_texture;}) : 0);
}

void Renderer::prepare_index_pages(Frame& frame,nvrhi::ICommandList* commands)
{
    if (!indexed_indirect_) return;
    collect_index_pages();
    auto valid=[&](std::uint64_t handle) {
        return has_mesh(handle) && meshes_[std::uint32_t(handle)].mesh->ready &&
               !meshes_[std::uint32_t(handle)].mesh->index_page;
    };
    while (!index_page_pending_.empty() && !valid(index_page_pending_.front())) index_page_pending_.pop_front();
    if (!index_page_building_ && !index_page_pending_.empty()) {
        if (index_page_allocation_bytes_>=index_page_budget_) return;
        const auto available=index_page_budget_-index_page_allocation_bytes_;
        std::vector<IndexPage::Entry> selected;
        std::uint64_t used=0,target=index_page_size;
        const auto scan=std::min<std::size_t>(index_page_pending_.size(),256);
        for (std::size_t i=0;i<scan;++i) {
            const auto handle=index_page_pending_.front(); index_page_pending_.pop_front();
            if (!valid(handle)) continue;
            const auto bytes=std::uint64_t(meshes_[std::uint32_t(handle)].mesh->index_count)*sizeof(std::uint32_t);
            const auto candidate_target=selected.empty() ? std::max(index_page_size,bytes) : target;
            const auto aligned=(used+bytes+65535)&~std::uint64_t(65535);
            if (bytes>candidate_target-used || aligned>available) { index_page_pending_.push_back(handle); continue; }
            target=candidate_target;
            selected.push_back({handle,std::uint32_t(used),std::uint32_t(bytes),0}); used+=bytes;
        }
        if (selected.empty()) return;
        const auto capacity=(used+65535)&~std::uint64_t(65535);
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width=capacity; desc.Height=1;
        desc.DepthOrArraySize=1; desc.MipLevels=1; desc.SampleDesc.Count=1; desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const auto info=native_->GetResourceAllocationInfo(1,1,&desc);
        check(info.SizeInBytes && info.SizeInBytes!=UINT64_MAX,"index page allocation size unavailable");
        if (info.SizeInBytes>available) {
            for (const auto& entry:selected) index_page_pending_.push_back(entry.mesh);
            return;
        }
        auto page=std::make_shared<IndexPage>();
        page->buffer=device_->createBuffer(nvrhi::BufferDesc().setByteSize(capacity).setIsIndexBuffer(true)
            .setDebugName("immutable indirect indices").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
        check(bool(page->buffer),"index page allocation failed");
        auto* resource=static_cast<ID3D12Resource*>(page->buffer->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
        check(resource && capacity<=UINT32_MAX,"index page view unavailable");
        const auto address=resource->GetGPUVirtualAddress();
        page->view={std::uint32_t(address),std::uint32_t(address>>32),std::uint32_t(capacity),DXGI_FORMAT_R32_UINT};
        page->allocation=info.SizeInBytes;
        page->entries=std::move(selected);
        index_page_allocation_bytes_+=page->allocation;
        index_pages_.push_back(page); index_page_building_=std::move(page);
    }
    if (!index_page_building_) return;
    auto page=index_page_building_;
    std::uint64_t remaining=index_page_copy_budget;
    bool referenced=false;
    while (page->current<page->entries.size()) {
        auto& entry=page->entries[page->current];
        if (!valid(entry.mesh)) { ++page->current; continue; }
        if (!remaining) break;
        const auto bytes=std::min<std::uint64_t>(remaining,entry.size-entry.copied);
        auto source=meshes_[std::uint32_t(entry.mesh)].mesh->indices;
        commands->copyBuffer(page->buffer,entry.offset+entry.copied,source,entry.copied,bytes);
        frame.index_copy_sources.push_back(std::move(source));
        entry.copied+=std::uint32_t(bytes); remaining-=bytes; frame.metrics.index_page_copy_bytes+=bytes;
        referenced=true;
        if (entry.copied==entry.size) ++page->current;
    }
    if (referenced) frame.index_pages.push_back(page);
    if (page->current==page->entries.size()) {
        const bool usable=std::any_of(page->entries.begin(),page->entries.end(),[&](const auto& entry) {
            return entry.copied==entry.size && valid(entry.mesh);
        });
        if (usable) {
            commands->setPermanentBufferState(page->buffer,nvrhi::ResourceStates::IndexBuffer);
            if (!referenced) frame.index_pages.push_back(page);
            for (const auto& entry:page->entries) if (entry.copied==entry.size && valid(entry.mesh)) {
                auto& mesh=*meshes_[std::uint32_t(entry.mesh)].mesh;
                mesh.index_page=page; mesh.page_first_index=entry.offset/sizeof(std::uint32_t);++page->users;
            }
            if(indirect_)for(const auto& entry:page->entries)if(entry.copied==entry.size && valid(entry.mesh))
                indirect_->mesh_event(std::uint64_t(entry.mesh),IndirectState::page_published);
        }
        index_page_building_.reset();
    }
}

void Renderer::poll_uploads(nvrhi::ICommandList* commands)
{
    std::lock_guard lock(resources_);
    // Settings > Graphics > Rez effect, Replay: every texture shown arrives again now. Set here, not when next drawn:
    // the indirect renderer does not revisit faces that did not change.
    if(replay_arrivals_.exchange(false)) {
        const float now=float(world_clock::raw());
        for(std::uint32_t i=0;i<textures_.size();++i)if(auto& gpu=textures_[i].texture;gpu && gpu->ready && gpu->shown_at>=0) {
            gpu->shown_at=now;gpu->refines=false;texture_arrival_values_[i]={now,0};
            if(indirect_)texture_arrivals_changed_.push_back(i);
        }
    }
    for(auto it=uploads_.begin();it!=uploads_.end();) {
        auto& request=*it->request;
        const auto state=request.state.load(std::memory_order_acquire);
        if(state==GpuUploads::State::pending) {++it;continue;}
        check(state==GpuUploads::State::ready,"mesh upload failed");
        device_->queueWaitForCommandList(nvrhi::CommandQueue::Graphics,nvrhi::CommandQueue::Copy,request.copy_instance);
        auto& gpu=*meshes_[it->index].mesh;
        gpu.vertices=std::move(request.vertices); gpu.indices=std::move(request.indices);
        if(indexed_indirect_) {
            auto* resource=static_cast<ID3D12Resource*>(gpu.indices->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
            const auto bytes=gpu.indices->getDesc().byteSize;
            check(resource && bytes<=UINT32_MAX,"mesh index view unavailable");
            const auto address=resource->GetGPUVirtualAddress();
            gpu.index_view={std::uint32_t(address),std::uint32_t(address>>32),std::uint32_t(bytes),DXGI_FORMAT_R32_UINT};
        }
        gpu.weights=std::move(request.weights); gpu.palette_size=request.palette_size;
        if(gpu.weights) commands->setPermanentBufferState(gpu.weights,nvrhi::ResourceStates::ShaderResource);
        commands->setPermanentBufferState(gpu.vertices,indexed_indirect_ ? nvrhi::ResourceStates::VertexBuffer|nvrhi::ResourceStates::ShaderResource : nvrhi::ResourceStates::VertexBuffer);
        commands->setPermanentBufferState(gpu.indices,indexed_indirect_ ? nvrhi::ResourceStates::IndexBuffer|nvrhi::ResourceStates::CopySource : nvrhi::ResourceStates::IndexBuffer);
        gpu.sections=std::move(request.sections); gpu.section_centers=std::move(request.section_centers);
        gpu.occluders=std::move(request.occluders);
        gpu.bounds_center=request.bounds_center; gpu.bounds_radius=request.bounds_radius; gpu.texture_span=request.texture_span;
        gpu.ready=true; gpu.upload.reset(); pending_bytes_-=gpu.bytes; remaining_upload_bytes_-=gpu.bytes; total_uploaded_+=gpu.bytes;
        probe_content_pending_=true;
        if(indirect_)indirect_->mesh_event((std::uint64_t(meshes_[it->index].generation)<<32)|it->index,IndirectState::mesh_ready);
        if (indexed_indirect_) index_page_pending_.push_back((std::uint64_t(meshes_[it->index].generation)<<32)|it->index);
        const auto elapsed=std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-it->enqueued).count());
        upload_latency_us_+=elapsed; max_upload_latency_us_=std::max(max_upload_latency_us_,elapsed);
        it=uploads_.erase(it);
    }
    for(auto it=texture_uploads_.begin();it!=texture_uploads_.end();) {
        auto& request=*it->request;
        const auto state=request.state.load(std::memory_order_acquire);
        if(state==GpuUploads::State::pending) {++it;continue;}
        check(state==GpuUploads::State::ready,"texture upload failed");
        device_->queueWaitForCommandList(nvrhi::CommandQueue::Graphics,nvrhi::CommandQueue::Copy,request.copy_instance);
        auto& gpu=*textures_[it->index].texture;
        check(request.allocation==gpu.allocation_bytes,"texture allocation estimate changed");
        gpu.texture=std::move(request.texture);
        commands->setPermanentTextureState(gpu.texture,nvrhi::ResourceStates::ShaderResource);
        gpu.ready_at=float(world_clock::raw()); gpu.ready=true; gpu.upload.reset(); probe_content_pending_=true;
        invalidate_indirect_texture((std::uint64_t(textures_[it->index].generation)<<32)|it->index);
        queued_texture_bytes_-=gpu.bytes; texture_uploaded_bytes_+=gpu.bytes;
        const auto elapsed=std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-it->enqueued).count());
        upload_latency_us_+=elapsed; max_upload_latency_us_=std::max(max_upload_latency_us_,elapsed);
        it=texture_uploads_.erase(it);
    }
    // step_down_texture's copies: each level of the smaller from the next level down of the larger, whole
    // subresources (a box would have to be whole BC blocks, which a 2x2 level is not). The sources are held
    // as shader resources (setPermanentTextureState), which nvrhi does not move, so they are moved here.
    if(!texture_steps_.empty()) {
        for(const auto& step:texture_steps_)commands->setTextureState(textures_[step.index].texture->texture,nvrhi::AllSubresources,nvrhi::ResourceStates::CopyDest);
        commands->commitBarriers();
        auto* native=static_cast<ID3D12GraphicsCommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::D3D12_GraphicsCommandList));
        std::vector<D3D12_RESOURCE_BARRIER> barriers;
        for(const auto& step:texture_steps_) {
            D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource=static_cast<ID3D12Resource*>(step.source->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
            barrier.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
            barriers.push_back(barrier);
        }
        native->ResourceBarrier(UINT(barriers.size()),barriers.data());
        for(const auto& step:texture_steps_) {
            auto* destination=static_cast<ID3D12Resource*>(textures_[step.index].texture->texture->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
            auto* source=static_cast<ID3D12Resource*>(step.source->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource));
            const auto levels=textures_[step.index].texture->texture->getDesc().mipLevels;
            for(UINT level=0;level<levels;++level) {
                D3D12_TEXTURE_COPY_LOCATION to{destination,D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,{}},from{source,D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,{}};
                to.SubresourceIndex=level;from.SubresourceIndex=level+1;
                native->CopyTextureRegion(&to,0,0,0,&from,nullptr);
            }
        }
        for(auto& barrier:barriers)std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);
        native->ResourceBarrier(UINT(barriers.size()),barriers.data());
        const float now=float(world_clock::raw());
        for(const auto& step:texture_steps_) {
            auto& gpu=*textures_[step.index].texture;
            commands->setPermanentTextureState(gpu.texture,nvrhi::ResourceStates::ShaderResource);
            gpu.ready_at=now; gpu.ready=true;
            invalidate_indirect_texture((std::uint64_t(textures_[step.index].generation)<<32)|step.index);
        }
        texture_steps_.clear();
    }
}

void Renderer::account_uploads() {
    upload_pool_bytes_=0;
    for(const auto& frame:frames_)if(frame.commands)upload_pool_bytes_+=frame.commands->getInternalMemoryUsage().uploadBytes;
    upload_pool_peak_bytes_=std::max(upload_pool_peak_bytes_,upload_pool_bytes_);
    upload_memory_.usage(std::size_t(upload_pool_bytes_));
}
bool Renderer::valid_palette(const SkinPose& skin) {
    const auto* key=skin.palette.get();
    if(skin.palette_validation.matches(key,skin.palette_revision)) {
        ++skin_palettes_prevalidated_total_;return skin.palette_validation.valid();
    }
    // A deferred palette has no contents to scan; only its publisher can certify it.
    if(skin.palette_deferred)return false;
    if(skin.palette_revision)if(auto found=palette_validation_.find(key);found!=palette_validation_.end() &&
        found->second.revision==skin.palette_revision && !found->second.owner.expired()) {
        found->second.seen=submitted_;return found->second.valid;
    }
    skin_matrices_validated_total_+=key->size();
    const bool valid=valid_skin_palette(*key);
    if(skin.palette_revision)palette_validation_[key]={skin.palette,skin.palette_revision,submitted_,valid};
    return valid;
}

void Renderer::wait_for_present()
{
    if (!present_value_) return;
    const auto completed = present_fence_->GetCompletedValue();
    if (completed == UINT64_MAX) device_failed("The graphics card stopped",DXGI_ERROR_DEVICE_REMOVED);
    if (completed < present_value_) {
        check(SUCCEEDED(present_fence_->SetEventOnCompletion(present_value_,present_event_.handle)), "present fence wait setup failed");
        check(WaitForSingleObject(present_event_.handle,30000) == WAIT_OBJECT_0, "present fence wait failed or timed out");
    }
}

double Renderer::complete(Frame& frame, bool wait)
{
    if (!frame.pending) return 0.;
    double wait_ms = 0.;
    if (wait) {
        if (!device_->pollEventQuery(frame.done)) {
            const bool measure=frame.diagnostics || diagnostics_enabled();
            const auto start = measure ? Clock::now() : Clock::time_point{};
            device_->waitEventQuery(frame.done);
            if (measure) wait_ms = milliseconds(start,Clock::now());
        }
    } else if (!device_->pollEventQuery(frame.done)) return 0.;
    check(device_->pollEventQuery(frame.done), "GPU frame completion failed");
    if (frame.timed) {
        check(device_->pollTimerQuery(frame.timer) && device_->pollTimerQuery(frame.renderer_timer), "GPU frame timers incomplete");
        frame.metrics.gpu_ms = device_->getTimerQueryTime(frame.timer) * 1000.;
        frame.metrics.gpu_renderer_ms = device_->getTimerQueryTime(frame.renderer_timer) * 1000.;
    }
    if(physical_sky_ && physical_sky_->pending[std::size_t(&frame-frames_.data())]) {
        auto& sky=*physical_sky_;const auto slot=std::size_t(&frame-frames_.data());
        const auto* value=static_cast<const XMFLOAT4*>(device_->mapBuffer(sky.readback[slot],nvrhi::CpuAccessMode::Read));
        check(value!=nullptr,"physical sky summary readback failed");
        physical_sky_summary_={value[0],value[4],value[1],value[2],value[5]};
        device_->unmapBuffer(sky.readback[slot]);sky.pending[slot]=false;
    }
    if(transparency_ && transparency_->pending[std::size_t(&frame-frames_.data())]) {
        auto& oit=*transparency_;const auto slot=std::size_t(&frame-frames_.data());
        const auto* value=static_cast<const std::uint32_t*>(device_->mapBuffer(oit.readback[slot],nvrhi::CpuAccessMode::Read));
        check(value!=nullptr,"transparency count readback failed");
        // Offered by the store (scene.hlsl), and from the composite (oit.hlsl): pixels full, fragments kept, pixels near full.
        if(oit.recorded[slot]==oit.layers) {oit.full=value[1];oit.near_full=value[3];oit.fresh=true;}
        frame.metrics.transparency_fragments=value[0];frame.metrics.transparency_dropped=value[0]>value[2] ? value[0]-value[2] : 0;
        frame.metrics.transparency_unsorted_pixels=value[1];frame.metrics.transparency_sampled=1;
        device_->unmapBuffer(oit.readback[slot]);oit.pending[slot]=false;
    }
    if (indirect_) {
        auto& slot=indirect_->slots[std::size_t(&frame-frames_.data())];
        if (slot.visible_pending) {
            const auto* value=static_cast<const std::uint32_t*>(device_->mapBuffer(slot.readback,nvrhi::CpuAccessMode::Read));
            check(value!=nullptr,"indirect visibility readback failed");
            frame.metrics.indirect_nonzero=*value; frame.metrics.indirect_visible_sampled=1;
            device_->unmapBuffer(slot.readback); slot.visible_pending=false;
        }
        auto& visible=indirect_->visibility->slots[std::size_t(&frame-frames_.data())];
        if(visible.pending) {
            const auto* counters=static_cast<const std::uint32_t*>(device_->mapBuffer(visible.readback,nvrhi::CpuAccessMode::Read));
            check(counters!=nullptr,"GPU visibility readback failed");
            for(unsigned view_id=0;view_id<GpuVisibility::view_count;++view_id)if(visible.pending&(1u<<view_id)) {
                const auto* value=counters+view_id*16;
                const auto draws=value[0]+value[1]+value[2]+value[3];
                const auto triangles=std::uint64_t(value[4])+value[5]+value[6]+value[7];
                const auto skin=value[8]+value[9]+value[10]+value[11];
                if(view_id==0) {
                    frame.metrics.indirect_candidates=frame.metrics.indirect_nonzero=draws;frame.metrics.indirect_visible_sampled=1;
                    frame.metrics.draws+=draws;frame.metrics.skin_draws+=skin;
                    frame.metrics.merged_draws+=std::uint64_t(value[12])+value[13]+value[14]+value[15]-draws;
                    // The blended lists' faces and triangles (two-sided and single-sided).
                    frame.metrics.blended_faces=value[13]+value[14];frame.metrics.blended_triangles=std::uint64_t(value[5])+value[6];
                } else if(view_id==3) {
                    frame.metrics.probe_draws+=draws;frame.metrics.probe_triangles+=triangles;
                    frame.metrics.indirect_auxiliary_draws+=draws;frame.metrics.draws+=draws;frame.metrics.skin_draws+=skin;
                } else {
                    const auto c=view_id==6 ? shadows::ring_map : view_id==5 ? shadows::detail_map : view_id==4 ? shadows::probe_map : view_id-1;frame.metrics.shadow_draws[c]=draws;frame.metrics.shadow_triangles[c]=triangles;
                    frame.metrics.shadow_skinned[c]=skin;frame.metrics.shadow_masked[c]=value[2]+value[3];
                }
            }
            device_->unmapBuffer(visible.readback);visible.pending=0;
        }
        // A slot whose references came from a full walk keeps them while that walk is still
        // current; otherwise they are released here, at the frame's fence, as they always were.
        if(slot.walk_epoch!=indirect_->resource_epoch) {
            release_later(deferred_release_,slot.vertex_refs);release_later(deferred_release_,slot.texture_refs);
            release_later(deferred_release_,slot.walk_pages);release_later(deferred_release_,slot.walk_index_buffers);slot.walk_epoch=0;
        }
    }
    if (frame.timed && frame.ui_used) {
        check(device_->pollTimerQuery(frame.ui_timer), "UI GPU timer incomplete");
        frame.metrics.ui_gpu_ms = device_->getTimerQueryTime(frame.ui_timer) * 1000.;
        frame.metrics.ui_gpu_sampled=1;
    }
    if (frame.diagnostics && frame.blur_used) {
        check(device_->pollTimerQuery(frame.blur_timer), "blur GPU timer incomplete");
        frame.metrics.blur_gpu_ms = device_->getTimerQueryTime(frame.blur_timer) * 1000.;
        frame.metrics.blur_gpu_sampled=1;
    }
    if (metrics_file_.is_open()) {
        const auto& m = frame.metrics;
        metrics_file_ << m.frame << ',' << m.interval_ms << ',' << m.record_ms << ',' << m.submit_ms << ',' << m.present_ms << ','
                      << m.wait_ms << ',' << m.completion_ms << ',' << m.gpu_ms << ',' << m.draws << ',' << m.mesh_count << ',' << m.mesh_bytes << ','
                      << m.upload_bytes << ',' << m.staging_bytes << ',' << m.retired_count << ',' << m.in_flight << ','
                      << m.viewport_width << ',' << m.viewport_height << ',' << m.foreground << ',' << m.visible << ','
                      << m.sync_interval << ',' << m.tearing << ',' << m.present_status << ',' << m.video_sampled << ','
                      << m.video_usage << ',' << m.video_budget << ',' << m.ui_update_ms << ',' << m.ui_gpu_ms << ','
                      << m.blur_gpu_ms << ',' << m.ui_draws << ',' << m.ui_scene_bytes << ',' << m.ui_blur_bytes << ','
                      << m.texture_staging_bytes << ',' << m.material_constant_bytes << ',' << m.scene_update_ms << ',' << m.ready_meshes << ',' << m.ready_textures
                      << ',' << m.hdr_scene_bytes << ',' << m.light_constant_bytes << ',' << m.renderer_pre_present_ms << ',' << m.app_timing_valid << ',';
        if (m.app_timing_valid) metrics_file_ << m.app_prepare_ms;
        metrics_file_ << ',';
        if (m.app_timing_valid) metrics_file_ << m.pre_present_ms;
        metrics_file_ << ',' << m.capture_frame << ',' << m.interval_after_capture << ',' << m.gpu_renderer_ms << ','
                      << m.index_page_copy_bytes << ',' << m.index_page_allocation_bytes << ',' << m.indirect_candidates << ',';
        if (m.indirect_visible_sampled) metrics_file_ << m.indirect_nonzero;
        metrics_file_ << ',' << m.indirect_visible_sampled << ',' << m.indirect_batches << ',' << m.opaque_direct_fallbacks << ','
                      << m.transparent_direct_draws << ',' << m.indirect_descriptor_updates << ',' << m.indirect_table_upload_bytes << ','
                      << m.indirect_table_logical_bytes << ',' << m.indirect_descriptor_capacity << ',' << m.indirect_descriptor_payload_bytes << ','
                      << m.skin_palette_bytes << ',' << m.skin_weight_bytes << ',' << m.skin_draws << ',' << m.invalid_skin_instances << ',' << m.morph_parameter_bytes << '\n';
    }
    for (unsigned i=0;i<gpu_stage_count;++i) if (frame.metrics.gpu_stages_used&(1ull<<i)) {
        if (device_->pollTimerQuery(frame.stage_timers[i])) {
            const auto ms=device_->getTimerQueryTime(frame.stage_timers[i])*1000.;
            if (is_finite(ms) && ms>=0) { frame.metrics.gpu_stages[i]=ms;frame.metrics.gpu_stages_valid|=1ull<<i; }
        }
        device_->resetTimerQuery(frame.stage_timers[i]);
    }
    performance_capture_.complete(frame.metrics);
    if(frame.timed && feature_costs::active())feature_costs::add(frame.metrics);
    if(auto& monitor=monitor::ResourceMonitor::instance();monitor.active())monitor.add(frame.metrics);
    completed_ = std::max(completed_, frame.metrics.frame + 1);
    device_->resetEventQuery(frame.done);
    if (frame.timed) {
        device_->resetTimerQuery(frame.timer);
        device_->resetTimerQuery(frame.renderer_timer);
        if (frame.ui_used) device_->resetTimerQuery(frame.ui_timer);
    }
    if (frame.diagnostics && frame.blur_used) device_->resetTimerQuery(frame.blur_timer);
    frame.pending = false;
    frame.lighting_binding=nullptr; frame.terrain_binding=nullptr;
    frame.index_pages.clear();
    frame.visibility_index_buffers.clear();
    frame.index_copy_sources.clear();
    device_->runGarbageCollection();
    const auto now=Clock::now();
    if(now>=frame.upload_trim_at) {
        const auto keep=upload_retention(frame.upload_peak,upload_memory_.limit()/frames_.size());
        if(frame.commands->getInternalMemoryUsage().uploadBytes>keep) {
            frame.commands=upload_commands(device_);check(bool(frame.commands),"frame upload pool recreation failed");
            ++upload_pool_recycles_;
        }
        frame.upload_peak=0;frame.upload_trim_at=now+std::chrono::seconds(5);
    }
    account_uploads();
    collect_retired();
    return wait_ms;
}

// Lets go of everything sized to the window or the scene once no frame in flight uses it; make_targets and the
// passes' own make_ functions build it again.
void Renderer::release_targets()
{
    for (auto& frame : frames_) complete(frame, true);
    // Frame fences cover swapchain resources; independent copy work can continue.
    wait_for_present();
    device_->runGarbageCollection();
    attachment_hud_={};
    selection_framebuffer_=nullptr;outline_binding_=nullptr;hud_outline_binding_=nullptr;overlay_binding_=nullptr;
    selection_mask_=nullptr;selection_depth_=nullptr;selection_pixel_.reset();
    frame_generation_targets_.reset();
    dlss_inputs_.reset();if(dlss_)dlss_->release_feature(); // its sizes are the targets'
    dlss_drawn_=false; // so the next frame logs the mode it is made for
    depth_of_field_.reset();temporal_aa_.reset();transparency_.reset();ambient_occlusion_.reset();contact_shadows_.reset();screen_space_.reset();skin_.reset();volumetric_fog_.reset();clouds_.reset();planar_.reset();
    shading_rates_.reset();
    world_pointer_.pending=false;world_pointer_.hover_completed={};world_pointer_.hover_started={};
    world_pointer_.hover_pixel.reset();world_pointer_.click_pixel.reset();world_pointer_.result.reset();
    cancel_camera_focus();
    vision_.reset();
    for (auto& framebuffer : framebuffers_) framebuffer = nullptr;
    for (auto& backbuffer : backbuffers_) backbuffer = nullptr;
    hdr_output_.reset();for (auto& buffer : swap_buffers_) buffer = nullptr;
    tone_binding_=nullptr;
    exposure_binding_=nullptr;exposure_water_binding_=nullptr;exposure_water_depth_=nullptr;
    hdr_framebuffer_=nullptr;normal_framebuffer_=nullptr;
    hdr_scene_=nullptr;shading_normal_=nullptr;
    ui_scene_framebuffer_ = nullptr;
    ui_scene_ = nullptr;
    depth_ = nullptr;
    display_depth_ = nullptr;
}

bool Renderer::resize(unsigned width, unsigned height)
{
    if (!width || !height || (width == width_ && height == height_)) return true;
    // Until then the picture keeps its size and the window stretches it.
    if(swap_chain_held()) return false;
    // What the resize lets go of must not reach NVRHI's root signature cache while workers use it.
    finish_pipelines(true);
    release_targets();
    // Frame generation's context is made for one size: it goes before the buffers change and comes back at the new one.
    if(frame_generation_on_)frame_generation_->destroy_context(swapchain_.Get());
    if(dlssg_frames_)streamline_->generate(nullptr,0); // NVIDIA asks for it off over any change to the window
    const HRESULT resize_result = swapchain_->ResizeBuffers(UINT(backbuffers_.size()), width, height, swap_format(),
                                                             allow_tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    if (FAILED(resize_result)) device_failed("Resizing the window failed",resize_result);
    width_ = width;
    height_ = height;
    if(frame_generation_on_ && !frame_generation_->create_context(native_.Get(),width_,height_,hdr_on_)) {
        frame_generation_->destroy(swapchain_.Get());swapchain_=nullptr;frame_generation_on_=false;
        make_swapchain();
    }
    make_targets();
    return true;
}

bool Renderer::swap_chain_held() const {return loading_screen_ && shader_reload_->building();}

std::optional<std::pair<std::size_t,std::size_t>> Renderer::pipeline_progress() const {
    if(const auto progress=shader_reload_->building()) return std::pair{progress->done,progress->total};
    return std::nullopt;
}

// Swaps in the pipelines the workers have built; with wait, waits for them. False while some are still building.
void Renderer::start_pipelines() {shader_reload_->hold_build(false);}

bool Renderer::finish_pipelines(bool wait) {
    if(!shader_reload_->building()) return true;
    shader_reload_->hold_build(false); // whatever asks for them: nothing waits on workers that are held
    const auto built=shader_reload_->finish_build(wait);
    if(!built) return false;
    Microsoft::WRL::ComPtr<ID3D12Device9> control;
    if(cache_kinds_ && SUCCEEDED(native_.As(&control)))
        control->ShaderCacheControl(D3D12_SHADER_CACHE_KIND_FLAGS(cache_kinds_),D3D12_SHADER_CACHE_CONTROL_FLAG_ENABLE);
    std::cout << (built->rebuild ? "Shaders rebuilt: " : "Pipelines built: ") << built->pipelines << " in " << std::fixed << std::setprecision(2)
              << built->seconds << " s on " << built->threads << (built->threads==1 ? " thread" : " threads")
              << (cache_kinds_ ? " with the driver's shader cache off" : "") << std::defaultfloat << std::endl;
    cache_kinds_=0;
    if(built->failed) {
        if(!built->rebuild) throw std::runtime_error(messages_.describe("Pipeline creation failed"));
        std::cout << "Shader rebuild: " << built->failed << " failed; every pipeline keeps its old build" << std::endl;
        messages_.error=rebuild_error_;
    }
    return true;
}

// Every pipeline built again on the workers, behind the loading screen. The driver is asked to leave its shader
// cache alone meanwhile, so the build costs what a first start does; Windows allows that only in developer mode.
void Renderer::start_rebuild() {
    if(shader_reload_->building()) return;
    Microsoft::WRL::ComPtr<ID3D12Device9> control;
    if(SUCCEEDED(native_.As(&control)))
        for(const auto kinds:{D3D12_SHADER_CACHE_KIND_FLAG_IMPLICIT_DRIVER_MANAGED|D3D12_SHADER_CACHE_KIND_FLAG_IMPLICIT_D3D_CACHE_FOR_DRIVER,
                              D3D12_SHADER_CACHE_KIND_FLAG_IMPLICIT_DRIVER_MANAGED})
            if(SUCCEEDED(control->ShaderCacheControl(kinds,D3D12_SHADER_CACHE_CONTROL_FLAG_DISABLE))) {cache_kinds_=unsigned(kinds);break;}
    rebuild_error_=messages_.error;
    if(!shader_reload_->rebuild_pipelines()) {
        if(cache_kinds_) control->ShaderCacheControl(D3D12_SHADER_CACHE_KIND_FLAGS(cache_kinds_),D3D12_SHADER_CACHE_CONTROL_FLAG_ENABLE);
        cache_kinds_=0;return;
    }
#if !PRISM_GRAPHICS_VALIDATION
    // The passes made on first use too, as at a start; they are made again at the view's size after it.
    for(auto& frame:frames_)complete(frame,true);
    shader_reload_->defer_pipelines(true);warm_pipelines();shader_reload_->defer_pipelines(false);
#endif
    std::cout << "Shader rebuild: " << (cache_kinds_ ? "the driver's shader cache is off until it is done"
                                                     : "the driver's shader cache stays on (turning it off needs Windows developer mode)") << std::endl;
}

// A frame while pipelines build: black under the interface, which shows its loading panel. Only the
// interface's own pipelines draw, and those are built on the spot.
void Renderer::draw_loading(Ui& ui,bool vsync) {
    make_ui_target();
    auto& frame=frames_[submitted_%frames_.size()];
    complete(frame,true);
    for(auto& other:frames_) if(&other!=&frame) complete(other,false);
    frame.metrics={};frame.metrics.frame=submitted_;
    frame.diagnostics=false;frame.timed=false;frame.ui_used=true;frame.blur_used=false;
    auto* commands=frame.commands.Get();
    commands->open();
    const UINT back=swapchain_->GetCurrentBackBufferIndex();
    commands->clearTextureFloat(ui_scene_,nvrhi::AllSubresources,nvrhi::Color(0.f,0.f,0.f,1.f));
    commands->clearDepthStencilTexture(display_depth(),nvrhi::AllSubresources,true,1.f,true,0);
    commands->copyTexture(backbuffers_[back],nvrhi::TextureSlice(),ui_scene_,nvrhi::TextureSlice());
    {std::scoped_lock lock(ui.frame_mutex());frame.blur_used=ui.render(commands,framebuffers_[back],ui_scene_,nullptr,width_,height_);}
    if(hdr_output_)draw_hdr_output(commands,hdr_output_->targets[back],hdr_output_->picture,false);
    commands->close();
    device_->executeCommandList(commands);
    device_->setEventQuery(frame.done,nvrhi::CommandQueue::Graphics);
    frame.pending=true;++submitted_;
    if(frame_generation_on_)frame_generation_->frame(swapchain_.Get(),nullptr,false);
    if(dlssg_frames_) {streamline_->generate(nullptr,0);streamline_->marker(Streamline::Marker::present_start);}
    const bool tearing=!vsync && allow_tearing_;
    const HRESULT present=swapchain_->Present(vsync ? 1 : 0,tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if(dlssg_frames_)streamline_->marker(Streamline::Marker::present_end);
    if(dlssg_closing_>1)--dlssg_closing_;
    if(FAILED(present)) {if(SUCCEEDED(native_->GetDeviceRemovedReason()))validate();device_failed("Showing the frame failed",present);}
    check(SUCCEEDED(queue_->Signal(present_fence_.Get(),++present_value_)),"present fence signal failed");
    if(const HRESULT removed=native_->GetDeviceRemovedReason();FAILED(removed))device_failed("The graphics card stopped",removed);
}

std::vector<std::uint8_t> Renderer::draw(InstanceView instances, const Camera& camera,
                                         double seconds, double interval_ms, bool capture, bool vsync, Ui* ui, bool capture_scene_only,
                                         const FrameLighting* lighting, std::optional<Clock::time_point> app_prepare_start)
{
    const auto renderer_start=diagnostics_enabled() ? Clock::now() : Clock::time_point{};
    if(dlssg_frames_) {streamline_->marker(Streamline::Marker::simulation_end);streamline_->marker(Streamline::Marker::render_start);}
    // From here to the return the application thread, if it is another one, only adds resources (resources_).
    struct Drawing {
        Renderer& renderer;
        Drawing(Renderer& r):renderer(r) {renderer.draw_thread_=std::this_thread::get_id();renderer.drawing_.store(true,std::memory_order_release);}
        ~Drawing() {renderer.drawing_.store(false,std::memory_order_release);}
    } drawing{*this};
    if(rebuild_requested_.exchange(false)) start_rebuild();
    // Pipelines still being built: the loading screen, nothing, or a wait until they are.
    if(!finish_pipelines(!loading_screen_ || capture)) {
        if(ui) draw_loading(*ui,vsync);
        return {};
    }
    drop_dead_bindings();
    vision_frame_=lighting ? lighting->vision : VisionFrame{};
    if(vision_ && !vision_frame_.sphere_count && !vision_frame_.overlay_count && !vision_frame_.blank)age_vision();
    {
        std::vector<std::optional<MeshData>> changes;
        {std::lock_guard lock(resources_);changes.swap(water_changes_);}
        for(const auto& change:changes) {
            if(change) {if(!water_)water_=std::make_unique<WaterRenderer>(device_);water_->terrain(*change);}
            else if(water_)water_->clear_terrain();
        }
    }
    {
        // A pipeline refusing reloaded bytecode is reported and undone; it is not a renderer failure.
        const bool error=messages_.error;
        if(const auto report=shader_reload_->apply();report && report->rejected) messages_.error=error;
    }
    poll_world_pointer(false);
    update_texture_budget();
    trim_material_bindings(material_binding_memory_.limit()/material_binding_bytes);
    // Every instance's mesh is checked in the pooled pass below (InstancePass::missing_mesh) and where an object is
    // matched: a walk of every instance here for the same check took 0.4 ms of this thread at 32,000 instances.
    {
        // Resolution scaling: the scene is drawn smaller, and temporal antialiasing brings it up to the window.
        const float scale=lighting && lighting->temporal_aa && is_finite(lighting->resolution_scale) ?
            std::clamp(lighting->resolution_scale,.5f,1.f) : 1.f;
        if(scale!=resolution_scale_) {release_targets();resolution_scale_=scale;make_targets();make_taa_sampler();}
    }
    if (ui) make_ui_target();
    auto& frame = frames_[submitted_ % frames_.size()];
    const auto complete_start = diagnostics_enabled() ? Clock::now() : Clock::time_point{};
    const double wait_ms = complete(frame, true);
    for (auto& other : frames_) if (&other != &frame) complete(other, false);
    // What the GPU found of the water in the frame this slot drew last, now that its work is done.
    if(const auto slot=std::size_t(&frame-frames_.data());water_query_frame_[slot]) {
        // Less than one pixel in 8,192 (some 320 at 2580x1027) is a glint between two walls, and the
        // surface's own reflection stands in for it: a dozen pixels in a square had the whole picture
        // drawn. Above that, the setting's share of the view (WaterSettings::planar_minimum): a pool's
        // sliver at a club had the whole club drawn again, 2.2 ms for 1.5% of the view. The count moves
        // with the antialiasing's jitter, so water that is in stays in down to three quarters of that.
        const auto pixels=std::uint64_t(scene_width_)*scene_height_;
        const auto enough=std::max(pixels/8192,std::uint64_t(double(pixels)*planar_minimum_/100));
        if(water_query_data_[slot]>=(water_gated_in_ ? enough*3/4 : enough))water_shown_=std::max(water_shown_,water_query_frame_[slot]);
        water_pixels_=water_query_data_[slot];
        water_reported_=true;water_query_frame_[slot]=0;
    }
    const double completion_ms = diagnostics_enabled() ? milliseconds(complete_start,Clock::now()) - wait_ms : 0.;
    frame.metrics = app_metrics_;
    frame.metrics.indirect_submission_mode=indirect_ && !force_direct_submission_ ? (cross_page_indirect_ ? 2u : 1u) : 0u;
    frame.metrics.performance_sample=performance_capture_.recording() && performance_capture_.begin_frame();
    const bool detailed=frame.metrics.performance_sample || monitor::ResourceMonitor::instance().active();
    const bool hud=ui && ui->frame_rate_visible();
    const bool draw_counts=detailed || hud;
    const bool diagnostics=frame.diagnostics=metrics_file_.is_open() || detailed;
    // Settings > Graphics > Feature cost times the passes alone, without the processor timers a capture adds.
    const bool costs=feature_costs::active(),staged=detailed || costs,timed=frame.timed=diagnostics || costs;
    const auto aggregate_stamp=[&] {return diagnostics ? Clock::now() : Clock::time_point{};};
    if (timed && !frame.timer) {
        frame.timer=device_->createTimerQuery(); frame.renderer_timer=device_->createTimerQuery();
        frame.ui_timer=device_->createTimerQuery(); frame.blur_timer=device_->createTimerQuery();
        check(frame.timer && frame.renderer_timer && frame.ui_timer && frame.blur_timer,"frame timer creation failed");
    }
    if (staged) for (auto& timer:frame.stage_timers) if (!timer) {
        timer=device_->createTimerQuery(); check(bool(timer),"stage timer creation failed");
    }
    uploader_->set_profiling(detailed);
    if (detailed) {
        frame.metrics.instances=instances.size();
        frame.metrics.camera_x=camera.position.x;frame.metrics.camera_y=camera.position.y;frame.metrics.camera_z=camera.position.z;
        frame.metrics.camera_yaw=camera.yaw;frame.metrics.camera_pitch=camera.pitch;
        frame.metrics.upload_prepare_total_us=uploader_->prepare_us();frame.metrics.upload_submit_total_us=uploader_->submit_us();
        frame.metrics.upload_queue_total_us=uploader_->queue_us();
        std::lock_guard lock(resources_);
        frame.metrics.upload_pending_bytes=pending_bytes_;frame.metrics.texture_pending_bytes=queued_texture_bytes_;
        frame.metrics.texture_live_bytes=live_texture_allocation_bytes_;frame.metrics.texture_retired_bytes=retired_texture_allocation_bytes_;
        frame.metrics.texture_budget_bytes=texture_budget_;
    }
    frame.ui_used = ui != nullptr;
    frame.blur_used = false;
    frame.metrics.frame = submitted_;
    frame.metrics.app_timing_valid = diagnostics && app_prepare_start && *app_prepare_start <= renderer_start;
    if (frame.metrics.app_timing_valid) frame.metrics.app_prepare_ms = milliseconds(*app_prepare_start,renderer_start);
    frame.metrics.capture_frame = capture;
    frame.metrics.interval_after_capture = previous_frame_capture_;
    previous_frame_capture_ = capture;
    frame.metrics.viewport_width = width_;
    frame.metrics.viewport_height = height_;
    frame.metrics.interval_ms = interval_ms;
    frame.metrics.wait_ms = wait_ms;
    frame.metrics.completion_ms = completion_ms;
    frame.metrics.upload_bytes = 0;
    frame.metrics.retired_count = unsigned(retired_.size());
    if (diagnostics && Clock::now()>=next_diagnostic_memory_sample_) {
        next_diagnostic_memory_sample_=Clock::now()+std::chrono::seconds(1);
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(memory_adapter_ && SUCCEEDED(memory_adapter_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))) {
            frame.metrics.video_sampled=1;frame.metrics.video_usage=info.CurrentUsage;frame.metrics.video_budget=memory::video_budget(info.Budget);
        }
        if(memory_adapter_ && SUCCEEDED(memory_adapter_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,&info))) {
            frame.metrics.video_shared_sampled=1;frame.metrics.video_shared_usage_bytes=info.CurrentUsage;frame.metrics.video_shared_budget_bytes=info.Budget;
        }
        PROCESS_MEMORY_COUNTERS_EX process{};process.cb=sizeof(process);
        if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),sizeof(process))) {
            frame.metrics.process_memory_sampled=1;frame.metrics.process_private_bytes=process.PrivateUsage;
            frame.metrics.process_working_set_bytes=process.WorkingSetSize;
        }
        const auto ram=memory::status();frame.metrics.ram_available_bytes=ram.host.available;frame.metrics.ram_commit_available_bytes=ram.host.commit_available;
        frame.metrics.ram_commit_growth_bytes=ram.host.commit_growth;
        frame.metrics.ram_managed_bytes=ram.managed;frame.metrics.ram_budget_bytes=ram.budget;
    }
    if (diagnostics) {
        std::lock_guard lock(resources_);
        for (const auto& slot : meshes_) if (slot.mesh) { ++frame.metrics.mesh_count; frame.metrics.mesh_bytes += slot.mesh->bytes; }
        for (const auto& item : retired_) frame.metrics.mesh_bytes += item.mesh.bytes;
    }

    const auto record_start = aggregate_stamp();
    auto* commands = frame.commands.Get();
    frame.upload_written=0;
    const auto write=[&](nvrhi::IBuffer* buffer,const void* data,std::size_t bytes,std::uint64_t offset=0) {
        frame.upload_written+=(bytes+255)&~std::size_t(255);
        write_buffer(commands,buffer,data,bytes,offset);
    };
    commands->open();
    if (detailed) frame.metrics.command_open_ms=milliseconds(record_start,Clock::now());
    const auto begin_stage=[&](GpuStage stage) {
        if (diagnostics) commands->beginMarker(gpu_stage_names[stage]);
        if (staged) {frame.metrics.gpu_stages_used|=1ull<<stage;commands->beginTimerQuery(frame.stage_timers[stage]);}
    };
    const auto end_stage=[&](GpuStage stage,Clock::time_point started) {
        if (staged) commands->endTimerQuery(frame.stage_timers[stage]);
        if (detailed) frame.metrics.cpu_passes[stage]+=milliseconds(started,Clock::now());
        if (diagnostics) commands->endMarker();
    };
    const auto stamp=[&] {return detailed ? Clock::now() : Clock::time_point{};};
    if (timed) commands->beginTimerQuery(frame.renderer_timer);
    auto pass_start=stamp();begin_stage(graphics_uploads);
    poll_uploads(commands);
    prepare_index_pages(frame,commands);
    frame.metrics.index_page_allocation_bytes=index_page_allocation_bytes_;
    frame.metrics.index_page_budget_bytes=index_page_budget_;
    frame.metrics.index_page_pending_meshes=index_page_pending();
    if (!white_uploaded_) {
        const std::uint8_t white[4]={255,255,255,255}; commands->writeTexture(white_texture_,0,0,white,4);
        commands->setPermanentTextureState(white_texture_,nvrhi::ResourceStates::ShaderResource);
        const mesh::Influence zero{}; write(zero_weights_,&zero,sizeof(zero));
        commands->setPermanentBufferState(zero_weights_,nvrhi::ResourceStates::ShaderResource);
        write(texture_arrivals_,texture_arrival_values_.data(),texture_arrival_values_.size()*sizeof(XMFLOAT2));
        white_uploaded_=true;
    }
    if (!brdf_uploaded_) {
        commands->setComputeState(nvrhi::ComputeState().setPipeline(lighting_lut_pipeline_).addBindingSet(lighting_lut_binding_));
        commands->dispatch(128,64,1);brdf_uploaded_=true;
    }
    end_stage(graphics_uploads,pass_start);
    const auto impostor_prepare_start=stamp();
    // Hidden avatars that exist only for pictures leave the view; this frame's pictures come back as captures.
    poll_pictures();
    instances=prepare_pictures(instances);
    instances=prepare_impostors(instances,camera,seconds,lighting);
    instances=add_picture_captures(instances);
    if(detailed)frame.metrics.impostor_prepare_ms=milliseconds(impostor_prepare_start,Clock::now());
    frame.metrics.impostor_bounds_reused=impostor_counts_.bounds_reused;
    frame.metrics.impostor_bounds_rebuilt=impostor_counts_.bounds_rebuilt;
    frame.metrics.impostor_full=impostor_counts_.full;frame.metrics.impostor_cached=impostor_counts_.cached;frame.metrics.impostor_stale=impostor_counts_.stale;frame.metrics.impostor_held=impostor_counts_.held;frame.metrics.impostor_away=impostor_counts_.away;frame.metrics.impostor_pending=impostor_counts_.pending;
    frame.metrics.impostor_updates=impostor_counts_.captures;frame.metrics.impostor_fallbacks=impostor_counts_.fallbacks;
    frame.metrics.impostor_bytes=impostor_counts_.bytes;
    const auto lighting_start=stamp();
    LightingConstants light_constants{}; lighting_counts_={}; lighting::Selection selected;
    if (lighting) {
        if(!preparation_)preparation_=std::make_unique<PreparationState>();
        auto& visible_lights=preparation_->visible_lights;visible_lights.clear();visible_lights.reserve(lighting->lights.size());
        for (const auto& light:lighting->lights) {
            const bool valid=is_finite(light.position.x) && is_finite(light.position.y) && is_finite(light.position.z) &&
                             is_finite(light.color.x) && is_finite(light.color.y) && is_finite(light.color.z) &&
                             is_finite(light.radius) && is_finite(light.falloff) && is_finite(light.cutoff) &&
                             light.radius>=0 && light.falloff>=0 && light.color.x>=0 && light.color.y>=0 && light.color.z>=0;
            const bool active=valid && light.radius>0 &&
                              (light.color.x>0 || light.color.y>0 || light.color.z>0);
            // Keep the light set stable between capture faces and include illumination behind the camera.
            const bool probe_lighting=lighting->reflection_probes && (lighting->automatic_probes || !lighting->probes.empty());
            const bool visible=probe_lighting ? XMVectorGetX(XMVector3Length(XMLoadFloat3(&light.position)-XMLoadFloat3(&camera.position)))<=bounded_draw_distance(camera.draw_distance)+light.radius*1.5f :
                lighting::sphere_visible(light.position,light.radius*1.5f,camera.position,camera.yaw,camera.pitch,float(width_)/height_,bounded_draw_distance(camera.draw_distance),camera.roll);
            if (active && !visible) {++lighting_counts_.culled; continue;}
            visible_lights.push_back(light);
        }
        selected=lighting::select(visible_lights,camera.position,[&](auto handle){return texture_ready(handle);});
        lighting_counts_.inputs=lighting->lights.size(); lighting_counts_.candidates=selected.candidates;
        lighting_counts_.selected=selected.lights.size(); lighting_counts_.maps=selected.maps.size();
        lighting_counts_.inactive=selected.inactive; lighting_counts_.invalid=selected.invalid;
        lighting_counts_.missing_maps=selected.missing_maps; lighting_counts_.dropped=selected.dropped;
        const auto& env=lighting->environment;
        light_constants.flags={1,unsigned(selected.lights.size()),0,0};
        light_constants.sun_direction={env.sun_direction.x,env.sun_direction.y,env.sun_direction.z,0};
        light_constants.sun_color={env.sun_color.x,env.sun_color.y,env.sun_color.z,0};
        light_constants.horizon={env.horizon.x,env.horizon.y,env.horizon.z,0};
        light_constants.zenith={env.zenith.x,env.zenith.y,env.zenith.z,0};
        light_constants.ground={env.ground.x,env.ground.y,env.ground.z,0};
        for (int i=0;i<3;++i) light_constants.irradiance_sky[i]={env.irradiance_sky[i].x,env.irradiance_sky[i].y,env.irradiance_sky[i].z,0};
        if (const auto& a=env.atmosphere; a.enabled) {
            light_constants.atmosphere_flags={1,a.classic ? 1.f : 0.f,a.hdr_scale,a.probe_ambiance};
            light_constants.atmosphere_light={a.light_color.x,a.light_color.y,a.light_color.z,a.glow_factor};
            light_constants.atmosphere_sunlit={a.sunlit.x,a.sunlit.y,a.sunlit.z,a.sun_up ? 1.f : 0.f};
            light_constants.atmosphere_blue_density={a.blue_density.x,a.blue_density.y,a.blue_density.z,a.max_y};
            light_constants.atmosphere_blue_horizon={a.blue_horizon.x,a.blue_horizon.y,a.blue_horizon.z,a.haze_density};
            light_constants.atmosphere_haze={a.haze_horizon,a.density_multiplier,a.distance_multiplier,a.cloud_shadow};
            light_constants.atmosphere_glow={a.glow_size,a.glow_focus,a.physical ? 1.f : 0.f,float((haze_table_ ? 0 : 1)|(reject_early_ ? 0 : 2)|(sun_skip_ ? 0 : 4))};
            light_constants.atmosphere_ambient={a.ambient.x,a.ambient.y,a.ambient.z,0};
            if (a.physical) {
                // The camera's height above the water sets the sky-view table's height (physical_sky.hlsl).
                const auto& p=a.physical_values;
                const float altitude=std::clamp((camera.position.y-lighting->water_height.value_or(20.f))*p.altitude_effect,1.f,50000.f);
                light_constants.physical_sun={p.sun.x,p.sun.y,p.sun.z,p.mie_g};
                light_constants.physical_moon={p.moon.x,p.moon.y,p.moon.z,lighting::physical_ground_radius+altitude};
                light_constants.physical_sun_source={p.sun_source.x,p.sun_source.y,p.sun_source.z,p.absolute ? lighting::physical_absolute_gain : 0.f};
                light_constants.physical_moon_source={p.moon_source.x,p.moon_source.y,p.moon_source.z,p.fog_scale};
                light_constants.physical_rayleigh={p.rayleigh.x,p.rayleigh.y,p.rayleigh.z,p.mie};
            }
        }
        for (std::size_t i=0;i<selected.lights.size();++i) {
            const auto& item=selected.lights[i]; const auto& source=item.light; auto& gpu=light_constants.lights[i];
            gpu.position_radius={source.position.x,source.position.y,source.position.z,source.radius*1.5f};
            gpu.color_falloff={source.color.x,source.color.y,source.color.z,source.falloff};
            if (item.projector) {
                ++lighting_counts_.projectors; const auto& p=*item.projector;
                gpu.origin_near={p.origin.x,p.origin.y,p.origin.z,p.near_distance};
                gpu.right_aspect={p.right.x,p.right.y,p.right.z,p.aspect};
                gpu.up_tangent={p.up.x,p.up.y,p.up.z,p.tangent};
                gpu.forward_far={p.forward.x,p.forward.y,p.forward.z,p.far_distance};
                const auto* texture=textures_[std::uint32_t(source.projector_texture)].texture->texture.Get();
                gpu.projector={p.focus,p.ambiance,float(item.map+1),float(texture->getDesc().mipLevels-1)};
            }
        }
    }
    // Projector shadows (doc/projector-shadows.md): which projectors cast this frame, their tiles,
    // and an atlas of the chosen quality while they are on.
    auto& projector=*projector_shadows_;
    {
        const auto now=Clock::now();
        const float elapsed=projector.last ? float(std::chrono::duration<double>(now-*projector.last).count()) : 0.f;
        projector.last=now;
        const unsigned count=lighting ? unsigned(shadow_settings_.projectors) : 0;
        const auto quality=projector_shadows::quality(shadow_settings_.projector_quality);
        std::vector<projector_shadows::Light> candidates;
        if(count)for(std::size_t i=0;i<selected.lights.size();++i)if(const auto& item=selected.lights[i];item.projector)
            candidates.push_back({item.light.id,unsigned(i),item.light.position,item.light.radius*1.5f,*item.projector,
                std::max({item.light.color.x,item.light.color.y,item.light.color.z}),item.light.falloff,avatar_scene_id(item.light.id)});
        projector.shadows=projector.selector.update(candidates,camera,float(width_)/height_,height_,count,quality,elapsed,projector.fade);
        // The full atlas is made when a projector first casts, and given back when they are turned off.
        const bool allocated=projector.size.width>16;
        const auto size=!count ? projector_shadows::AtlasSize{16,16} :
            !projector.shadows.empty() || allocated ? projector_shadows::atlas_size(quality) : projector.size;
        if(size.width!=projector.size.width || size.height!=projector.size.height)make_projector_atlas(size.width,size.height);
    }
    const auto& projector_list=projector.shadows;
    // A projector whose casters could not all be prepared casts nothing this frame (a bit per tile).
    unsigned projector_invalid=0;
    // Static probes are captured again when what they hold has changed: the static scene, the
    // lighting, a projector's image, a mesh or texture arriving, the shadow settings. A region's
    // day cycle and a turning lamp change the lighting on every frame, and a capture is twelve
    // frames of extra views for each probe. With a hold (FrameLighting::probe_refresh_hold) a
    // change is taken at once if none was taken within the hold, and otherwise when it has passed:
    // something that changes once shows at once, something that never stops shows every hold.
    const auto lighting_bytes=std::as_bytes(std::span(&light_constants,1));
    const bool probe_changed=probe_content_pending_ || probe_scene_revision_!=(lighting ? lighting->static_scene_revision : std::nullopt) ||
        probe_projector_maps_!=selected.maps || probe_lighting_state_.size()!=lighting_bytes.size() ||
        std::memcmp(probe_lighting_state_.data(),lighting_bytes.data(),lighting_bytes.size());
    const double probe_hold=lighting ? double(lighting->probe_refresh_hold) : 0.;
    const bool probe_held=probe_changed && probe_hold>0 && probe_refresh_seconds_ && seconds>=*probe_refresh_seconds_ && seconds-*probe_refresh_seconds_<probe_hold;
    if (probe_changed && !probe_held) {
        probe_scene_revision_=lighting ? lighting->static_scene_revision : std::nullopt;
        probe_projector_maps_=selected.maps;
        probe_lighting_state_.assign(lighting_bytes.begin(),lighting_bytes.end()); ++probe_content_revision_;
        probe_content_pending_=false;probe_refresh_seconds_=seconds;
    }
    frame.metrics.probe_refresh_held=unsigned(probe_held);frame.metrics.probe_revision=probe_content_revision_;
    auto probe_capture=probes_->begin(lighting && lighting->reflection_probes ? lighting->probes : std::span<const SceneProbe>{},camera.position,
        lighting ? lighting->epoch : 0,lighting && lighting->reflection_probes && lighting->automatic_probes,seconds,
        probe_scene_revision_ ? std::optional{probe_content_revision_} : std::nullopt,bounded_draw_distance(camera.draw_distance),probe_settings_.dynamic_interval);
    // The water's planar reflection is drawn as the frame's extra view, the one a probe's face has: the
    // same culling, visibility lists and pipelines, into its own target. While a probe capture is waiting
    // the two take turns, so the capture takes twice the frames and the reflection is a frame old every
    // other frame; the surface reads it through the matrix it was drawn with, so it stays in place.
    // Photo mode's transparent background (set_cutout): the avatar alone in the main view, over black; no sky, water,
    // clouds or particles. The antialiasing resolves how much of each pixel the avatar covers along with its colour,
    // and the tone mapping shows the grid where it does not, or leaves it transparent in the picture that is saved.
    const bool cutout=lighting && cutout_.load(std::memory_order_relaxed);
    // Photo mode's lens (set_depth_of_field): the scene is blurred by its distance from the focus before the
    // antialiasing resolves it. It reads the transparency lists for the depth of blended faces.
    const float lens_aperture=lens_aperture_.load(std::memory_order_relaxed),lens_focus=lens_focus_.load(std::memory_order_relaxed);
    const bool lens=lighting && is_finite(lens_aperture) && lens_aperture>0 && is_finite(lens_focus) && lens_focus>0;
    // A region's own water (water_look) moves the user's water settings; Prism's own when there is none.
    const auto water_look_now=lighting && lighting->region_water ? water_look(*lighting->region_water,bounded_water_settings(lighting->water).region) : WaterLook{};
    // Matte water shows no mirror image (water.hlsl planar_reflection fades it out by this roughness).
    if(lighting)planar_minimum_=bounded_water_settings(lighting->water).planar_minimum;
    const bool planar_setting=!cutout && lighting && lighting->water_height && is_finite(*lighting->water_height) && lighting->water.planar_reflections &&
        lighting->water.reflections>0 && camera.position.y>*lighting->water_height+.05f && region_tuned(lighting->water,water_look_now,false).roughness<.8f;
    // What of the water the main view can show decides how much is drawn. The mirrored eye sees a point of
    // the surface where the main eye sees it, so the surface reads the picture where it is on the screen:
    // only that part of the picture is drawn, and nothing when no water is in view (looking up, or from far
    // above it). Past twice the draw distance the surface has become the sky and reflects nothing. The
    // picture's view is a little wider than the main one, for a wave's tilt at the edges and for the frame
    // it is a frame old.
    constexpr float planar_margin=1.06f;
    float planar_left=1,planar_top=1,planar_right=0,planar_bottom=0; // of the picture, 0 to 1
    float planar_small=0; // the radius, per metre from the mirrored eye, under which a thing is left out
    if(planar_setting) {
        const float water=*lighting->water_height,reach=2*bounded_draw_distance(camera.draw_distance);
        const auto main_projection=camera_projection(camera,width_,height_);
        const auto inverse=XMMatrixInverse(nullptr,camera_view(camera)*main_projection);
        const auto eye=XMLoadFloat3(&camera.position);
        constexpr int steps=24;
        for(int row=0;row<=steps;++row)for(int column=0;column<=steps;++column) {
            const float u=float(column)/steps,v=float(row)/steps;
            const float down=XMVectorGetY(XMVector3Normalize(XMVector3TransformCoord(XMVectorSet(u*2-1,1-v*2,.5f,1),inverse)-eye));
            if(down>-1e-5f || (water-camera.position.y)/down>reach)continue;
            planar_left=std::min(planar_left,u);planar_right=std::max(planar_right,u);planar_top=std::min(planar_top,v);planar_bottom=std::max(planar_bottom,v);
        }
        if(planar_right>=planar_left) {
            // From the screen to the wider picture, with room for a wave's tilt and for what the grid stepped over.
            const float room=.08f+1.f/steps;
            const auto place=[&](float at,float sign) {return std::clamp(.5f+(at-.5f)/planar_margin+sign*room,0.f,1.f);};
            planar_left=place(planar_left,-1);planar_right=place(planar_right,1);planar_top=place(planar_top,-1);planar_bottom=place(planar_bottom,1);
            // Things under about five pixels across in the picture are left out of it.
            XMFLOAT4X4 p;XMStoreFloat4x4(&p,main_projection);
            const float rows=std::max(16.f,float(scene_height_)*bounded_water_settings(lighting->water).planar_resolution);
            planar_small=2.5f*2*planar_margin/(rows*p._22);
        }
    }
    // The plane in view is not water in view: on land every look downward reaches the plane, under the
    // ground and behind whatever stands on it, and the picture was drawn all the same (7.4 M triangles
    // and 0.86 ms of GPU a frame in a square with no water showing). The GPU counts the pixels of water
    // near enough to reflect anything (the query after the surface pass below), three frames late, so
    // the picture is kept up for three frames past the last report of water and starts three frames
    // after water comes into view; until then the surface reflects the sky and probes, as it does
    // without the picture.
    water_gated_in_=water_shown_ && submitted_+1-water_shown_<=frames_.size()+3;
    const bool water_showing=!water_visibility_ || !water_reported_ || water_gated_in_;
    frame.metrics.water_showing=water_showing;frame.metrics.water_pixels=water_pixels_;
    const bool planar_wanted=planar_setting && water_showing && planar_right>planar_left && planar_bottom>planar_top;
    const bool planar=planar_wanted && (!probe_capture || (planar_turn_=!planar_turn_));
    if(planar)probe_capture.reset(); // the capture keeps its place and goes on with the next frame
    if(planar_ && (!planar_wanted || (!planar && ++planar_->age>2)))planar_->valid=false;
    const float planar_height=planar ? *lighting->water_height : 0;
    const XMFLOAT3 planar_eye{camera.position.x,2*planar_height-camera.position.y,camera.position.z};
    frame.metrics.probe_capture_kind=!probe_capture ? 0u : (probe_capture->probe.flags&2) ? 2u : 1u;
    light_constants.flags.z=probes_->constants(light_constants.probes,light_constants.atmosphere_flags.w);
    if(light_culling_enabled_ && selected.lights.size()>4) {
        LightGridConstants grid{};
        grid.origin={std::floor(camera.position.x/8)*8-128,std::floor(camera.position.y/8)*8-128,
                     std::floor(camera.position.z/8)*8-128,1.f/8};
        grid.count.x=unsigned(selected.lights.size());
        for(unsigned i=0;i<grid.count.x;++i)grid.spheres[i]=light_constants.lights[i].position_radius;
        const auto bytes=std::as_bytes(std::span(&grid,1));
        if(light_grid_state_.size()!=bytes.size() || std::memcmp(light_grid_state_.data(),bytes.data(),bytes.size())) {
            const auto grid_start=stamp();begin_stage(light_culling);
            write(light_grid_constants_,&grid,sizeof(grid));
            commands->setComputeState(nvrhi::ComputeState().setPipeline(light_grid_pipeline_).addBindingSet(light_grid_binding_));
            commands->dispatch(8,8,8);
            end_stage(light_culling,grid_start);
            light_grid_state_.assign(bytes.begin(),bytes.end());
        }
        light_constants.grid_origin=grid.origin;
    }
    const auto ambient_settings=bounded_ambient_occlusion_settings(lighting ? lighting->ambient_occlusion : AmbientOcclusionSettings{.enabled=false});
    if(ambient_settings.enabled && ambient_settings.strength>0) {
        if(!ambient_occlusion_)make_ambient_occlusion();
    } else ambient_occlusion_.reset();
    auto* ambient=ambient_occlusion_.get();
    // One pass finds the sun's contact shadows and the projectors'. For the projectors it is kept while their
    // shadows are on at all, so that one coming into view does not make it again.
    const bool sun_contact=lighting && lighting->contact_shadows && shadow_mode_==shadows::Mode::on;
    const bool projector_contact=lighting && shadow_settings_.projector_contact && shadow_settings_.projectors>0;
    if(sun_contact || projector_contact) {
        if(!contact_shadows_)make_contact_shadows();
    } else contact_shadows_.reset();
    auto* contact=contact_shadows_.get();
    // Both were computed from the same frame, so one transform finds a surface in either.
    const bool contact_readable=contact && contact->valid && contact->epoch==lighting->epoch;
    if(contact_readable) {
        light_constants.ambient_occlusion_clip=contact->view_projection;
        light_constants.ambient_occlusion_eye={camera.position.x-contact->eye.x,camera.position.y-contact->eye.y,camera.position.z-contact->eye.z,0};
        light_constants.contact_shadows.x=contact->sun ? 1.f : 0.f;
    }
    // Set after the probe comparison above: these follow the camera, and must not restart captures.
    if(ambient && ambient->valid && ambient->epoch==lighting->epoch) {
        light_constants.ambient_occlusion_clip=ambient->view_projection;
        light_constants.ambient_occlusion_eye={camera.position.x-ambient->eye.x,camera.position.y-ambient->eye.y,camera.position.z-ambient->eye.z,ambient_settings.strength};
    }
    // Light found on screen: made for whichever of the two is on, and made again when that changes.
    const auto gi_settings=bounded_screen_gi_settings(lighting ? lighting->screen_gi : ScreenGISettings{.enabled=false});
    const auto mirror_settings=bounded_screen_reflection_settings(lighting ? lighting->screen_reflections : ScreenReflectionSettings{.enabled=false});
    const bool gi_on=gi_settings.enabled && gi_settings.strength>0,mirror_on=mirror_settings.enabled && mirror_settings.strength>0;
    if(gi_on || mirror_on) {
        if(!screen_space_ || screen_space_->bounce!=gi_on || screen_space_->reflections!=mirror_on)make_screen_space(gi_on,mirror_on);
    } else screen_space_.reset();
    auto* screen=screen_space_.get();
    if(screen && screen->valid && screen->epoch==lighting->epoch) {
        light_constants.screen_clip=screen->view_projection;
        light_constants.screen_eye={camera.position.x-screen->eye.x,camera.position.y-screen->eye.y,camera.position.z-screen->eye.z,gi_on ? gi_settings.strength : 0};
        const auto half=[](float value) {return std::uint32_t(DirectX::PackedVector::XMConvertFloatToHalf(value));};
        light_constants.screen_reflect={mirror_on ? mirror_settings.strength : 0,mirror_settings.roughness,8,
            std::bit_cast<float>(half(screen->jitter.x/float(scene_width_))|(half(screen->jitter.y/float(scene_height_))<<16))};
    }
    light_constants.debug_view={show_transparent_ ? 1.f : 0.f,float(std::fmod(seconds,3600.)),0,0};
    const auto rez=bounded_rez_settings(lighting ? lighting->rez : RezSettings{.style=RezStyle::off});
    light_constants.rez_effect={float(unsigned(rez.style)),rez.duration,rez.strength,float(world_clock::raw())};
    // Skin is shaded as skin while any avatar drawn as geometry is near enough to show it.
    const auto skin_settings=bounded_skin_settings(lighting ? lighting->skin : SkinSettings{.enabled=false});
    light_constants.debug_view.z=skin_settings.show ? 1.f : 0.f;
    const XMFLOAT3 skin_scatter{skin_settings.distance*.001f,skin_settings.distance*.001f*skin_scatter_green,skin_settings.distance*.001f*skin_scatter_blue};
    bool skin_near=false;
    if(skin_settings.enabled && (skin_settings.strength>0 || skin_settings.transmission>0)) {
        const float reach=skin_settings.range+4;
        for(std::size_t i=0;i<instances.size() && !skin_near;++i) {
            const auto& object=instances[i];
            skin_near=object.avatar && !object.hud && !object.impostor &&
                XMVectorGetX(XMVector3LengthSq(XMLoadFloat3(&object.avatar_root)-XMLoadFloat3(&camera.position)))<reach*reach;
        }
    }
    if(skin_near) {
        light_constants.skin_scatter={skin_scatter.x,skin_scatter.y,skin_scatter.z,1};
        light_constants.skin_amount={skin_settings.strength,skin_settings.transmission,skin_settings.range,0};
    }
    // The extra targets and passes are only for the spread of light under the surface. They are
    // kept for a while after the last avatar leaves the range, so one at its edge does not rebuild them.
    const bool skin_spread=skin_near && skin_settings.strength>0;
    if(skin_spread) {
        if(!skin_)make_skin();
        skin_->idle=0;
    } else if(skin_ && (!skin_settings.enabled || skin_settings.strength<=0 || ++skin_->idle>600))skin_.reset();
    auto* skin=skin_spread ? skin_.get() : nullptr;
    // Hair is shaded as hair within its range (scene.hlsl, hair_*); Show hair surfaces tints it either way.
    const auto hair_settings=bounded_hair_settings(lighting ? lighting->hair : HairSettings{.enabled=false});
    light_constants.debug_view.w=hair_settings.show ? 1.f : 0.f;
    if(hair_settings.enabled) {
        light_constants.hair_shading={1,hair_settings.range,hair_settings.shine,hair_settings.roughness};
        light_constants.hair_light={hair_settings.backlight,hair_settings.depth*.01f,hair_settings.detail,hair_settings.color};
        light_constants.hair_more={hair_settings.ambient,hair_settings.volume,hair_settings.tint,hair_settings.scattering};
        if(hair_settings.styled) {
            light_constants.hair_style={1,hair_settings.streaks,hair_settings.strands,0};
            light_constants.hair_rim={hair_settings.rim,6-5*hair_settings.rim_width,.7f*hair_settings.rim_color,hair_settings.rim_sky-1};
        }
    }
    // Volumetric fog only lies over a region's sky; it is built once the shadow maps are drawn, below.
    const auto fog_settings=bounded_volumetric_fog_settings(lighting ? lighting->volumetric_fog : VolumetricFogSettings{.enabled=false});
    // Under the water the same volume holds the sunlight the water scatters toward the eye instead
    // (fog_volume.hlsl), which needs no sky of the region's own. It is kept a while after the last use,
    // so that bobbing at the surface does not make it again and again.
    const bool render_water=lighting && lighting->water_height && is_finite(*lighting->water_height);
    const bool underwater=render_water && camera.position.y<*lighting->water_height;
    const auto water_tuning=region_tuned(render_water ? lighting->water : WaterSettings{},water_look_now,underwater);
    const bool fog_water=underwater && water_tuning.god_rays>0;
    const bool fog_air=!underwater && fog_settings.enabled && lighting && lighting->environment.atmosphere.enabled;
    if(fog_air || fog_water) {
        if(!volumetric_fog_)make_volumetric_fog();
        fog_idle_=0;
    } else if(volumetric_fog_ && ++fog_idle_>600)volumetric_fog_.reset();
    auto* fog=fog_air || fog_water ? volumetric_fog_.get() : nullptr;
    if(render_water && !water_)water_=std::make_unique<WaterRenderer>(device_);
    light_constants.water_light=render_water ? XMFLOAT4{*lighting->water_height,water_tuning.caustics*std::min(water_tuning.wave_strength,1.f),1/water_tuning.clarity,1} : XMFLOAT4{};
    light_constants.water_caustic={1/WaterRenderer::caustic_tile(water_tuning),water_tuning.god_rays,bounded_draw_distance(camera.draw_distance),water_look_now.underwater/water_tuning.underwater_clarity};
    light_constants.water_tint={water_look_now.colour[0],water_look_now.colour[1],water_look_now.colour[2],1};
    light_constants.water_absorb={water_look_now.absorption[0],water_look_now.absorption[1],water_look_now.absorption[2],0};
    const bool cloud_panorama=prepare_cloud_panorama(lighting,camera,render_water && water_tuning.cloud_reflections && water_tuning.reflections>0,light_constants.cloud_reflection,light_constants.cloud_drift);
    write(lighting_buffer_,&light_constants,sizeof(light_constants));
    auto light_binding=nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,lighting_buffer_))
        .addItem(nvrhi::BindingSetItem::Sampler(0,projector_sampler_))
        .addItem(nvrhi::BindingSetItem::Sampler(1,legacy_sampler_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(32,brdf_lut_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(33,probes_->radiance()))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(34,probes_->irradiance()))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(35,legacy_lut_))
        .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(36,light_grid_))
        .addItem(ambient ? nvrhi::BindingSetItem::Texture_SRV(37,ambient->result) :
            nvrhi::BindingSetItem::Texture_SRV(37,white_texture_,sampled_format(white_texture_,false)))
        .addItem(contact ? nvrhi::BindingSetItem::Texture_SRV(38,contact->result) :
            nvrhi::BindingSetItem::Texture_SRV(38,white_texture_,sampled_format(white_texture_,false)))
        .addItem(contact ? nvrhi::BindingSetItem::Texture_SRV(49,contact->projectors) :
            nvrhi::BindingSetItem::Texture_SRV(49,white_texture_,sampled_format(white_texture_,false)))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(39,fog ? fog->shadow : fog_fallback_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(40,fog ? fog->light : fog_fallback_))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(41,physical_sky_->view)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(42,physical_sky_->summary))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(43,physical_sky_->transmittance)).addItem(nvrhi::BindingSetItem::Texture_SRV(50,physical_sky_->haze))
        .addItem(render_water ? nvrhi::BindingSetItem::Texture_SRV(44,water_->caustics()) :
            nvrhi::BindingSetItem::Texture_SRV(44,white_texture_,sampled_format(white_texture_,false)))
        .addItem(screen ? nvrhi::BindingSetItem::Texture_SRV(45,screen->depth) :
            nvrhi::BindingSetItem::Texture_SRV(45,white_texture_,sampled_format(white_texture_,false)))
        .addItem(screen && screen->bounce ? nvrhi::BindingSetItem::Texture_SRV(46,screen->bounced) :
            nvrhi::BindingSetItem::Texture_SRV(46,white_texture_,sampled_format(white_texture_,false)))
        .addItem(screen && screen->reflections ? nvrhi::BindingSetItem::Texture_SRV(47,screen->reflected) :
            nvrhi::BindingSetItem::Texture_SRV(47,white_texture_,sampled_format(white_texture_,false)))
        .addItem(skin ? nvrhi::BindingSetItem::Texture_SRV(48,skin->change) :
            nvrhi::BindingSetItem::Texture_SRV(48,white_texture_,sampled_format(white_texture_,false)))
        .addItem(cloud_panorama ? nvrhi::BindingSetItem::Texture_SRV(51,cloud_panorama_[0]) :
            nvrhi::BindingSetItem::Texture_SRV(51,white_texture_,sampled_format(white_texture_,false)))
        .addItem(cloud_panorama ? nvrhi::BindingSetItem::Texture_SRV(52,cloud_panorama_[1]) :
            nvrhi::BindingSetItem::Texture_SRV(52,white_texture_,sampled_format(white_texture_,false)))
        .addItem(nvrhi::BindingSetItem::Sampler(2,wrap_sampler_));
    for (unsigned i=0;i<lighting::max_projector_maps;++i) {
        auto* texture=i<selected.maps.size() ? textures_[std::uint32_t(selected.maps[i])].texture->texture.Get() : white_texture_.Get();
        auto item=nvrhi::BindingSetItem::Texture_SRV(0,texture,sampled_format(texture,true)); item.setArrayElement(i);
        light_binding.addItem(item);
    }
    frame.lighting_binding=device_->createBindingSet(light_binding,lighting_layout_);
    check(bool(frame.lighting_binding),"lighting binding creation failed");
    frame.metrics.hdr_scene_bytes=std::uint64_t(scene_width_)*scene_height_*8;
    frame.metrics.light_constant_bytes=sizeof(light_constants);
    // Asset copies are submitted independently on the copy queue.
    frame.metrics.scene_update_ms=scene_update_ms_;
    if (diagnostics) {
        std::lock_guard lock(resources_);
        frame.metrics.ready_meshes=unsigned(std::count_if(meshes_.begin(),meshes_.end(),[](const auto& s){return s.mesh && s.mesh->ready;}));
        frame.metrics.ready_textures=unsigned(std::count_if(textures_.begin(),textures_.end(),[](const auto& s){return s.texture && s.texture->ready;}));
    }
    last_texture_staging_reserved_=uploader_->staging_bytes();
    frame.metrics.texture_staging_bytes=last_texture_staging_reserved_;
    if (detailed) frame.metrics.lighting_prepare_ms=milliseconds(lighting_start,Clock::now());
    const auto shadow_cull_start=stamp();
    auto sun=lighting ? lighting->environment.sun_direction : XMFLOAT3{};
    const auto sun_color=lighting ? lighting->environment.sun_color : XMFLOAT3{};
    const bool render_shadows=shadow_mode_!=shadows::Mode::off && lighting &&
        is_finite(sun_color.x) && is_finite(sun_color.y) && is_finite(sun_color.z) &&
        (sun_color.x>0 || sun_color.y>0 || sun_color.z>0);
    // Sun step (ShadowSettings::sun_step): the maps, and all that is fitted to the sun below, keep the sun they have
    // until the sun is that far from it. Faces are lit from where the sun is. The angle is the length between the two
    // directions: a cosine this near one is past what a float holds.
    if(render_shadows && shadow_settings_.sun_step>0) {
        const auto held=XMLoadFloat3(&shadows_->sun);
        if(XMVectorGetX(XMVector3LengthSq(held))>0 && XMVectorGetX(XMVector3Length(XMVector3Normalize(held)-XMVector3Normalize(XMLoadFloat3(&sun))))<
            XMConvertToRadians(shadow_settings_.sun_step))sun=shadows_->sun;
        else shadows_->sun=sun;
    } else shadows_->sun={};
    auto cascades=shadows::fit(camera,float(width_)/height_,render_shadows ? sun : XMFLOAT3{},shadow_settings_.detail_range,
        shadow_grid_hold_ ? &shadows_->grids : nullptr);
    // A probe's faces, and its shadow map with them, reach probe_far from the probe and no farther (ProbeSettings::distance).
    const float probe_far=std::min(bounded_draw_distance(camera.draw_distance),probe_settings_.distance);
    if(render_shadows && probe_capture) cascades[shadows::probe_map]=shadows::fit_probe(probe_capture->probe.position,
        std::max(probe_far,probe_capture->probe.near_clip+1),sun);
    // A capture takes twelve frames, one face each in two passes of six. The probe's map covers
    // every caster within the draw distance of the probe, so it is drawn for the first face and
    // the other eleven share it, with the cascade it was drawn with. A caster that moves during
    // the capture keeps its first shadow until the next capture, which a static probe then owes
    // (its revision changed) and a dynamic one takes anyway. A sun that jumps (a new time of day)
    // redraws it; a day cycle moves the sun a few thousandths of a degree in twelve frames. The
    // first face of the first pass always draws, so the map never comes from another capture.
    const auto same_sun=[](const XMFLOAT3& a,const XMFLOAT3& b) {
        const auto x=XMVector3Normalize(XMLoadFloat3(&a)),y=XMVector3Normalize(XMLoadFloat3(&b));
        return XMVectorGetX(XMVector3Dot(x,y))>=.9999905f; // a quarter of a degree
    };
    const bool share_probe_shadow=render_shadows && probe_capture && probe_shadow_reuse_enabled_ &&
        (probe_capture->face!=0 || probe_capture->radiance) &&
        cascades[shadows::probe_map].valid && shadows_->probe_cached && shadows_->probe_id==probe_capture->probe.id &&
        shadows_->probe_lifetime==probe_capture->probe.lifetime && shadows_->probe_slot==probe_capture->slot &&
        shadows_->probe_epoch==lighting->epoch && same_sun(shadows_->probe_sun,sun);
    frame.metrics.shadow_mode=unsigned(shadow_mode_);
    frame.metrics.shadow_map_bytes=std::uint64_t(shadows::resolution)*shadows::resolution*shadows::layer_count*4;
    frame.metrics.shadow_map_allocation_bytes=shadows_->allocation_bytes;
    // Maps of light through the nearest avatar's hair (hair_depth.h): which lights draw them, and of whom. The sun's
    // only while it casts shadows. The instances' pass below marks that avatar's parts as casters into the tiles.
    auto& hair_maps=*hair_depth_;unsigned hair_bits=0;
    {
        const auto now=Clock::now();
        const float elapsed=hair_maps.last ? float(std::chrono::duration<double>(now-*hair_maps.last).count()) : 0.f;
        hair_maps.last=now;
        hair_bits=hair_maps.planner.plan(selected.lights,render_shadows ? sun : XMFLOAT3{},unsigned(hair_settings.lights),elapsed,
                                          hair_settings.enabled && hair_settings.opacity>0 && lighting);
    }
    const SceneId hair_subject=hair_maps.planner.subject();const auto hair_focus=hair_maps.planner.focus();
    constexpr unsigned hair_shift=shadows::map_count+projector_shadows::max_slots;
    // A part of that avatar near enough the focus to show in its tiles; a move of half a metre since it was placed is allowed.
    const auto in_hair_focus=[&](const Instance& instance,const XMFLOAT4& sphere) {
        if(!hair_bits || instance.avatar!=hair_subject)return false;
        const float x=sphere.x-hair_focus.x,y=sphere.y-hair_focus.y,z=sphere.z-hair_focus.z,reach=sphere.w+hair_focus.w+.5f;
        return x*x+y*y+z*z<reach*reach;
    };
    const bool hair_heads=hair_settings.enabled;const float hair_range=hair_settings.range;
    if(detailed)frame.metrics.shadow_cull_ms=milliseconds(shadow_cull_start,Clock::now());
    // Contiguous segments of the recording phase, so no stretch is left untimed.
    auto segment_start=record_start;
    const auto segment=[&](unsigned index) {
        if(!detailed)return;
        const auto now=Clock::now();frame.metrics.record_segment_ms[index]=milliseconds(segment_start,now);segment_start=now;
    };
    segment(0);
    const auto draw_prepare_start=stamp();
    const UINT back = swapchain_->GetCurrentBackBufferIndex();
    nvrhi::ITexture* resolved_target = ui ? ui_scene_.Get() : backbuffers_[back].Get();
    nvrhi::IFramebuffer* resolved_framebuffer = ui ? ui_scene_framebuffer_.Get() : framebuffers_[back].Get();
    nvrhi::ITexture* scene_target = lighting ? hdr_scene_.Get() : resolved_target;
    nvrhi::IFramebuffer* scene_framebuffer = lighting ? hdr_framebuffer_.Get() : resolved_framebuffer;
    const XMMATRIX view = camera_view(camera);
    const XMMATRIX projection = camera_projection(camera,width_,height_);
    const auto view_projection=view*projection;
    // Geometry is drawn relative to the eye of each view (camera.h eye_relative), so these take
    // positions in that space; the world-space matrices remain for culling and screen effects.
    auto centered=camera;centered.position={};
    const auto relative_view_projection=camera_view(centered)*projection;
    // The cover of a cut-out avatar is resolved by the antialiasing and read from the transparency lists: both are on for it.
    // Motion blur needs the antialiasing's motion, so it turns the antialiasing on too. Not behind a cut-out avatar.
    const auto blur_settings=bounded_motion_blur_settings(lighting ? lighting->motion_blur : MotionBlurSettings{});
    const bool blur_wanted=lighting && !cutout && blur_settings.enabled && (blur_settings.camera || blur_settings.objects);
    if(lighting && (lighting->temporal_aa || cutout || lens || blur_wanted)) {
        if(!temporal_aa_)make_temporal_aa();
    } else {depth_of_field_.reset();temporal_aa_.reset();}
    if(lens) {if(!depth_of_field_)make_depth_of_field();}
    else depth_of_field_.reset();
    if(temporal_aa_ && blur_wanted) {if(!temporal_aa_->blur)make_motion_blur();}
    else if(temporal_aa_)temporal_aa_->blur.reset();
    auto* taa=temporal_aa_.get();
    XMFLOAT2 jitter{};
    bool taa_history=false;
    XMFLOAT4X4 sky_to_previous_clip{}; // the camera's turn since the last frame, for the sky (temporal_aa.hlsl)
    // DLSS takes the resolve where it runs. Photo mode's cut-out and lens keep the viewer's own: DLSS has no matte.
    if(taa && dlss_wanted_ && !cutout && !lens && !dlss_tried_) {
        dlss_tried_=true;std::string why;
        dlss_=Dlss::load(static_cast<ID3D12Device*>(device_->getNativeObject(nvrhi::ObjectTypes::D3D12_Device).pointer),why);
        std::cout << "DLSS: " << (dlss_ ? std::string("started") : why) << std::endl;
        if(!dlss_)dlss_unavailable_=true;
    }
    const bool upscale=taa && dlss_wanted_ && dlss_ && !dlss_refused_ && !cutout && !lens;
    if(taa) {
        const auto distance=XMLoadFloat3(&camera.position)-XMLoadFloat3(&taa->previous_camera.position);
        // Neither resolve can take up the other's history.
        taa_history=cutout==cutout_drawn_ && upscale==dlss_drawn_ && taa->valid && taa->epoch==lighting->epoch && XMVectorGetX(XMVector3LengthSq(distance))<16.f*16.f &&
            std::abs(std::remainder(camera.yaw-taa->previous_camera.yaw,XM_2PI))<.75f &&
            std::abs(camera.pitch-taa->previous_camera.pitch)<.75f;
        if(!taa_history)taa->sequence=0;
        // Twice the positions when the scene has a quarter of the window's pixels, so they still reach each of the window's.
        const unsigned phases=resolution_scale_<.7f ? 32 : 16;
        const unsigned sample=(taa->sequence++%phases)+1;
        jitter={TemporalAA::halton(sample,2)-.5f,TemporalAA::halton(sample,3)-.5f};
        const XMFLOAT4 constants{2*jitter.x/float(scene_width_),-2*jitter.y/float(scene_height_),1.f/float(scene_width_),1.f/float(scene_height_)};
        write(taa->jitter,&constants,sizeof(constants));
        scene_framebuffer=taa->framebuffer;
    }
    cutout_drawn_=cutout;
    if(skin && taa && skin->motion!=taa->motion.Get()) make_skin_temporal(*skin,*taa);
    else if(skin_ && !taa && skin_->motion) {
        skin_->temporal_framebuffer=nullptr;skin_->temporal[0]=skin_->temporal[1]=nullptr;skin_->motion=nullptr;
    }
    // Where the main view's opaque faces draw.
    nvrhi::IFramebuffer* opaque_framebuffer=skin ? (taa ? skin->temporal_framebuffer.Get() : skin->framebuffer.Get()) : scene_framebuffer;
    if(lighting && (exact_transparency_ || cutout || lens)) {
        if(!transparency_)make_transparency();
    } else transparency_.reset();
    auto* oit=transparency_.get();
    if(oit) {
        // A pixel with every layer taken loses what comes after, so the layers grow by four while more than one pixel
        // in a thousand is full, and come down by four once fewer than one in four thousand has come within four of the
        // limit for 600 frames. Only from frames drawn with the present layers.
        if(oit->fresh) {
            oit->fresh=false;const auto pixels=std::uint64_t(scene_width_)*scene_height_;
            if(oit->full*std::uint64_t(1000)>pixels && oit->layers<oit->ceiling) {transparency_pool(*oit,std::min(oit->layers+4,oit->ceiling));oit->idle=0;}
            else if(oit->near_full*std::uint64_t(4000)<pixels && oit->layers>oit->floor) {
                if(++oit->idle>600) {transparency_pool(*oit,std::max(oit->layers-4,oit->floor));oit->idle=0;}
            } else oit->idle=0;
        }
    }
    if(oit && !taa) {
        oit->temporal_store[0]=oit->temporal_store[1]=oit->temporal_cover[0]=oit->temporal_cover[1]=nullptr;
        oit->temporal_store_culled=oit->temporal_cover_culled=nullptr;
        oit->temporal_resolve[0]=oit->temporal_resolve[1]=nullptr;
    }
    else if(oit && !oit->temporal_store[0]) make_transparency_temporal(*oit,*taa);
    // Set while the blended faces are drawn depth-only, ahead of filling the lists.
    bool covering=false;
    // The main view's single-sided blended faces listed apart by GPU visibility and drawn with back faces culled.
    const bool blend_cull=oit && oit->store_culled && blend_cull_;
    // Tiles of deep lists shaded 2 x 2 in the fill, at the rates the last frame's composite found (oit_rate.hlsl);
    // rate_pass finds this frame's for the next.
    const bool rate_pass=oit && oit->rate_pipeline && blend_coarse_,blend_coarse=rate_pass && oit->rate_ready && (!taa || oit->coarse_temporal_framebuffer);
    // The opaque faces shaded at the rates the last frame's picture gave (opaque_rate.hlsl); opaque_rate_pass finds
    // this frame's for the next. Not for a cut-out avatar, whose last picture was the whole scene.
    if(lighting && variable_rate_shading_ && !cutout) {if(!shading_rates_)make_shading_rates();}
    else shading_rates_.reset();
    auto* const opaque_rates=shading_rates_ && shading_rates_->pipeline ? shading_rates_.get() : nullptr;
    const bool opaque_coarse=opaque_rates && opaque_rates->ready;
    // The image's rate for every opaque face.
    const auto coarse_shading=nvrhi::VariableRateShadingState().setEnabled(true).setShadingRate(nvrhi::VariableShadingRate::e1x1)
        .setPipelinePrimitiveCombiner(nvrhi::ShadingRateCombiner::Passthrough).setImageCombiner(nvrhi::ShadingRateCombiner::Override);
    const auto jittered_projection=taa ? projection*XMMatrixTranslation(2*jitter.x/float(scene_width_),-2*jitter.y/float(scene_height_),0) : projection;
    const auto jittered_view_projection=taa ? view*jittered_projection : view_projection;
    const ViewFrustum main_frustum(view_projection,camera);
    const auto probe_view=probe_capture ? ReflectionProbes::view(*probe_capture) : XMMatrixIdentity();
    const float probe_near=probe_capture ? std::max(.1f,probe_capture->probe.near_clip) : .1f;
    const auto probe_projection=XMMatrixPerspectiveFovLH(XM_PIDIV2,1,probe_near,std::max(probe_far,probe_near+1));
    // A face is probe_resolution texels across a right angle, so a sphere of radius r at distance d from the probe is
    // r * probe_resolution / d texels wide in it, the same in every face. One under ProbeSettings::small_objects of them
    // is left out; one that holds the probe never is.
    const float probe_small=probe_capture ? probe_settings_.small_objects/float(probe_resolution) : 0;
    const auto probe_large=[&](const XMFLOAT4& sphere) {
        const float x=sphere.x-probe_capture->probe.position.x,y=sphere.y-probe_capture->probe.position.y,z=sphere.z-probe_capture->probe.position.z;
        return sphere.w*sphere.w>=probe_small*probe_small*(x*x+y*y+z*z);
    };
    // The probe's own shadow map leaves out by the same measure: a caster's shadow lies on the line through it along
    // the sun, as wide as the caster, so it is nowhere nearer the probe than that line is, and one under
    // small_objects texels of a face at that distance is not drawn. The map was 18.8 M triangles on one frame of
    // each capture at a busy place, 1.4 ms on that frame, three times a second (2026-12-06).
    XMFLOAT3 probe_sun;XMStoreFloat3(&probe_sun,XMVector3Normalize(XMLoadFloat3(&sun)));
    const auto probe_shadow_large=[&](const XMFLOAT4& sphere) {
        const float x=sphere.x-probe_capture->probe.position.x,y=sphere.y-probe_capture->probe.position.y,z=sphere.z-probe_capture->probe.position.z;
        const float along=x*probe_sun.x+y*probe_sun.y+z*probe_sun.z;
        return sphere.w*sphere.w>=probe_small*probe_small*std::max(0.f,x*x+y*y+z*z-along*along);
    };
    // The planar reflection's view is the main one mirrored in the water plane, from the eye's mirror
    // image, a little wider (planar_margin). Mirroring reverses the winding, as a cube face does.
    const auto planar_large=[&](const XMFLOAT4& sphere) {
        const float x=sphere.x-planar_eye.x,y=sphere.y-planar_eye.y,z=sphere.z-planar_eye.z;
        return sphere.w*sphere.w>planar_small*planar_small*(x*x+y*y+z*z);
    };
    const auto planar_relative_view_projection=XMMatrixScaling(1,-1,1)*camera_view(centered)*projection*XMMatrixScaling(1/planar_margin,1/planar_margin,1);
    const auto planar_view_projection=XMMatrixTranslation(-planar_eye.x,-planar_eye.y,-planar_eye.z)*planar_relative_view_projection;
    XMFLOAT4X4 main_view;XMStoreFloat4x4(&main_view,view);
    const XMFLOAT3 planar_forward{-main_view._13,main_view._23,-main_view._33};
    const auto probe_view_projection=planar ? planar_view_projection : probe_view*probe_projection;
    const XMFLOAT3 probe_eye=planar ? planar_eye : probe_capture ? probe_capture->probe.position : XMFLOAT3{};
    auto probe_relative_view_projection=planar ? planar_relative_view_projection : probe_projection;
    if(probe_capture) {auto centered_probe=*probe_capture;centered_probe.probe.position={};probe_relative_view_projection=ReflectionProbes::view(centered_probe)*probe_projection;}
    // A planar reflection shows only what the eye could see: the main view's draw distance, from the eye itself,
    // not the projection's far plane (world_far_clip), which reaches past it.
    const ViewFrustum probe_frustum=planar ? ViewFrustum(probe_view_projection,camera) : ViewFrustum(probe_view_projection);
    if(!preparation_)preparation_=std::make_unique<PreparationState>();
    auto& scratch=*preparation_;
    // The frame waits for this thread and its pool; the pose workers beside them have time to spare.
    if(static thread_local bool raised=false;raised!=draw_priority_) {counters::raise_thread(draw_priority_);raised=draw_priority_;}
    using Draw=PreparationState::Draw;
    auto& prepared=scratch.prepared;prepared.resize(instances.size());
    scratch.transforms.resize(instances.size());
    const auto reset_prepared=[](PreparationState::PreparedInstance& p) {p.valid=p.main_visible=p.probe_visible=p.hud_visible=p.centers=false;p.skin_finite=true;p.shadow_mask=0;p.impostor_capture=-1;};
    if(!prepared_reset_in_pass_)for(auto& p:prepared)reset_prepared(p);
    const auto capture_only=[&](std::size_t i){return impostors_ && impostors_->suppressed[i];};
    bool gpu_scene=indirect_ && gpu_visibility_ && cross_page_indirect_ && !force_direct_submission_ && instances.size()<=scene_table_limit_;
    frame.metrics.visibility_record_limit=scene_table_limit_;frame.metrics.visibility_budget_bytes=scene_table_budget_;
    // Where the sun's shadows are received this frame (shadows::Receivers): the main view, and the water's planar
    // reflection when it is drawn, which is lit under the same maps. A caster whose shadow reaches neither is left
    // out of the view's own maps: the detail map and the cascades (settle_caster). The agent switch
    // debug.shadow_reach false leaves them all in, as before 2026-12-04.
    shadows::Receivers shadow_receivers;
    constexpr unsigned view_maps=3u|(1u<<shadows::detail_map),ring_bit=1u<<shadows::ring_map;
    const float reach_margin=shadows::receiver_guard(cascades[1].extent);
    if(render_shadows && shadow_reach_ && cascades[0].valid) {
        shadow_receivers.view=cascades[0].view;
        shadow_receivers.add(view_projection,view_projection,shadows::distance);
        if(planar) {
            const XMFLOAT4 surface{0,1,0,-planar_height};
            shadow_receivers.add(planar_view_projection,view_projection,2*bounded_draw_distance(camera.draw_distance),&surface);
        }
    }
    // The cached rings (shadows.h ring_radius, ShadowState::Ring): which are in use, whether one is due, and the
    // part of the one being drawn that this frame draws, as the map shadows::ring_map. A ring is due at once when
    // nothing of it can be used (never drawn, the camera a slack away, the sun a degree away), and then it is
    // drawn whole. It is due when the camera is half a slack away or the sun a quarter of a degree; and, its
    // interval since the last drawing gone, when its casters are not the ones it was drawn with or one of them
    // moved. Those that move right by the camera alone wait eight intervals. One ring is drawn at a time: there
    // is one spare layer.
    auto& shadow_state=*shadows_;
    unsigned ring_mode=0;
    if(render_shadows) {
        const float draw_range=bounded_draw_distance(camera.draw_distance);
        if(shadow_settings_.cache_middle)ring_mode|=1;
        if(shadow_settings_.distance>shadows::ring_radius[0] && draw_range>shadows::ring_radius[0])ring_mode|=2;
        if(shadow_settings_.distance>shadows::ring_radius[1] && draw_range>shadows::ring_radius[1])ring_mode|=4;
    }
    if(ring_mode!=shadow_state.ring_mode) {
        shadow_state.ring_mode=ring_mode;shadow_state.rings={};shadow_state.drawing=-1;shadow_state.free_layers.clear();
        for(unsigned layer=shadows::first_ring_layer;layer<shadows::layer_count;++layer)shadow_state.free_layers.push_back(layer);
    }
    if(ring_mode&1)cascades[1].valid=false; // the first ring stands in for it
    const auto apart=[](const XMFLOAT3& a,const XMFLOAT3& b) {const float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;return std::sqrt(x*x+y*y+z*z);};
    if(shadow_state.drawing>=0 && apart(camera.position,shadow_state.rings[shadow_state.drawing].next_eye)>shadows::ring_slack(unsigned(shadow_state.drawing))) {
        shadow_state.free_layers.push_back(shadow_state.drawing_layer);shadow_state.drawing=-1; // the camera has left it behind
    }
    if(ring_mode && shadow_state.drawing<0) {
        const auto interval=std::uint64_t(std::max(1.f,shadow_settings_.ring_interval));
        int choice=-1;bool choice_whole=false;double choice_score=0;
        for(unsigned k=0;k<shadows::ring_count;++k)if(ring_mode&(1u<<k)) {
            auto& ring=shadow_state.rings[k];
            const bool drawn=ring.layer>=0;
            const float moved=drawn ? apart(camera.position,ring.front_eye) : 0;
            const auto turned=[&](float cosine) {
                return XMVectorGetX(XMVector3Dot(XMVector3Normalize(XMLoadFloat3(&ring.front_sun)),XMVector3Normalize(XMLoadFloat3(&sun))))<cosine;
            };
            const bool whole=!drawn || moved>shadows::ring_slack(k) || turned(.9998477f); // a degree
            const std::uint64_t period=interval<<k,age=submitted_-ring.started;
            const bool timed=age>=period;
            const bool due=whole || moved>shadows::ring_slack(k)*.5f || turned(.9999905f) || // a quarter of a degree
                (timed && (!shadow_ring_idle_ || ring.moved_far || ring.key!=ring.front_key)) || (ring.moved_near && age>=8*period);
            if(due)frame.metrics.shadow_rings_due|=1u<<k;
            else if(timed)frame.metrics.shadow_rings_idle|=1u<<k;
            const double score=whole ? 1e12+double(age) : double(age)/double(period);
            if(due && (choice<0 || score>choice_score)) {choice=int(k);choice_whole=whole;choice_score=score;}
        }
        if(choice>=0 && !shadow_state.free_layers.empty()) {
            auto& ring=shadow_state.rings[choice];
            ring.next=shadows::fit_ring(camera.position,unsigned(choice),sun,shadow_grid_hold_ ? &ring.grid : nullptr);
            if(ring.next.valid) {
                shadow_state.drawing=choice;shadow_state.drawing_layer=shadow_state.free_layers.back();shadow_state.free_layers.pop_back();
                shadow_state.part=0;shadow_state.whole=choice_whole;
                shadow_state.parts=choice_whole || !shadow_ring_parts_ ? 1u : unsigned(std::clamp<std::uint64_t>((interval<<choice)/2,1,16));
                ring.next_eye=camera.position;ring.next_sun=sun;ring.next_key=ring.key;ring.started=submitted_;ring.moved_far=ring.moved_near=false;
            }
        }
    }
    const unsigned ring_parts=shadow_state.drawing>=0 ? shadow_state.parts : 0,ring_part=shadow_state.part;
    if(shadow_state.drawing>=0)cascades[shadows::ring_map]=shadow_state.rings[shadow_state.drawing].next;
    std::array<float,shadows::ring_count> ring_reach{},ring_core{},ring_small{};
    for(unsigned k=0;k<shadows::ring_count;++k) {
        ring_reach[k]=shadows::ring_radius[k]+shadows::ring_slack(k);ring_core[k]=k ? shadows::ring_radius[k-1]*.5f : 8.f;
        ring_small[k]=shadow_settings_.small_casters*shadows::ring_extent(k)/float(shadows::resolution);
        if((ring_mode&(1u<<k)) && shadow_state.rings[k].layer>=0)frame.metrics.shadow_rings_valid|=1u<<k;
    }
    unsigned visibility_reasons=instances.size()>scene_table_limit_ ? 1u : 0u;
    // Runs fn(first,last,range) over [0,count) in contiguous ascending ranges, one per worker, on the
    // preparation pool and returns how many ranges ran. fn may only write state owned by its range.
    // `site` names the pass, which keeps its own division of the instances (PreparationState::Partition).
    const auto pooled=[&](unsigned site,std::size_t count,const auto& fn)->unsigned {
        if(count<2048 || !scratch.worker_count) {fn(std::size_t(0),count,0u);return 1;}
        const auto ranges=scratch.worker_count;
        if(!draw_fork_join_) {
            // The pool these passes ran on before, kept for measuring against (set_draw_fork_join).
            if(!scratch.legacy_workers)scratch.legacy_workers=std::make_unique<avatar::Pool>(ranges,"Draw workers (old)");
            struct Range {
                const std::remove_reference_t<decltype(fn)>* work;
                std::size_t first,last;unsigned index;
                static void run(void* p,std::stop_token) {const auto& r=*static_cast<Range*>(p);(*r.work)(r.first,r.last,r.index);}
            };
            std::array<Range,PreparationState::max_workers> list{};std::array<avatar::PoseJob,PreparationState::max_workers> jobs{};
            for(unsigned i=0;i<ranges;++i) {list[i]={&fn,count*i/ranges,count*(i+1)/ranges,i};jobs[i]={&list[i],Range::run};}
            check(scratch.legacy_workers->begin(std::span(jobs).first(ranges)),"render preparation pool busy");
            scratch.legacy_workers->wait(true);
            return ranges;
        }
        if(!scratch.workers)scratch.workers=std::make_unique<ForkJoin>(ranges,"Draw workers");
        scratch.workers->set_raised(draw_priority_);
        auto& part=scratch.divide(site,count,ranges,draw_balance_);
        scratch.workers->run(ranges,[&](unsigned range) {
            const auto start=Clock::now();
            fn(part.bounds[range],part.bounds[range+1],range);
            part.ms[range]=milliseconds(start,Clock::now());
        });
        if(draw_balance_)PreparationState::balance(part);
        return ranges;
    };
    // Matching this frame's instances to the objects kept from the last one. It runs further down, on
    // this thread, while the pool computes transforms, bounds and frustum tests: this reads instances
    // and meshes and writes the indirect state; that reads instances and meshes and writes its own
    // records, and neither reads what the other writes.
    double retain_ms=0;
    // First, on the pool, whether the list is last frame's but for some meshes and content revisions:
    // the same identities in the same places, read beside three arrays of what each place published.
    // Then only those places are matched again. A list that moved, a mesh event since the last
    // matching and an impostor capture (which keeps places from publishing) take the walk over
    // every object instead, as does the first frame.
    bool match_changes=false;
    // Places that are there for a capture alone (an impostor's or a picture's) publish nothing. They are
    // the list's tail (prepare_impostors, add_picture_captures), and they are other avatars' parts every
    // frame: the places before them are the ones that are matched, and a tail of another length or
    // other parts does not make the list a new one. `published` is how many places come before it.
    std::size_t published=instances.size();bool capture_tail=true;
    if(impostors_) {
        const auto& only=impostors_->suppressed;
        published=std::min(published,std::size_t(std::find(only.begin(),only.end(),true)-only.begin()));
        capture_tail=std::find(only.begin()+std::ptrdiff_t(published),only.end(),false)==only.end();
    }
    const auto find_changes=[&] {
        if(!indirect_ || force_direct_submission_ || instances.size()>scene_table_limit_)return;
        const auto scan_start=stamp();
        auto& state=*indirect_;
        for(auto& list:state.changed_positions)list.clear();
        // Meshes that became ready, had a page published or were removed since the last matching. All a place
        // that uses one needs is to be matched again (its faces counted, once its mesh is ready), so those
        // places join the changed ones. Every such mesh took the walk over every object before: a third of
        // the frames while the camera went round a crowd and levels of detail came in (2026-11-23), and most
        // frames while a place loads. Too many at once, or ones no longer in the list, still take it.
        std::array<std::uint64_t,64> evented{};std::size_t evented_count=0;
        bool events_followed=state.matched_mesh_events==state.mesh_event_base+state.mesh_events.size();
        if(!events_followed && mesh_event_matching_ && state.matched_mesh_events>=state.mesh_event_base) {
            const auto first=std::size_t(state.matched_mesh_events-state.mesh_event_base);
            if(first<=state.mesh_events.size() && state.mesh_events.size()-first<=evented.size()) {
                evented_count=state.mesh_events.size()-first;
                std::copy(state.mesh_events.begin()+std::ptrdiff_t(first),state.mesh_events.end(),evented.begin());
                std::sort(evented.begin(),evented.begin()+std::ptrdiff_t(evented_count));events_followed=true;
            }
        }
        if(incremental_matching_ && state.matched && capture_tail && state.matched_published==published && events_followed &&
           state.active_identities.size()>=published && state.active_objects.size()>=published && state.cached_objects.size()>=published) {
            std::array<unsigned char,PreparationState::max_workers> moved{};
            const auto ranges=pooled(PreparationState::site_changes,published,[&](std::size_t first,std::size_t last,unsigned range) {
                auto& changed=state.changed_positions[range];
                for(auto i=first;i<last;++i) {
                    const auto& instance=instances[i];
                    const auto identity=instance.render_identity && instance.content_revision ? instance.render_identity : 0;
                    if(state.active_identities[i]!=identity) {moved[range]=1;return;}
                    if(state.active_meshes[i]!=instance.mesh || state.active_revisions[i]!=instance.content_revision ||
                       (evented_count && std::binary_search(evented.begin(),evented.begin()+std::ptrdiff_t(evented_count),std::uint64_t(instance.mesh))))changed.push_back(std::uint32_t(i));
                }
            });
            match_changes=std::none_of(moved.begin(),moved.begin()+ranges,[](unsigned char m){return m!=0;});
        }
        if(detailed)retain_ms+=milliseconds(scan_start,Clock::now());
    };
    const auto retain_objects=[&] {
    const auto retain_start=stamp();
    if(indirect_ && !force_direct_submission_ && instances.size()<=scene_table_limit_) {
        auto& state=*indirect_;const auto serial=submitted_+1;
        if(state.loose && serial%1024==0) {state.loose=false;++state.resource_epoch;}
        // What a place's object takes from its instance when the mesh or the content revision is new.
        const auto publish=[&](std::size_t i,IndirectState::CachedObject& cached) {
            const auto& instance=instances[i];
            const bool versioned=instance.render_identity && instance.content_revision;
            state.active_meshes[i]=instance.mesh;state.active_revisions[i]=instance.content_revision;
            if(cached.mesh!=instance.mesh || (versioned && cached.source_revision!=instance.content_revision)) {
                // Face records change with any content revision; the descriptor walk only cares
                // whether the mesh or the set of textures did.
                bool resources_changed=cached.mesh!=instance.mesh || !versioned;
                if(cached.mesh!=instance.mesh)state.release_faces(cached);
                cached.mesh=instance.mesh;
                if(versioned) {
                    scratch.previous_textures.assign(cached.textures.begin(),cached.textures.end());
                    state.forget_textures(instance.render_identity,cached);
                    cached.source_revision=instance.content_revision;++cached.content_revision;cached.terrain=nullptr;
                    for(const auto& face:instance.faces) {
                        if(face.terrain) {
                            check(!cached.terrain || cached.terrain==face.terrain.get(),"frame contains multiple terrain regions");
                            cached.terrain=face.terrain.get();
                        }
                        if(face.texture!=no_texture)cached.textures.push_back(face.texture);
                        if(face.surface)for(const auto& texture:face.surface->textures)
                            if(texture.handle!=no_texture)cached.textures.push_back(texture.handle);
                        if(face.terrain)for(const auto& layer:*face.terrain)for(const auto& texture:layer.textures)
                            if(texture.handle!=no_texture)cached.textures.push_back(texture.handle);
                    }
                    std::sort(cached.textures.begin(),cached.textures.end());
                    cached.textures.erase(std::unique(cached.textures.begin(),cached.textures.end()),cached.textures.end());
                    for(const auto handle:cached.textures)
                        state.texture_dependencies+=state.texture_users[handle].insert(instance.render_identity).second;
                    ++frame.metrics.indirect_content_updates;
                    // Both lists are sorted. A texture this object did not use before needs its
                    // descriptors and a reference in every slot; ones it stopped using stay
                    // referenced until they are removed or the next walk.
                    for(auto now=cached.textures.begin(),before=scratch.previous_textures.begin();now!=cached.textures.end();++now) {
                        while(before!=scratch.previous_textures.end() && *before<*now)++before;
                        if(before==scratch.previous_textures.end() || *before!=*now)state.texture_event(*now,IndirectState::object_resources);
                    }
                }
                if(resources_changed)state.mesh_event(std::uint64_t(instance.mesh),IndirectState::object_resources);
            }
            const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
            if(versioned && mesh.ready && cached.face_count_revision!=cached.content_revision) {
                cached.source_faces=0;
                for(std::size_t f=0;f<mesh.sections.size();++f)
                    cached.source_faces+=mesh.sections[f].index_count && (f>=instance.faces.size() || !(instance.faces[f].hidden || instance.faces[f].invisible));
                cached.face_count_revision=cached.content_revision;
            }
        };
        if(match_changes) {
            // Every place holds the object it held: one with an identity keeps it, and one without is its place's own.
            // The capture tail holds nothing, whatever its length this frame. (The places' own objects are
            // pointed at and are not resized here; no place of the tail uses one.)
            state.active_objects.resize(published);state.active_objects.resize(instances.size(),nullptr);
            state.active_identities.resize(published);state.active_identities.resize(instances.size(),0);
            state.active_meshes.resize(instances.size());state.active_revisions.resize(instances.size());
            for(const auto& list:state.changed_positions)for(const auto i:list) {
                check(has_mesh(instances[i].mesh),"instance references missing or stale mesh");
                publish(i,*state.active_objects[i]);++frame.metrics.indirect_matched_objects;
            }
        } else {
        frame.metrics.indirect_matched_objects=unsigned(instances.size());
        // Release departed owners before allocating replacements; list positions never identify versioned objects.
        state.active_identities.resize(state.active_objects.size());
        std::size_t still_present=0;
        // An object arriving or leaving shifts every list position after it, and the table then cost
        // two lookups for each of thousands of objects. They are still in last frame's order: an
        // object is looked for where the last one found had moved to, then a short way either side
        // of that, and only then in the table.
        state.located.assign(instances.size(),nullptr);
        std::ptrdiff_t shift=0;
        const auto previous=std::ptrdiff_t(state.active_identities.size());
        const auto at_position=[&](std::ptrdiff_t position,std::uint64_t identity) {
            return position>=0 && position<previous && state.active_identities[std::size_t(position)]==identity && state.active_objects[std::size_t(position)];
        };
        for(std::size_t i=0;i<instances.size();++i)if(const auto& instance=instances[i];!capture_only(i) && instance.render_identity && instance.content_revision) {
            IndirectState::CachedObject* cached=nullptr;
            const auto expected=std::ptrdiff_t(i)+shift;
            if(at_position(expected,instance.render_identity))cached=state.active_objects[std::size_t(expected)];
            else {
                for(std::ptrdiff_t distance=1;distance<=64 && !cached;++distance)for(const auto position:{expected+distance,expected-distance})
                    if(at_position(position,instance.render_identity)) {cached=state.active_objects[std::size_t(position)];shift=position-std::ptrdiff_t(i);break;}
                if(!cached)if(const auto found=state.retained_objects.find(instance.render_identity);found!=state.retained_objects.end())cached=&found->second;
            }
            state.located[i]=cached;
            if(cached) {check(cached->seen!=serial,"duplicate render identity in frame");cached->seen=serial;++still_present;}
        }
        // Nothing departed: skip walking the whole table.
        if(still_present!=state.retained_objects.size())for(auto it=state.retained_objects.begin();it!=state.retained_objects.end();) {
            if(it->second.seen==serial) {++it;continue;}
            state.release_object(it->second);state.forget_textures(it->first,it->second);it=state.retained_objects.erase(it);
            // Its resources stay referenced until the next walk.
            ++state.epoch_reasons[IndirectState::object_departed];state.loose=true;
        }
        for(std::size_t i=0;i<state.cached_objects.size();++i)
            if(state.cached_used[i] && (i>=instances.size() || (instances[i].render_identity && instances[i].content_revision))) {
                state.release_object(state.cached_objects[i]);state.cached_used[i]=0;
            }
        state.cached_objects.resize(instances.size());state.cached_used.resize(instances.size());
        state.active_objects.resize(instances.size());state.active_identities.resize(instances.size());
        state.active_meshes.resize(instances.size());state.active_revisions.resize(instances.size());
        for (std::size_t i=0;i<instances.size();++i) {
            if(capture_only(i)) {
                state.active_objects[i]=nullptr;state.active_identities[i]=0;
                if(state.cached_used[i]) {state.release_object(state.cached_objects[i]);state.cached_used[i]=0;}
                continue;
            }
            const auto& instance=instances[i];
            check(has_mesh(instance.mesh),"instance references missing or stale mesh");
            const bool versioned=instance.render_identity && instance.content_revision;
            // A survivor of the pass above is still at the address found there.
            auto& cached=!versioned ? state.cached_objects[i] : state.located[i] ? *state.located[i] : state.retained_objects[instance.render_identity];
            if(!versioned)state.cached_used[i]=1;
            check(!versioned || cached.published!=serial,"duplicate render identity in frame");cached.published=serial;
            // Moving within the list changes nothing a slot refers to. A position that published
            // nothing last frame (new, or back from impostor capture) may not have been walked.
            if(state.active_objects[i]!=&cached) {++state.position_misses;if(!state.active_objects[i])state.mesh_event(std::uint64_t(instance.mesh),IndirectState::object_placed);}
            state.active_objects[i]=&cached;state.active_identities[i]=versioned ? instance.render_identity : 0;if(versioned)cached.seen=serial;
            publish(i,cached);
        }
        state.matched=true;state.matched_published=capture_tail ? published : SIZE_MAX;
        }
        state.matched_mesh_events=state.mesh_event_base+state.mesh_events.size();
        // RLV's plain textures came, went or changed: every face of the world's objects is made again, once.
        if(const auto& vision=vision_frame_;vision.blank!=vision_blank_ || (vision.blank && vision.blank_texture!=vision_blank_texture_)) {
            constexpr auto user=~std::uint64_t{}; // no object's identity; keeps the texture among those the slots hold
            if(vision_blank_)if(const auto held=state.texture_users.find(vision_blank_texture_);held!=state.texture_users.end()) {
                held->second.erase(user);if(held->second.empty())state.texture_users.erase(held);
            }
            vision_blank_=vision.blank;vision_blank_texture_=vision.blank ? vision.blank_texture : no_texture;
            if(vision_blank_texture_!=no_texture) {
                state.texture_users[vision_blank_texture_].insert(user);state.texture_event(vision_blank_texture_,IndirectState::object_resources);
            }
            for(std::size_t i=0;i<instances.size();++i)if(state.active_objects[i] && !instances[i].hud && (!instances[i].avatar || instances[i].animesh_object))++state.active_objects[i]->content_revision;
            probe_content_pending_=true;
        }
    }
    if(detailed)retain_ms+=milliseconds(retain_start,Clock::now());
    };
    if(detailed)frame.metrics.draw_prepare_phase_ms[0]=milliseconds(draw_prepare_start,Clock::now());
    const auto setup_phase_start=stamp();
    scratch.scene_updates.clear();scratch.skin_centers.clear();

    auto& opaque=scratch.opaque;auto& transparent=scratch.transparent;
    auto& probe_opaque=scratch.probe_opaque;auto& probe_transparent=scratch.probe_transparent;
    auto& hud_opaque=scratch.hud_opaque;auto& hud_transparent=scratch.hud_transparent;
    auto& shadow_draws=scratch.shadow_draws;
    for(auto* draws:{&opaque,&transparent,&probe_opaque,&probe_transparent,&hud_opaque,&hud_transparent,&scratch.impostor_opaque,&scratch.impostor_transparent})draws->clear();
    shadow_draws.clear();
    // The caches below detect a stale entry when it is looked up, so sweeping them is only
    // housekeeping. Each sweep walks thousands of entries; take turns, one every eight frames.
    const auto sweep=submitted_%32;
    if(sweep==0)std::erase_if(scratch.surfaces,[&](const auto& e){return e.second.owner.expired() || e.second.seen+1<submitted_;});
    auto& attachment_hud=attachment_hud_;attachment_hud.valid=false;attachment_hud.records.clear();
    attachment_hud.view={width_,height_,hud_zoom_,-1,1};float hud_near=0,hud_far=0;unsigned hud_faces=0;
    const auto invalidate_shadow=[&](unsigned mask) {
        projector_invalid|=mask>>shadows::map_count;
        for(unsigned i=0;i<shadows::map_count;++i)if((mask&(1u<<i)) && cascades[i].valid) {
            cascades[i].valid=false;++frame.metrics.shadow_capacity_failures;
        }
    };
    // `cutout` casts a blended face as a mask: ps_shadow keeps what is at least half opaque.
    const auto caster_kind=[&](const FaceMaterial& face,bool cutout=false)->std::optional<unsigned> {
        bool masked=cutout || face.alpha_mask,two_sided=!face.surface;
        if(face.surface) {
            masked=cutout || face.surface->alpha==material::SurfaceAlpha::mask;two_sided=face.surface->double_sided;
            if(face.surface->model==material::SurfaceModel::terrain) {masked=false;two_sided=true;}
        }
        bool missing=false;
        if(face.terrain) {
            two_sided=true;masked=std::any_of(face.terrain->begin(),face.terrain->end(),[](const auto& layer){return layer.alpha==material::SurfaceAlpha::mask;});
            if(masked)for(const auto& layer:*face.terrain)missing|=layer.textures[0].present && !texture_ready(layer.textures[0].handle);
        } else if(masked) {
            missing=face.surface ? face.surface->textures[0].present && !texture_ready(face.surface->textures[0].handle) :
                face.texture!=no_texture && !texture_ready(face.texture);
        }
        // shortcut: unavailable alpha maps do not cast until resident; shadow streaming demand is a later measured policy.
        if(missing) {++frame.metrics.shadow_missing_masks;return {};}
        return unsigned(masked)*2+unsigned(two_sided);
    };
    // Blended faces cast only on avatars, and only with the setting on, so hair shades the head
    // and ears it covers. Glass, foliage and other blended objects still do not cast.
    const bool blend_casters=skin_settings.hair_shadows,show_transparent=show_transparent_;
    if(blend_casters!=hair_shadows_) {hair_shadows_=blend_casters;probe_content_pending_=true;}
    const auto face_caster=[&](const Instance& instance,const FaceMaterial& face,bool blended)->std::optional<unsigned> {
        if(face.invisible)return {};
        if(!blended)return caster_kind(face);
        if(!blend_casters || !instance.avatar || instance.hud || instance.impostor || face.impostor)return {};
        return caster_kind(face,true);
    };
    unsigned prepared_faces=0;
    std::array<unsigned,GpuVisibility::view_count> visibility_kinds{};
    frame.skin_matrices.resize(1); XMStoreFloat4x4(&frame.skin_matrices[0],XMMatrixIdentity());
    frame.skin_matrix_count=1;frame.skin_uploads.clear();frame.skin_uploads.push_back({0,0,1});gpu_skin_->begin(sweep==8);
    frame.skin_offsets.clear();
    if(sweep==16)std::erase_if(palette_validation_,[&](const auto& entry){return entry.second.owner.expired() || entry.second.seen+3<submitted_;});
    frame.morphs.clear();frame.morphs.emplace_back();
    if(sweep>=24 && sweep<27)std::erase_if(frame.skin_bindings,[&](const auto& entry){return entry.first!=no_texture && !has_mesh(entry.first);});
    dropped_draws_=0;
    const FaceMaterial default_material;
    const auto is_blended=[](const FaceMaterial& face) {
        return face.surface ? face.surface->alpha==material::SurfaceAlpha::blend ||
            (face.surface->alpha==material::SurfaceAlpha::automatic && face.alpha_blend) : face.alpha_blend || face.color.w<.999f;
    };
    unsigned main_count=0;
    const auto instance_phase_start=stamp();
    if(detailed)frame.metrics.draw_prepare_setup_ms=milliseconds(setup_phase_start,instance_phase_start);
    const auto prepare_transforms=[&](std::size_t first,std::size_t last) {
        for(auto object_index=first;object_index<last;++object_index) {
        const auto& instance=instances[object_index];
        const float yaw=instance.yaw+(instance.animated ? float(seconds)*.65f : 0.f);
        auto& transform=scratch.transforms[object_index];
        const std::array<float,12> key{instance.position.x,instance.position.y,instance.position.z,
            instance.scale.x,instance.scale.y,instance.scale.z,instance.rotation.x,instance.rotation.y,instance.rotation.z,
            instance.rotation.w,yaw,float(instance.use_rotation)};
        if(!transform.valid || transform.key!=key) {
            const auto rotation=instance.use_rotation ? XMMatrixRotationQuaternion(XMLoadFloat4(&instance.rotation)) : XMMatrixRotationY(yaw);
            const auto world=XMMatrixScaling(instance.scale.x,instance.scale.y,instance.scale.z)*rotation*
                             XMMatrixTranslation(instance.position.x,instance.position.y,instance.position.z);
            XMStoreFloat4x4(&transform.world,world);
            XMStoreFloat4x4(&transform.normal,XMMatrixTranspose(XMMatrixInverse(nullptr,world)));
            transform.key=key;transform.valid=true;transform.moved=true;
        } else transform.moved=false;
        }
    };
    // Per-range results of the pooled pass, merged on the owner afterwards.
    struct alignas(64) InstancePass {
        unsigned main_count=0,visible=0,culled=0,invalid_skin=0,hud_faces=0,shadow_lod=0,reach_culled=0;
        std::array<std::uint64_t,shadows::ring_count> ring_key{};std::array<bool,shadows::ring_count> ring_far{},ring_near{};
        float hud_near=0,hud_far=0;
        bool missing_mesh=false;
        // Avatars' heads within hair's range (hair_depth::Head): one for each run of an avatar's parts, which lie together.
        std::array<hair_depth::Head,24> heads{};unsigned head_count=0;SceneId head_avatar=0;
        // Diagnostic (set_instance_pass_once off): the time stamps where the last instance's view tests, projector
        // tests and cascade tests began, and ticks by run (first, second), kind (world, worn rigid, skinned) and
        // part (transform, bounds, views, projectors, cascades).
        bool profile=false;std::array<std::uint64_t,3> mid{};
        std::array<std::array<std::array<std::uint64_t,5>,3>,2> ticks{};std::array<unsigned,3> kinds{};
    };
    // Casters too small to show in a shadow map are left out of it (ShadowSettings::small_casters, in texels of the
    // map across the caster's bounds). A sun map's texel is one size everywhere; a projector tile's grows with the
    // distance from its light, which is the last column of its matrix applied to the caster's centre.
    const float small_casters=shadow_settings_.small_casters;
    const bool avatar_shadow_lod=shadow_settings_.avatar_lod;
    const bool first_person=first_person_.load(std::memory_order_relaxed);
    const auto& vision=vision_frame_;
    // RLV's @showself and @showselfhead: left out of the picture and of reflections; the shadow stays.
    const auto self_hidden=[&vision](const Instance& instance) {
        return vision.self_hidden && instance.avatar_own && !instance.hud && (vision.self_hidden==2 || instance.avatar_head);
    };
    // Wholly beyond what @camdraw... lets be made out. What is not can still reach there: a pick is judged by the point it hits.
    const auto out_of_sight=[&vision](const XMFLOAT4& sphere) {
        if(vision.sight==std::numeric_limits<float>::infinity())return false;
        const float x=sphere.x-vision.head.x,y=sphere.y-vision.head.y,z=sphere.z-vision.head.z;
        return std::sqrt(x*x+y*y+z*z)-sphere.w>vision.sight;
    };
    // The material a face is drawn with: its own, but for the world's objects under @setcam_textures.
    const auto drawn_material=[&](const Instance& instance,const FaceMaterial& material)->const FaceMaterial& {
        return vision.blank && !instance.hud && (instance.animesh_object || (!instance.avatar && !avatar_scene_id(instance.id))) ? blank_face(material) : material;
    };
    // A cut-out avatar (set_cutout): the player's own, body and attachments (2); every avatar where the player has
    // none (1); and where there is no avatar at all, as in a replay of prims, every object (0).
    int cutout_subject=0;
    for(std::size_t i=0;cutout && cutout_subject<2 && i<instances.size();++i) {
        const auto& instance=instances[i];
        if(!instance.hud && (instance.avatar_self || instance.avatar))cutout_subject=std::max(cutout_subject,instance.avatar_self ? 2 : 1);
    }
    const auto cut_away=[&](const Instance& instance) {return cutout && cutout_subject && (cutout_subject==2 ? !instance.avatar_self : !instance.avatar);};
    std::array<float,shadows::map_count> small_in_map{};
    for(unsigned c=0;c<shadows::map_count;++c)small_in_map[c]=small_casters*cascades[c].extent/float(shadows::resolution);
    struct SmallTile {XMFLOAT4 depth;float texels=0,nearest=0;};
    std::array<SmallTile,projector_shadows::max_slots> small_tiles{};
    for(unsigned k=0;k<projector_list.size() && k<small_tiles.size();++k) {
        const auto& shadow=projector_list[k];const auto& m=shadow.view_projection;
        small_tiles[k]={{m._14,m._24,m._34,m._44},shadow.tangent>0 ? float(shadow.tile.size)/shadow.tangent : 0.f,shadow.near_distance};
    }
    const auto small_in_tile=[&](unsigned k,const XMFLOAT4& sphere) {
        const auto& tile=small_tiles[k];
        const float depth=sphere.x*tile.depth.x+sphere.y*tile.depth.y+sphere.z*tile.depth.z+tile.depth.w;
        return sphere.w*tile.texels<small_casters*std::max(depth,tile.nearest);
    };
    // What a caster loses and tells once the maps it lies in are marked. One whose shadow cannot reach what the
    // view shows leaves the view's own maps (shadow_receivers). One in the ring being drawn stays in this
    // frame's part only if it is one of the part's, by its id. And each ring in use learns of it: its key sums
    // the casters about the camera within the ring's reach, and it is told when one of them moved this frame
    // or is posed, apart for those so near the camera that nearer maps take nearly all of their shadow.
    const auto settle_caster=[&](const Instance& instance,PreparationState::PreparedInstance& object,std::size_t object_index,InstancePass& pass) {
        if((object.shadow_mask&view_maps) && !shadow_receivers.reach(object.sphere,reach_margin)) {object.shadow_mask&=~view_maps;++pass.reach_culled;}
        if((object.shadow_mask&ring_bit) && ring_parts>1 && unsigned((std::uint64_t(instance.id)*0x9E3779B97F4A7C15ull)>>40)%ring_parts!=ring_part)
            object.shadow_mask&=~ring_bit;
        if(!ring_mode)return;
        const float x=object.sphere.x-camera.position.x,y=object.sphere.y-camera.position.y,z=object.sphere.z-camera.position.z;
        const float range=std::sqrt(x*x+y*y+z*z)-object.sphere.w;
        const bool moves=instance.skin || scratch.transforms[object_index].moved;
        // An avatar's parts are posed and moved on every frame, so with one past the first ring's radius those
        // rings were drawn again at every interval: at a busy place 0.67 ms of a 13.98 ms frame (2026-12-06).
        // There its shadow is a few texels that a dance does not carry to other ones. So past the first ring an
        // avatar tells a ring of its place, a metre's cell in the second ring and two in the third, which goes
        // into the ring's key: a step out of the cell has the ring drawn again at its interval, and a pose alone
        // after eight.
        const bool worn=shadow_ring_avatars_ && instance.avatar;
        const auto key=(std::uint64_t(instance.id)+1)*0x9E3779B97F4A7C15ull^std::uint64_t(std::uint32_t(instance.mesh))*0xC2B2AE3D27D4EB4Full;
        for(unsigned k=0;k<shadows::ring_count;++k)if((ring_mode&(1u<<k)) && range<ring_reach[k] && !(2*object.sphere.w<ring_small[k])) {
            pass.ring_key[k]+=key;
            if(!moves)continue;
            if(worn && k) {
                const float cell=float(k);const auto& at=instance.avatar_root;
                const auto place=std::uint64_t(std::int64_t(std::floor(at.x/cell)))*0x9E3779B97F4A7C15ull^
                    std::uint64_t(std::int64_t(std::floor(at.y/cell)))*0xC2B2AE3D27D4EB4Full^std::uint64_t(std::int64_t(std::floor(at.z/cell)))*0x165667B19E3779F9ull;
                pass.ring_key[k]+=(key|1)*place;pass.ring_near[k]=true;
            } else (range>ring_core[k] ? pass.ring_far[k] : pass.ring_near[k])=true;
        }
    };
    // Bounds, frustum tests and shadow caster tests read immutable inputs and write one record each.
    const auto prepare_bounds=[&](std::size_t first,std::size_t last,InstancePass& pass) {
        for (std::size_t object_index=first;object_index<last;++object_index) {
        const auto& instance=instances[object_index];
        if(prepared_reset_in_pass_)reset_prepared(prepared[object_index]);
        if(hair_heads && instance.avatar && !instance.hud && !instance.impostor && !instance.avatar_preview) {
            if(instance.avatar!=pass.head_avatar) {
                pass.head_avatar=instance.avatar;
                const float x=instance.skull_middle.x-camera.position.x,y=instance.skull_middle.y-camera.position.y,z=instance.skull_middle.z-camera.position.z;
                const float distance=std::sqrt(x*x+y*y+z*z);
                if(distance<hair_range && pass.head_count<pass.heads.size())
                    pass.heads[pass.head_count++]={instance.avatar,instance.skull_middle,instance.skull_down,distance,instance.hair};
            } else if(instance.hair && pass.head_count && pass.heads[pass.head_count-1].avatar==instance.avatar)pass.heads[pass.head_count-1].hair=true;
        }
        if(!has_mesh(instance.mesh)) {pass.missing_mesh=true;continue;}
        const auto& mesh = *meshes_[std::uint32_t(instance.mesh)].mesh;
        if (!mesh.ready) continue;
        if(bool(instance.skin)!=bool(mesh.weights) || (instance.skin &&
           (!instance.skin->palette || instance.skin->palette->size()<mesh.palette_size || instance.skin->section_centers.size()!=mesh.sections.size()))) {
            ++pass.invalid_skin; continue;
        }
        const auto world=XMLoadFloat4x4(&scratch.transforms[object_index].world);
        auto& object=prepared[object_index];
        const auto local_center=instance.skin ? instance.skin->bounds_center : mesh.bounds_center;
        XMStoreFloat4(&object.sphere,XMVector3TransformCoord(XMLoadFloat3(&local_center),world));
        object.sphere.w=(instance.skin ? instance.skin->bounds_radius : mesh.bounds_radius)*
            std::max({std::abs(instance.scale.x),std::abs(instance.scale.y),std::abs(instance.scale.z)});
        XMStoreFloat4x4(&object.world,world);
        if(instance.skin) {
            const auto& skin=*instance.skin;
            object.skin_finite=pose_bounds_check_ && skin.bounds_checked ? skin.bounds_checked==1 : finite_skin_bounds(skin);
        }
        if(pass.profile)pass.mid[0]=__rdtsc();
        object.hud_visible=instance.hud && !huds_hidden_ && !(capture && capture_scene_only);
        if(object.hud_visible) {
            pass.hud_near=std::min(pass.hud_near,object.sphere.x-object.sphere.w);pass.hud_far=std::max(pass.hud_far,object.sphere.x+object.sphere.w);
            pass.hud_faces=std::min(4096u,pass.hud_faces+unsigned(mesh.sections.size()));
        }
        // A worn mesh's shadow at a lower level of detail is drawn into the shadow maps and nowhere else, and only
        // while that is on; the part it stands for then casts none (ShadowSettings::avatar_lod).
        if(instance.shadow_only) {
            object.hud_visible=object.main_visible=object.probe_visible=false;object.impostor_capture=-1;
            if(!avatar_shadow_lod || capture_only(object_index))continue;
            ++pass.shadow_lod;
            for(unsigned k=0;k<projector_list.size();++k)if(projector_list[k].intersects(object.sphere) && !small_in_tile(k,object.sphere))
                object.shadow_mask|=1u<<(shadows::map_count+k);
            if(in_hair_focus(instance,object.sphere))object.shadow_mask|=hair_bits<<hair_shift;
            if(!render_shadows)continue;
            for(unsigned c=0;c<shadows::map_count;++c)if(c!=shadows::probe_map && cascades[c].intersects(object.sphere) && !(2*object.sphere.w<small_in_map[c]))
                object.shadow_mask|=1u<<c;
            settle_caster(instance,object,object_index,pass);
            if((object.shadow_mask&3)==3 && cascades[0].covers(object.sphere,shadows::caster_margin(cascades[1].extent)))object.shadow_mask&=~2u;
            constexpr unsigned detail_and_near=(1u<<shadows::detail_map)|1;
            if((object.shadow_mask&detail_and_near)==detail_and_near &&
               cascades[shadows::detail_map].covers(object.sphere,shadows::caster_margin(cascades[0].extent)))object.shadow_mask&=~1u;
            continue;
        }
        object.impostor_capture=impostors_ ? impostors_->capture[object_index] : -1;
        object.main_visible=!instance.hud && !(impostors_ && impostors_->suppressed[object_index]) && !(first_person && instance.avatar_head && instance.avatar_self) &&
            !cut_away(instance) && !self_hidden(instance) && main_frustum.intersects(object.sphere);
        // A planar reflection holds what the main view could, less what lies wholly under the water.
        object.probe_visible=!instance.hud && !instance.impostor && !capture_only(object_index) && !self_hidden(instance) &&
            (planar ? !(impostors_ && impostors_->suppressed[object_index]) && object.sphere.y+object.sphere.w>planar_height && planar_large(object.sphere) :
                      probe_capture && ((probe_capture->probe.flags&2) || !(instance.skin || instance.animated || avatar_scene_id(instance.id))) && probe_large(object.sphere)) &&
            probe_frustum.intersects(object.sphere);
        if (!instance.hud) ++(object.main_visible ? pass.visible : pass.culled);
        pass.main_count+=object.main_visible;
        if(instance.hud || instance.impostor || capture_only(object_index) || (instance.shadow_proxied && avatar_shadow_lod))continue;
        if(pass.profile)pass.mid[1]=__rdtsc();
        // Every caster in a shadowed projector's frustum but the light's own prim, and but those too small in its tile to show.
        for(unsigned k=0;k<projector_list.size();++k)if(projector_list[k].id!=instance.id && projector_list[k].intersects(object.sphere) && !small_in_tile(k,object.sphere))
            object.shadow_mask|=1u<<(shadows::map_count+k);
        if(in_hair_focus(instance,object.sphere))object.shadow_mask|=hair_bits<<hair_shift;
        if(pass.profile)pass.mid[2]=__rdtsc();
        if(!render_shadows)continue;
        for(unsigned c=0;c<shadows::map_count;++c)if(cascades[c].intersects(object.sphere) && !(2*object.sphere.w<small_in_map[c])) {
            if(c==shadows::probe_map && (share_probe_shadow || (probe_capture && (!probe_shadow_large(object.sphere) || (!(probe_capture->probe.flags&2) &&
               (instance.skin || instance.animated || avatar_scene_id(instance.id)))))))continue;
            object.shadow_mask|=1u<<c;
        }
        settle_caster(instance,object,object_index,pass);
        // Receivers of this caster's shadow all use cascade 0; cascade 1 does not need it.
        if((object.shadow_mask&3)==3 && cascades[0].covers(object.sphere,shadows::caster_margin(cascades[1].extent)))object.shadow_mask&=~2u;
        // And those of a caster the detail map covers all use the detail map.
        constexpr unsigned detail_and_near=(1u<<shadows::detail_map)|1;
        if((object.shadow_mask&detail_and_near)==detail_and_near &&
           cascades[shadows::detail_map].covers(object.sphere,shadows::caster_margin(cascades[0].extent)))object.shadow_mask&=~1u;
        }
    };
    std::array<InstancePass,PreparationState::max_workers> passes{};
    for(auto& pass:passes) {pass.hud_near=hud_near;pass.hud_far=hud_far;}
    const auto prepare_range=[&](std::size_t first,std::size_t last,InstancePass& pass) {prepare_transforms(first,last);prepare_bounds(first,last,pass);};
    find_changes();
    // Only immutable instance inputs and disjoint CPU scratch enter the pool. GPU work stays on its owner.
    unsigned pass_count=1;
    if(instances.size()>=2048 && scratch.worker_count) {
        pass_count=scratch.worker_count;
        auto& part=scratch.divide(PreparationState::site_instances,instances.size(),pass_count,draw_fork_join_ && draw_balance_);
        const auto range=[&](unsigned i) {
            const auto start=Clock::now();
            prepare_range(part.bounds[i],part.bounds[i+1],passes[i]);
            if(instance_pass_once_) {part.ms[i]=milliseconds(start,Clock::now());return;}
            // The diagnostic: the range again, one instance at a time and timed in parts; then once more, which
            // reads what this thread has just read. The run above was the cold one; these two say where it went.
            InstancePass again;again.profile=true;
            for(unsigned run=0;run<2;++run)for(auto k=part.bounds[i];k<part.bounds[i+1];++k) {
                const auto& instance=instances[k];const unsigned kind=instance.skin ? 2 : instance.avatar ? 1 : 0;
                again.mid={};const auto t0=__rdtsc();
                prepare_transforms(k,k+1);const auto t1=__rdtsc();
                prepare_bounds(k,k+1,again);const auto t2=__rdtsc();
                auto mid=again.mid;for(auto& m:mid)if(!m)m=t2;
                auto& ticks=passes[i].ticks[run][kind];ticks[0]+=t1-t0;ticks[1]+=mid[0]-t1;ticks[2]+=mid[1]-mid[0];ticks[3]+=mid[2]-mid[1];ticks[4]+=t2-mid[2];
                if(!run)++passes[i].kinds[kind];
            }
            part.ms[i]=milliseconds(start,Clock::now());
        };
        if(!draw_fork_join_) {
            if(!scratch.legacy_workers)scratch.legacy_workers=std::make_unique<avatar::Pool>(pass_count,"Draw workers (old)");
            struct Range {
                const decltype(range)* work;unsigned index;
                static void run(void* p,std::stop_token) {const auto& r=*static_cast<Range*>(p);(*r.work)(r.index);}
            };
            std::array<Range,PreparationState::max_workers> list{};std::array<avatar::PoseJob,PreparationState::max_workers> jobs{};
            for(unsigned i=0;i<pass_count;++i) {list[i]={&range,i};jobs[i]={&list[i],Range::run};}
            check(scratch.legacy_workers->begin(std::span(jobs).first(pass_count)),"render preparation pool busy");
            try {retain_objects();} catch(...) {scratch.legacy_workers->wait(true);throw;}
            scratch.legacy_workers->wait(true);
        } else {
            if(!scratch.workers)scratch.workers=std::make_unique<ForkJoin>(pass_count,"Draw workers");
            scratch.workers->set_raised(draw_priority_);
            scratch.workers->begin(pass_count,range);
            try {retain_objects();} catch(...) {try {scratch.workers->finish();} catch(...) {} throw;}
            scratch.workers->finish();
        }
        for(unsigned i=0;i<pass_count;++i) {
            frame.metrics.draw_prepare_instances_work_ms+=part.ms[i];
            frame.metrics.draw_prepare_instances_longest_ms=std::max(frame.metrics.draw_prepare_instances_longest_ms,part.ms[i]);
        }
        if(draw_fork_join_ && draw_balance_)PreparationState::balance(part);
        if(!instance_pass_once_) {
            // Ticks become nanoseconds by the clock over the same stretch; a line every 600 frames.
            static std::array<std::array<std::array<std::uint64_t,5>,3>,2> ticks{};static std::array<std::uint64_t,3> kinds{};
            static unsigned frames=0;static std::uint64_t tick0=__rdtsc();static auto clock0=Clock::now();
            for(unsigned i=0;i<pass_count;++i) {
                for(unsigned r=0;r<2;++r)for(unsigned k=0;k<3;++k)for(unsigned q=0;q<5;++q)ticks[r][k][q]+=passes[i].ticks[r][k][q];
                for(unsigned k=0;k<3;++k)kinds[k]+=passes[i].kinds[k];
            }
            if(++frames==600) {
                const double ns=milliseconds(clock0,Clock::now())*1e6/double(__rdtsc()-tick0);
                static const char* const names[3]={"world","worn rigid","skinned"};
                for(unsigned k=0;k<3;++k)if(kinds[k]) {
                    const double n=double(kinds[k]);
                    std::cerr << "instance pass: " << names[k] << ' ' << kinds[k]/frames << " instances; ns each, timed alone then again (transform, bounds, views, projectors, cascades):";
                    for(unsigned r=0;r<2;++r) {for(unsigned q=0;q<5;++q)std::cerr << ' ' << ticks[r][k][q]*ns/n;if(!r)std::cerr << " |";}
                    std::cerr << std::endl;
                }
                ticks={};kinds={};frames=0;tick0=__rdtsc();clock0=Clock::now();
            }
        }
    } else {retain_objects();prepare_range(0,instances.size(),passes[0]);}
    std::array<std::uint64_t,shadows::ring_count> ring_keys{};std::array<bool,shadows::ring_count> rings_far{},rings_near{};
    for(unsigned i=0;i<pass_count;++i) {
        const auto& pass=passes[i];
        check(!pass.missing_mesh,"instance references missing or stale mesh");
        frame.metrics.shadow_reach_culled+=pass.reach_culled;
        for(unsigned k=0;k<shadows::ring_count;++k) {ring_keys[k]+=pass.ring_key[k];rings_far[k]=rings_far[k] || pass.ring_far[k];rings_near[k]=rings_near[k] || pass.ring_near[k];}
        main_count+=pass.main_count;frame.metrics.invalid_skin_instances+=pass.invalid_skin;frame.metrics.shadow_lod_instances+=pass.shadow_lod;
        hud_near=std::min(hud_near,pass.hud_near);hud_far=std::max(hud_far,pass.hud_far);hud_faces=std::min(4096u,hud_faces+pass.hud_faces);
        if(detailed) {frame.metrics.main_visible_instances+=pass.visible;frame.metrics.main_culled_instances+=pass.culled;}
    }
    for(unsigned k=0;k<shadows::ring_count;++k) {
        auto& ring=shadow_state.rings[k];ring.key=ring_keys[k];ring.moved_far=ring.moved_far || rings_far[k];ring.moved_near=ring.moved_near || rings_near[k];
    }
    // The heads, and the hair depth tiles placed about the subject's: those that will be drawn.
    unsigned hair_drawn=0;
    if(hair_heads) {
        auto& heads=scratch.hair_heads;heads.clear();
        for(unsigned i=0;i<pass_count;++i)heads.insert(heads.end(),passes[i].heads.begin(),passes[i].heads.begin()+passes[i].head_count);
        hair_drawn=hair_maps.planner.finish(heads,hair_range,.5f*hair_range,hair_bits);
    }
    // The matching's own time stays with its phase; the pooled pass is charged what it ran past it.
    if(detailed) {
        frame.metrics.draw_prepare_phase_ms[0]+=retain_ms;
        frame.metrics.draw_prepare_phase_ms[1]=std::max(0.,milliseconds(instance_phase_start,Clock::now())-retain_ms);
    }
    const auto occlusion_start=stamp();
    if(draw_counts) frame.metrics.occlusion_enabled=occlusion_enabled_;
    bool run_occlusion=occlusion_enabled_ && main_count>=32;
    // Where nothing stands in front of anything (open ground, a forest) the pass finds nothing and
    // still costs a projection and a test for every instance in view, and a new depth buffer on
    // every frame the camera moves: 0.3 ms still and 0.8 to 1.0 ms moving for 0 to 1 instances of
    // 3,000 in one region. After thirty frames in a row that hide next to nothing it rests for
    // ninety and then tries four more. Resting only draws what would have been hidden.
    constexpr unsigned occlusion_patience=30,occlusion_rest=90,occlusion_trial=4;
    if(run_occlusion && occlusion_adaptive_ && occlusion_rest_) {--occlusion_rest_;run_occlusion=false;frame.metrics.occlusion_resting=1;}
    unsigned occlusion_tested=0,occlusion_hidden=0;
    std::vector<SceneId> occluded; // published below for the texture scan (occluded_objects)
    // World faces always have a direct fallback; a table limit cannot remove a blocker.
    if(run_occlusion) {
        if(!occlusion_) occlusion_=std::make_unique<OcclusionState>();
        auto& state=*occlusion_;XMFLOAT4X4 vp;XMStoreFloat4x4(&vp,view_projection);
        const bool view_changed=!state.valid || std::memcmp(&vp,&state.view_projection,sizeof(vp));
        if(view_changed) {state.buffer.clear(view_projection);state.view_projection=vp;state.spheres.clear();state.bounds.clear();}
        const auto previous_size=state.spheres.size();state.spheres.resize(instances.size());state.bounds.resize(instances.size());
        struct Candidate {std::size_t index;float score;};
        // Screen bounds are independent per instance; each range gathers its own occluder candidates.
        std::array<std::vector<Candidate>,PreparationState::max_workers> range_candidates;
        const auto project_ranges=pooled(PreparationState::site_project,instances.size(),[&](std::size_t first,std::size_t last,unsigned range) {
            auto& found=range_candidates[range];
            for(std::size_t i=first;i<last;++i) {
                auto& object=prepared[i];if(!object.main_visible) continue;
                if(view_changed || i>=previous_size || std::memcmp(&object.sphere,&state.spheres[i],sizeof(object.sphere))) {
                    state.spheres[i]=object.sphere;state.bounds[i]=state.buffer.project(object.sphere);
                }
                object.screen=state.bounds[i];
                const auto& instance=instances[i];const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
                if(instance.skin || instance.animated || mesh.occluders.empty()) continue;
                if(!std::any_of(mesh.occluders.begin(),mesh.occluders.end(),[&](const auto& triangle) {
                    return occluder_material(triangle.section<instance.faces.size() ? instance.faces[triangle.section] : default_material);
                })) continue;
                const auto& b=object.screen;
                const float area=b.valid ? float((b.x1-b.x0+1)*(b.y1-b.y0+1)) : float(OcclusionBuffer::extent*OcclusionBuffer::extent);
                if(area>=16) found.push_back({i,area});
            }
        });
        // Ranges are contiguous and ascending, so this is the order one pass would have produced.
        std::vector<Candidate> candidates;
        for(unsigned range=0;range<project_ranges;++range)candidates.insert(candidates.end(),range_candidates[range].begin(),range_candidates[range].end());
        const auto selected=std::min(candidates.size(),std::size_t(64));
        std::partial_sort(candidates.begin(),candidates.begin()+selected,candidates.end(),[](const auto& a,const auto& b) {return a.score>b.score;});
        // Exact coverage inputs, not a hash or previous-frame visibility prediction.
        state.next_sources.clear();
        for(std::size_t i=0;i<selected;++i) {
            const auto index=candidates[i].index;const auto& instance=instances[index];
            const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
            auto& key=state.next_sources;key.push_back(std::uint32_t(instance.mesh));key.push_back(std::uint32_t(instance.mesh>>32));
            const auto world=std::bit_cast<std::array<std::uint32_t,16>>(prepared[index].world);key.insert(key.end(),world.begin(),world.end());
            key.push_back(unsigned(mesh.occluders.size()));
            for(const auto& triangle:mesh.occluders) {
                const auto& face=triangle.section<instance.faces.size() ? instance.faces[triangle.section] : default_material;
                key.push_back(unsigned(occluder_material(face)) | (unsigned(occluder_double_sided(face))<<1));
            }
        }
        const bool rebuild=view_changed || state.sources!=state.next_sources;
        unsigned triangles=0,occluders=0;
        if(rebuild) {
          if(!view_changed) state.buffer.clear(view_projection);
          for(std::size_t i=0;i<selected && triangles<4096;++i) {
            const auto index=candidates[i].index;const auto& instance=instances[index];
            const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
            const auto world_clip=XMLoadFloat4x4(&prepared[index].world)*view_projection;
            bool used=false;
            for(const auto& triangle:mesh.occluders) {
                const auto& face=triangle.section<instance.faces.size() ? instance.faces[triangle.section] : default_material;
                if(!occluder_material(face)) continue;
                if(triangles+1+unsigned(triangle.quad)>4096) break;
                triangles+=1+unsigned(triangle.quad);
                used=state.buffer.rasterize(triangle,world_clip,occluder_double_sided(face)) || used;
            }
            occluders+=used;
          }
          if(occluders) state.buffer.build();
          state.occluders=occluders;state.sources.swap(state.next_sources);state.valid=true;
        }
        if(state.occluders) {
            // The depth pyramid is read-only from here on.
            struct Tested {unsigned tests=0,culled=0,draws=0,hidden=0;std::vector<SceneId> ids;};
            std::array<Tested,PreparationState::max_workers> tested{};
            const auto test_ranges=pooled(PreparationState::site_occlusion,instances.size(),[&](std::size_t first,std::size_t last,unsigned range) {
                auto& count=tested[range];
                for(std::size_t i=first;i<last;++i) {
                    auto& object=prepared[i];if(!object.main_visible || !object.screen.valid) continue;
                    ++count.tests;
                    if(!state.buffer.occluded(object.screen)) continue;
                    object.main_visible=false;++count.hidden;count.ids.push_back(instances[i].id);
                    if(draw_counts) {
                        ++count.culled;
                        const auto& instance=instances[i];const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
                        if(indirect_ && !force_direct_submission_ && instances.size()<=scene_table_limit_ && instance.render_identity && instance.content_revision)
                            count.draws+=indirect_->active_objects[i]->source_faces;
                        else for(std::size_t f=0;f<mesh.sections.size();++f)
                            if(mesh.sections[f].index_count && (f>=instance.faces.size() || !(instance.faces[f].hidden || instance.faces[f].invisible))) ++count.draws;
                    }
                }
            });
            for(unsigned range=0;range<test_ranges;++range) {
                occlusion_tested+=tested[range].tests;occlusion_hidden+=tested[range].hidden;
                occluded.insert(occluded.end(),tested[range].ids.begin(),tested[range].ids.end());
                if(detailed)frame.metrics.occlusion_tests+=tested[range].tests;
                frame.metrics.occlusion_culled_instances+=tested[range].culled;frame.metrics.occlusion_culled_draws+=tested[range].draws;
            }
        }
        if(detailed) {
            frame.metrics.occlusion_occluders=state.occluders;frame.metrics.occlusion_triangles=triangles;
            frame.metrics.occlusion_depth_reused=!rebuild;
            frame.metrics.occlusion_raster_cells=rebuild ? state.buffer.work() : 0;
            frame.metrics.occlusion_budget_exhausted=rebuild && (state.buffer.budget_exhausted() || triangles>=4096);
        }
    }
    if(run_occlusion && occlusion_adaptive_) {
        // Worth it: at least eight instances and one in two hundred of those tested.
        if(occlusion_hidden>=8 && occlusion_hidden*200>=occlusion_tested)occlusion_idle_=0;
        else if(++occlusion_idle_>=occlusion_patience) {occlusion_rest_=occlusion_rest;occlusion_idle_=occlusion_patience-occlusion_trial;}
    }
    {
        std::sort(occluded.begin(),occluded.end());occluded.erase(std::unique(occluded.begin(),occluded.end()),occluded.end());
        std::lock_guard lock(occluded_lock_);occluded_objects_.swap(occluded);
    }
    if(detailed && run_occlusion) frame.metrics.occlusion_ms=milliseconds(occlusion_start,Clock::now());
    const auto admit_phase_start=stamp();
    if(indirect_ && !force_direct_submission_ && instances.size()<=scene_table_limit_) {
        auto& state=*indirect_;std::size_t sections=0;
        // Three sums over the instances any view draws. Each range keeps its own and stores them once.
        struct Admitted {std::size_t sections=0;unsigned reasons=0,unpaged=0;};
        std::array<Admitted,PreparationState::max_workers> admitted{};
        const auto admit_range=[&](std::size_t first,std::size_t last,unsigned range) {
            Admitted sum;
            for(auto i=first;i<last;++i) {
                const auto& object=prepared[i];
                if(!object.main_visible && !object.probe_visible && !object.shadow_mask && !object.hud_visible)continue;
                const auto& instance=instances[i];const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
                sum.sections+=mesh.sections.size();
                if(!instance.hud) {
                    if(!instance.render_identity || !instance.content_revision)sum.reasons|=4;
                    if(!mesh.index_page)++sum.unpaged;
                }
            }
            admitted[range]=sum;
        };
        unsigned admit_ranges=1;
        if(admit_pooled_)admit_ranges=pooled(PreparationState::site_admit,instances.size(),admit_range);
        else admit_range(0,instances.size(),0);
        for(unsigned range=0;range<admit_ranges;++range) {
            sections+=admitted[range].sections;visibility_reasons|=admitted[range].reasons;frame.metrics.visibility_unpaged_instances+=admitted[range].unpaged;
        }
        frame.metrics.visibility_admission_sections=sections;
        if(sections>scene_table_limit_)visibility_reasons|=2;
        // At the memory budget, preserve global transparent ordering through the checked compatibility path.
        if(visibility_reasons)gpu_scene=false;
        if(state.visibility_mode!=gpu_scene) {
            for(auto& [id,object]:state.retained_objects)state.release_faces(object);
            for(auto& object:state.cached_objects)state.release_faces(object);
            state.visibility_mode=gpu_scene;state.advance(IndirectState::mode_switched);
        }
        if(gpu_scene && state.draws.live()+sections>scene_table_limit_)for(std::size_t i=0;i<instances.size();++i) {
            const auto& object=prepared[i];
            if(state.active_objects[i] && !object.main_visible && !object.probe_visible && !object.shadow_mask && !object.hud_visible)state.release_faces(*state.active_objects[i]);
        }
    }
    frame.metrics.visibility_fallback_reasons=visibility_reasons;
    frame.metrics.gpu_visibility_active=gpu_scene;
    frame.metrics.gpu_visibility_fallback=indirect_ && gpu_visibility_ && cross_page_indirect_ && !force_direct_submission_ && !gpu_scene;
    attachment_hud.view.near_depth=hud_near-1;attachment_hud.view.far_depth=hud_far+1;
    const auto hud_projection=attachment_hud.view.projection();unsigned prepared_hud_faces=0;
    const auto objects_phase_start=stamp();
    if(detailed)frame.metrics.draw_prepare_phase_ms[2]=milliseconds(admit_phase_start,objects_phase_start);
    // Main/probe admission retains priority over shadow-only geometry and palettes. This pass is
    // sequential because it hands out palette, morph and section-center slots in order; the
    // matrices and constants that depend on nothing but the object follow in a pooled pass.
    std::size_t skin_center_count=0;
    // Outfit openness for avatar skin: a slot in the shared buffer for every instance that has
    // values, before any object takes its offset. New values go after the last; when they do not
    // fit, values no instance holds any more are dropped and the rest packed again from the start,
    // into a larger buffer when they need one.
    const bool outfit_open=skin_settings.enabled && skin_settings.outfit;
    const auto open_values=[&](const Instance& instance)->const SkinOpenness* {
        if(!outfit_open || !instance.skin_open || !instance.skin || instance.hud)return nullptr;
        const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
        return mesh.weights && instance.skin_open->size()>=mesh.vertex_count && instance.skin_open->size()%4==0 ? instance.skin_open.get() : nullptr;
    };
    // Each instance's slot, for the pass below: found once here. A slot stays where it is while
    // others are added or dropped, and one seen this frame is not dropped.
    auto& open_slots=scratch.open_slots;open_slots.assign(outfit_open ? instances.size() : 0,nullptr);
    auto& open_places=scratch.open_places;open_places.resize(outfit_open && open_slot_places_ ? instances.size() : 0);
    const bool gather=objects_gather_;
    // The places that keep their slot are confirmed on the pool, in the gather below; the rest come here after it.
    const bool open_pooled=gather && outfit_open && open_slot_places_ && open_slots_pooled_;
    std::uint64_t pending=0;
    // A slot seen in the last frame is not dropped in this one, and it holds its values, so the address
    // cannot have gone to other values.
    const auto open_kept=[&](const PreparationState::OpenPlace& place,const Instance& instance) {
        return place.slot && place.values==instance.skin_open.get() && place.mesh==instance.mesh && place.seen+1==submitted_ && instance.skin && !instance.hud;
    };
    const auto find_open_slot=[&](std::size_t i) {
        const auto& instance=instances[i];
        const auto* values=open_values(instance);
        if(!values)return;
        auto* slot=&skin_open_slots_[values];
        if(slot->values!=instance.skin_open) {slot->values=instance.skin_open;slot->word=0;slot->seen=0;}
        if(open_slot_places_)open_places[i]={values,instance.mesh,submitted_,slot};
        slot->seen=submitted_;open_slots[i]=slot;
        if(!slot->word)pending+=slot->values->size()/4;
    };
    const auto place_open_slots=[&] {
        if(pending) {
            const auto place=[&](SkinOpenSlot& slot) {
                const auto words=std::uint32_t(slot.values->size()/4);
                if(std::uint64_t(skin_open_words_)+words>skin_open_capacity_)return;
                slot.word=skin_open_words_;skin_open_words_+=words;
                write(skin_open_buffer_,slot.values->data(),slot.values->size(),std::uint64_t(slot.word)*4);
            };
            if(std::uint64_t(skin_open_words_)+pending>skin_open_capacity_) {
                std::erase_if(skin_open_slots_,[&](const auto& entry){return entry.second.seen+2<submitted_;});
                std::uint64_t needed=1;
                for(const auto& [key,slot]:skin_open_slots_)needed+=slot.values->size()/4;
                // At most 64 MB; values that do not fit wait, and their meshes keep their own.
                constexpr std::uint64_t most=std::uint64_t(16)<<20;
                if(needed>skin_open_capacity_) {
                    const auto capacity=std::uint32_t(std::min(most,std::max<std::uint64_t>(std::bit_ceil(needed*3/2),std::uint64_t(1)<<16)));
                    auto buffer=device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::uint64_t(capacity)*4).setCanHaveRawViews(true)
                        .setDebugName("skin openness").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
                    if(buffer) {
                        skin_open_buffer_=std::move(buffer);skin_open_capacity_=capacity;
                        // Bindings still in flight keep the old buffer alive.
                        for(auto& slot:frames_)slot.skin_bindings.clear();
                    }
                }
                skin_open_words_=1;
                for(auto& [key,slot]:skin_open_slots_)slot.word=0;
            }
            for(auto& [key,slot]:skin_open_slots_)if(!slot.word)place(slot);
        }
    };
    if(outfit_open && !open_pooled) {
        for(std::size_t i=0;i<instances.size();++i) {
            const auto& instance=instances[i];
            if(!instance.skin_open)continue;
            if(open_slot_places_)if(auto& place=open_places[i];open_kept(place,instance)) {
                place.seen=submitted_;place.slot->seen=submitted_;open_slots[i]=place.slot;
                if(!place.slot->word)pending+=place.slot->values->size()/4;
                continue;
            }
            find_open_slot(i);
        }
        place_open_slots();
    } else if(!outfit_open && !skin_open_slots_.empty() && submitted_%256==0)std::erase_if(skin_open_slots_,[&](const auto& entry){return entry.second.seen+256<submitted_;});
    if(detailed)frame.metrics.draw_prepare_objects_open_ms=milliseconds(objects_phase_start,Clock::now());
    if(gather) {
        using Admit=PreparationState::Admit;
        const auto gather_start=stamp();
        const bool palette_ready=palette_gather_ && gpu_skin_palettes_;
        auto& admits=scratch.admits;admits.resize(instances.size());
        std::array<std::uint64_t,PreparationState::max_workers> range_pending{};
        for(auto& list:scratch.open_misses)list.clear();
        const auto gather_ranges=pooled(PreparationState::site_gather,instances.size(),[&](std::size_t first,std::size_t last,unsigned range) {
            std::uint64_t waiting=0;auto& misses=scratch.open_misses[range];
            for(auto i=first;i<last;++i) {
                const auto& instance=instances[i];auto& admit=admits[i];admit={};
                if(open_pooled && instance.skin_open) {
                    if(auto& place=open_places[i];open_kept(place,instance)) {
                        // Two places may hold one slot; each stores the same frame.
                        place.seen=submitted_;place.slot->seen.store(submitted_,std::memory_order_relaxed);open_slots[i]=place.slot;
                        if(!place.slot->word)waiting+=place.slot->values->size()/4;
                    } else misses.push_back(std::uint32_t(i));
                }
                const auto& object=prepared[i];
                const bool first_priority=object.main_visible || object.probe_visible || object.hud_visible || object.impostor_capture>=0;
                if(!first_priority && !object.shadow_mask)continue;
                admit.flags=Admit::listed|(first_priority ? 0 : Admit::shadow_only);
                const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
                if(mesh.weights)admit.flags|=Admit::weights;
                if(instance.skin) {
                    if(!object.skin_finite) {admit.flags|=Admit::invalid;continue;}
                    admit.palette=instance.skin->palette.get();admit.flags|=Admit::skinned;
                    if(mesh.morph_ranges)admit.flags|=Admit::morph;
                    if(GpuSkinPalette::Ready ready;palette_ready && gpu_skin_->ready(*instance.skin,ready)) {
                        admit.ready=true;admit.joints=ready.joints;admit.job_first=ready.first;admit.job_count=ready.count;
                    }
                }
                const IndirectState::CachedObject* retained=gpu_scene && !instance.hud ? indirect_->active_objects[i] : nullptr;
                if(retained && instance.skin) {admit.flags|=Admit::centers;admit.center_count=std::uint32_t(instance.skin->section_centers.size());}
                if(object.impostor_capture>=0) {admit.flags|=Admit::walk;continue;}
                if(capture_only(i))continue;
                if(retained && retained->visibility_ready && retained->visibility_revision==retained->content_revision && retained->visibility_page==mesh.index_page.get() &&
                   retained->blend_casters==blend_casters && retained->show_transparent==show_transparent) {
                    admit.faces=retained->opaque_faces+retained->blend_faces;
                    if(object.shadow_mask)admit.missing=retained->missing_masks;
                } else admit.flags|=Admit::walk;
            }
            range_pending[range]=waiting;
        });
        if(detailed)frame.metrics.draw_prepare_objects_gather_ms=milliseconds(gather_start,Clock::now());
        if(open_pooled) {
            const auto open_start=stamp();
            for(unsigned range=0;range<gather_ranges;++range) {pending+=range_pending[range];for(const auto i:scratch.open_misses[range])find_open_slot(i);}
            place_open_slots();
            if(detailed)frame.metrics.draw_prepare_objects_open_ms+=milliseconds(open_start,Clock::now());
        }
    }
    // A palette's place in this frame's matrices, given out at its first use; UINT32_MAX for one that is not
    // valid or does not fit.
    const auto admit_palette=[&](const SkinPose& skin,std::size_t object_index)->std::uint32_t {
        if(const auto* found=frame.skin_offsets.find(skin.palette.get()))return *found;
        const bool valid=valid_palette(skin);
        std::uint32_t palette=frame.skin_matrix_count;
        const auto count=unsigned(skin.palette->size());
        if(count>max_frame_skin_matrices-frame.skin_matrix_count)invalidate_shadow(prepared[object_index].shadow_mask);
        if(!valid || count>max_frame_skin_matrices-frame.skin_matrix_count) palette=UINT32_MAX;
        else {
            if(!gpu_skin_palettes_ || !gpu_skin_->add(skin,palette)) {
                auto& last=frame.skin_uploads.back();
                if(last.destination+last.count==palette)last.count+=count;
                else frame.skin_uploads.push_back({palette,unsigned(frame.skin_matrices.size()),count});
                // A deferred palette that GPU expansion could not admit is formed here instead.
                if(!skin.palette_deferred)frame.skin_matrices.insert(frame.skin_matrices.end(),skin.palette->begin(),skin.palette->end());
                else if(!skin.joints || !skin.binding || skin.binding->joints.size()!=count || !expand_skin_palette(*skin.joints,*skin.binding,frame.skin_matrices)) {
                    const auto identity=frame.skin_matrices.front();
                    frame.skin_matrices.resize(frame.skin_matrices.size()+count,identity);
                }
            }
            frame.skin_matrix_count+=count;
        }
        frame.skin_offsets.insert(skin.palette.get(),palette);
        return palette;
    };
    const auto admit_morph=[&](const SkinPose& skin,const GpuMesh& mesh,std::size_t object_index)->std::optional<std::uint32_t> {
        if(frame.morphs.size()>=65536)invalidate_shadow(prepared[object_index].shadow_mask);
        if(!valid_morph_weights(skin.morph_weights) || frame.morphs.size()>=65536)return {};
        const auto morph=std::uint32_t(frame.morphs.size());
        frame.morphs.push_back({mesh.morph_ranges,mesh.morph_deltas,{},skin.morph_weights});
        return morph;
    };
    // An admitted instance's faces: an impostor capture's own lists, then either the counts its retained object
    // holds or its faces walked again.
    const auto prepare_faces=[&](std::size_t object_index,std::uint32_t palette,std::uint32_t morph) {
        auto& object=prepared[object_index];
        const auto& instance=instances[object_index];const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
        const auto world=XMLoadFloat4x4(&object.world);
        IndirectState::CachedObject* retained=gpu_scene && !instance.hud ? indirect_->active_objects[object_index] : nullptr;
        if(object.impostor_capture>=0)for(std::size_t i=0;i<mesh.sections.size();++i) {
            const auto& section=mesh.sections[i];if(!section.index_count)continue;
            const auto& material=i<instance.faces.size() ? instance.faces[i] : default_material;
            if(material.hidden || material.invisible)continue;
            const auto& center=instance.skin ? instance.skin->section_centers[i] : mesh.section_centers[i];
            const float depth=-XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&center),world*view));
            const bool blend=is_blended(material);
            (blend ? scratch.impostor_transparent : scratch.impostor_opaque).push_back(
                {&instance,&mesh,&section,&material,depth,palette,morph,std::uint32_t(object_index)});
        }
        if(capture_only(object_index))return;
        if(retained && retained->visibility_ready && retained->visibility_revision==retained->content_revision && retained->visibility_page==mesh.index_page.get() &&
           retained->blend_casters==blend_casters && retained->show_transparent==show_transparent) {
            prepared_faces+=retained->opaque_faces+retained->blend_faces;
            if(object.shadow_mask)frame.metrics.shadow_missing_masks+=retained->missing_masks;
            return;
        }
        if(retained) {
            indirect_->release_faces(*retained);
            retained->opaque_faces=retained->blend_faces=retained->triangles=retained->caster_kinds=retained->missing_masks=0;
            retained->visibility_revision=retained->content_revision;retained->visibility_page=mesh.index_page.get();retained->visibility_ready=true;
            retained->blend_casters=blend_casters;retained->show_transparent=show_transparent;
        }
        for (std::size_t i=0;i<mesh.sections.size();++i) {
            ++frame.metrics.visibility_cpu_face_visits;
            const auto& section=mesh.sections[i]; if (!section.index_count) continue;
            if (object.hud_visible && prepared_hud_faces>=hud_faces) {
                if(object.main_visible || object.probe_visible || object.hud_visible)++dropped_draws_;
                invalidate_shadow(object.shadow_mask);continue;
            }
            const auto& material=i<instance.faces.size() ? instance.faces[i] : default_material;
            if(material.hidden || (material.invisible && !show_transparent)) continue;
            const auto& local_center=instance.skin ? instance.skin->section_centers[i] : mesh.section_centers[i];
            XMFLOAT3 center; XMStoreFloat3(&center,XMVector3TransformCoord(XMLoadFloat3(&local_center),world));
            const float depth=-XMVectorGetZ(XMVector3TransformCoord(XMLoadFloat3(&center),view));
            Draw draw{&instance,&mesh,&section,&material,depth,palette,morph,std::uint32_t(object_index)};
            const bool blended=is_blended(material);
            if(retained) {
                const auto missing_before=frame.metrics.shadow_missing_masks;
                const auto kind=face_caster(instance,material,blended);
                retained->missing_masks+=frame.metrics.shadow_missing_masks-missing_before;
                if(!object.shadow_mask)frame.metrics.shadow_missing_masks=missing_before;
                if(kind)retained->caster_kinds|=1u<<*kind;
                (blended ? retained->blend_faces : retained->opaque_faces)++;
                retained->triangles+=section.index_count/3;
                draw.shadow=kind ? *kind+1 : 0;
                scratch.scene_updates.push_back(draw);++prepared_faces;
                continue;
            }
            if(object.shadow_mask)if(const auto kind=face_caster(instance,material,blended)) {
                draw.shadow=std::uint32_t(shadow_draws.size());
                shadow_draws.push_back({draw,*kind,object.shadow_mask});
            }
            if (object.main_visible) (blended ? transparent : opaque).push_back(draw);
            if (object.probe_visible) (blended ? probe_transparent : probe_opaque).push_back(draw);
            if(object.hud_visible) {draw.depth=center.x;(blended ? hud_transparent : hud_opaque).push_back(draw);++prepared_hud_faces;}
            else ++prepared_faces;
        }
    };
    if(!gather) {
    for(unsigned priority=0;priority<2;++priority) {
    // The second pass prepares shadow-only objects; time it as a whole, not per object.
    const auto shadow_prepare_start=stamp();
    for(std::size_t object_index=0;object_index<instances.size();++object_index) {
        auto& object=prepared[object_index];
        if((priority==0)!=(object.main_visible || object.probe_visible || object.hud_visible || object.impostor_capture>=0))continue;
        if (!object.main_visible && !object.probe_visible && !object.shadow_mask && !object.hud_visible && object.impostor_capture<0) continue;
        const auto& instance=instances[object_index];const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
        std::uint32_t palette=0,morph=0;
        if(instance.skin) {
            const auto& skin=*instance.skin;
            if(!object.skin_finite) {++frame.metrics.invalid_skin_instances; continue;}
            palette=admit_palette(skin,object_index);
            if(palette==UINT32_MAX) {++frame.metrics.invalid_skin_instances; continue;}
            if(mesh.morph_ranges) {
                const auto slot=admit_morph(skin,mesh,object_index);
                if(!slot) {++frame.metrics.invalid_skin_instances;continue;}
                morph=*slot;
            }
        }
        object.valid=true;
        if (detailed) ++frame.metrics.prepared_instances;
        // The skin flag carries where the instance's outfit openness starts, in words above its low bit.
        const std::uint32_t open_word=outfit_open && open_slots[object_index] ? open_slots[object_index]->word : 0;
        object.constants.normal[0].extra=palette; object.constants.normal[1].extra=mesh.weights ? 1u|(open_word<<1) : 0u; object.constants.normal[2].extra=morph;
        const IndirectState::CachedObject* retained=gpu_scene && !instance.hud ? indirect_->active_objects[object_index] : nullptr;
        if(retained && instance.skin) {
            object.centers=true;object.center_base=unsigned(skin_center_count);skin_center_count+=instance.skin->section_centers.size();
        }
        prepare_faces(object_index,palette,morph);
    }
    if(detailed && priority==1)frame.metrics.shadow_prepare_ms+=milliseconds(shadow_prepare_start,Clock::now());
    }
    } else {
    // Palette, morph and section-centre slots are handed out in list order, main and probe admission before
    // shadow-only geometry, so that walk stays on this thread. What it needs of each instance was gathered on
    // the pool above, and it reads only that: the walk used to read every instance in view, its mesh, its pose
    // and its retained object here, on one thread, 3.3 ms for 19,000 instances in a crowd.
    using Admit=PreparationState::Admit;
    auto& admits=scratch.admits;
    for(unsigned priority=0;priority<2;++priority) {
        const auto shadow_prepare_start=stamp();
        const std::uint8_t want=Admit::listed|(priority ? Admit::shadow_only : 0);
        for(std::size_t object_index=0;object_index<instances.size();++object_index) {
            auto& admit=admits[object_index];
            if((admit.flags&(Admit::listed|Admit::shadow_only))!=want)continue;
            if(admit.flags&Admit::invalid) {++frame.metrics.invalid_skin_instances;continue;}
            std::uint32_t palette=0,morph=0;
            if(admit.flags&Admit::skinned) {
                // A palette the pool found ready is one the pose's maker certified, with its binding kept: its job
                // is added from the record. Any other goes the long way, by its pose.
                if(const auto* found=frame.skin_offsets.find(admit.palette))palette=*found;
                else if(admit.ready && admit.job_count<=max_frame_skin_matrices-frame.skin_matrix_count &&
                        gpu_skin_->add(GpuSkinPalette::Ready{admit.joints,admit.job_first,admit.job_count},frame.skin_matrix_count)) {
                    palette=frame.skin_matrix_count;frame.skin_matrix_count+=admit.job_count;
                    frame.skin_offsets.insert(admit.palette,palette);++skin_palettes_prevalidated_total_;
                } else palette=admit_palette(*instances[object_index].skin,object_index);
                if(palette==UINT32_MAX) {++frame.metrics.invalid_skin_instances;continue;}
                if(admit.flags&Admit::morph) {
                    const auto& instance=instances[object_index];
                    const auto slot=admit_morph(*instance.skin,*meshes_[std::uint32_t(instance.mesh)].mesh,object_index);
                    if(!slot) {++frame.metrics.invalid_skin_instances;continue;}
                    morph=*slot;
                }
            }
            admit.valid=true;admit.palette_offset=palette;admit.morph_slot=morph;
            if (detailed) ++frame.metrics.prepared_instances;
            if(admit.flags&Admit::centers) {admit.center_base=unsigned(skin_center_count);skin_center_count+=admit.center_count;}
            if(admit.flags&Admit::walk)prepare_faces(object_index,palette,morph);
            else {prepared_faces+=admit.faces;frame.metrics.shadow_missing_masks+=admit.missing;}
        }
        if(detailed) {
            if(priority==1)frame.metrics.shadow_prepare_ms+=milliseconds(shadow_prepare_start,Clock::now());
            else frame.metrics.draw_prepare_objects_walk_ms=milliseconds(shadow_prepare_start,Clock::now());
        }
    }
    }
    scratch.skin_centers.resize(skin_center_count);
    const auto constants_start=stamp();
    pooled(PreparationState::site_constants,instances.size(),[&](std::size_t first,std::size_t last,unsigned) {
        const auto hud_clip=XMLoadFloat4x4(&hud_projection);
        for(auto object_index=first;object_index<last;++object_index) {
            auto& object=prepared[object_index];
            if(gather) {
                // What the walk handed this instance, written into its record here, on the pool.
                const auto& admit=scratch.admits[object_index];
                if(!admit.valid)continue;
                object.valid=true;
                const std::uint32_t open_word=outfit_open && open_slots[object_index] ? open_slots[object_index]->word : 0;
                object.constants.normal[0].extra=admit.palette_offset;
                object.constants.normal[1].extra=(admit.flags&PreparationState::Admit::weights) ? 1u|(open_word<<1) : 0u;
                object.constants.normal[2].extra=admit.morph_slot;
                if(admit.flags&PreparationState::Admit::centers) {object.centers=true;object.center_base=admit.center_base;}
            } else if(!object.valid)continue;
            const auto world=XMLoadFloat4x4(&object.world);
            if (object.main_visible) XMStoreFloat4x4(&object.constants.wvp,eye_relative(object.world,camera.position)*relative_view_projection);
            if (object.hud_visible) XMStoreFloat4x4(&object.constants.wvp,world*hud_clip);
            const auto& normal=scratch.transforms[object_index].normal;
            for (unsigned row=0;row<3;++row) object.constants.normal[row].value={normal.m[row][0],normal.m[row][1],normal.m[row][2]};
            if (object.probe_visible) XMStoreFloat4x4(&object.probe_wvp,eye_relative(object.world,probe_eye)*probe_relative_view_projection);
            if(object.centers) {
                const auto& centers=instances[object_index].skin->section_centers;
                std::copy(centers.begin(),centers.end(),scratch.skin_centers.begin()+object.center_base);
            }
        }
    });
    const auto shadow_fit_start=stamp();
    if(detailed) {
        frame.metrics.draw_prepare_phase_ms[3]=milliseconds(objects_phase_start,shadow_fit_start);
        frame.metrics.draw_prepare_objects_constants_ms=milliseconds(constants_start,shadow_fit_start);
    }
    std::array<std::vector<bool>,shadows::map_count> caster_seen;
    if(render_shadows)for(auto& seen:caster_seen)seen.resize(instances.size());
    for(const auto& item:shadow_draws)for(unsigned c=0;c<shadows::map_count;++c)if((item.mask&(1u<<c)) && !caster_seen[c][item.draw.object]) {
        caster_seen[c][item.draw.object]=true;cascades[c].include(prepared[item.draw.object].sphere);
        ++frame.metrics.shadow_casters[c];
    }
    if(gpu_scene) {
        // Each range fits its own copy of the cascades and counts for itself; depth ranges,
        // validity and counts then combine exactly as one pass would have left them.
        struct Fitted {
            std::array<shadows::Cascade,shadows::map_count> cascades;
            std::array<unsigned,GpuVisibility::view_count> kinds{};
            std::array<std::uint64_t,shadows::map_count> casters{};
            std::uint64_t opaque=0,blend=0,triangles=0;
        };
        std::array<Fitted,PreparationState::max_workers> fitted;
        for(auto& range:fitted)range.cascades=cascades;
        const auto fit_ranges=pooled(PreparationState::site_fit,instances.size(),[&](std::size_t first,std::size_t last,unsigned range) {
            auto& fit=fitted[range];
            for(auto i=first;i<last;++i) {
                if(!indirect_->active_objects[i])continue;
                const auto& object=prepared[i];const auto& cached=*indirect_->active_objects[i];
                if(!object.valid || instances[i].hud)continue;
                const auto main_kinds=unsigned(cached.opaque_faces!=0)|(unsigned(cached.blend_faces!=0)<<1);
                if(object.probe_visible)fit.kinds[3]|=main_kinds;
                if(object.main_visible) {
                    // The single-sided blended faces' list (blend_cull).
                    fit.kinds[0]|=main_kinds|(main_kinds&2u)<<1;
                    fit.opaque+=cached.opaque_faces;fit.blend+=cached.blend_faces;fit.triangles+=cached.triangles;
                }
                if(cached.caster_kinds)for(unsigned c=0;c<shadows::map_count;++c)if(object.shadow_mask&(1u<<c)) {
                    fit.cascades[c].include(object.sphere);++fit.casters[c];fit.kinds[shadows::visibility_view(c)]|=cached.caster_kinds;
                }
            }
        });
        for(unsigned range=0;range<fit_ranges;++range) {
            const auto& fit=fitted[range];
            for(unsigned view=0;view<visibility_kinds.size();++view)visibility_kinds[view]|=fit.kinds[view];
            frame.metrics.opaque_candidates+=fit.opaque;frame.metrics.transparent_candidates+=fit.blend;frame.metrics.candidate_triangles+=fit.triangles;
            for(unsigned c=0;c<shadows::map_count;++c) {
                cascades[c].valid=cascades[c].valid && fit.cascades[c].valid;
                cascades[c].fit_min_z=std::min(cascades[c].fit_min_z,fit.cascades[c].fit_min_z);
                cascades[c].fit_max_z=std::max(cascades[c].fit_max_z,fit.cascades[c].fit_max_z);
                frame.metrics.shadow_casters[c]+=fit.casters[c];
            }
        }
    }
    for(auto& cascade:cascades)cascade.finish();
    // The ring's part keeps the projection its drawing began with (shadows::fit_ring), whatever its casters added. A
    // frame that could not hold all of them (invalidate_shadow) leaves the ring to be drawn again, as does a mask
    // that has arrived for a caster left out for want of it.
    if(shadow_state.drawing>=0) {
        auto& ring=shadow_state.rings[shadow_state.drawing];
        if(!cascades[shadows::ring_map].valid)ring.moved_far=true;
        cascades[shadows::ring_map]=ring.next;
    }
    if(frame.metrics.shadow_missing_masks!=shadow_state.missing_masks) {
        shadow_state.missing_masks=frame.metrics.shadow_missing_masks;
        for(auto& ring:shadow_state.rings)ring.moved_far=true;
    }
    // The shared map was drawn with exactly this cascade; nothing was fitted to it this frame.
    if(share_probe_shadow)cascades[shadows::probe_map]=shadows_->probe_cascade;
    auto shadow_constants=shadows::constants(cascades,camera,sun,shadow_mode_==shadows::Mode::on,
        {shadow_settings_.softness,shadow_settings_.penumbra,shadow_settings_.search_samples,shadow_settings_.filter_samples,shadow_settings_.soft_far,
         shadow_settings_.detail_blur});
    // The rings' drawings in use, each in its layer, and which layer stands for what (shadows.hlsli sun_cascades).
    frame.metrics.shadow_distance=render_shadows ? shadows::distance : 0.f;
    if(shadow_state.ring_mode && render_shadows) {
        float reach=shadows::distance;unsigned first=3;
        for(unsigned k=0;k<shadows::ring_count;++k)if(shadow_state.ring_mode&(1u<<k)) {
            const auto& ring=shadow_state.rings[k];
            (&shadow_constants.layers.x)[k]=ring.layer>=0 ? unsigned(ring.layer) : shadows::no_layer;
            if(ring.layer>=0)shadow_constants.place(unsigned(ring.layer),ring.front,camera.position);
            first=std::min(first,k);reach=std::max(reach,shadows::ring_radius[k]);
        }
        shadow_constants.layers.w=first;
        reach=std::min(reach,std::max(shadow_settings_.distance,shadows::distance));
        shadow_constants.range={shadows::distance,reach,1,0};frame.metrics.shadow_distance=reach;
    }
    // The soft filter's noise changes each frame only while temporal antialiasing averages it.
    if(taa)shadow_constants.soft.z=float(taa->sequence%64);
    if(detailed)frame.metrics.shadow_prepare_ms+=milliseconds(shadow_fit_start,Clock::now());
    if (detailed) frame.metrics.draw_prepare_phase_ms[4]=milliseconds(shadow_fit_start,Clock::now());
    if (detailed) frame.metrics.draw_prepare_ms=std::max(0.,milliseconds(draw_prepare_start,Clock::now())-frame.metrics.occlusion_ms);
    segment(1);
    if (draw_counts) {
        frame.metrics.opaque_candidates+=opaque.size();frame.metrics.transparent_candidates+=transparent.size();
        frame.metrics.prepared_faces=prepared_faces;
        for (const auto& draw:opaque) frame.metrics.candidate_triangles+=draw.section->index_count/3;
        for (const auto& draw:transparent) frame.metrics.candidate_triangles+=draw.section->index_count/3;
    }
    auto resource_prepare_start=stamp();
    const auto palette_bytes=std::uint64_t(frame.skin_matrix_count)*sizeof(XMFLOAT4X4);
    if(!frame.skin_palette || frame.skin_palette->getDesc().byteSize<palette_bytes) {
        // This frame slot's fence completed before recording; old bindings cannot be in flight.
        frame.skin_bindings.clear();
        frame.skin_palette=device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::bit_ceil(palette_bytes)).setStructStride(sizeof(XMFLOAT4X4))
            .setCanHaveUAVs(true).setDebugName("frame skin palettes").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(frame.skin_palette),"skin palette allocation failed");
    }
    for(const auto& range:frame.skin_uploads)
        write(frame.skin_palette,frame.skin_matrices.data()+range.source,std::uint64_t(range.count)*64,std::uint64_t(range.destination)*64);
    const auto skin_slot=unsigned(&frame-frames_.data());
    frame.upload_written+=gpu_skin_->upload(commands,skin_slot,frame.skin_palette);
    frame.metrics.skin_cpu_upload_bytes=frame.skin_matrices.size()*64;
    frame.metrics.skin_joint_upload_bytes=std::uint64_t(gpu_skin_->joint_count())*64;
    frame.metrics.skin_binding_upload_bytes=gpu_skin_->binding_upload_bytes;
    frame.metrics.skin_job_upload_bytes=std::uint64_t(gpu_skin_->job_count())*16;
    frame.metrics.skin_gpu_palettes=gpu_skin_->job_count();frame.metrics.skin_gpu_matrices=gpu_skin_->matrices();
    if(gpu_skin_->job_count()) {
        const auto skin_start=stamp();begin_stage(skin_palette_expand);gpu_skin_->dispatch(commands,skin_slot);
        end_stage(skin_palette_expand,skin_start);
    }
    const auto morph_bytes=frame.morphs.size()*sizeof(MorphParameters);
    if(!frame.morph_buffer || frame.morph_buffer->getDesc().byteSize<morph_bytes) {
        frame.skin_bindings.clear();
        frame.morph_buffer=device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::bit_ceil(frame.morphs.size())*sizeof(MorphParameters)).setStructStride(sizeof(MorphParameters))
            .setDebugName("frame morph weights").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
        check(bool(frame.morph_buffer),"morph parameter allocation failed");
    }
    write(frame.morph_buffer,frame.morphs.data(),morph_bytes);
    frame.metrics.morph_parameter_bytes=morph_bytes;
    frame.metrics.skin_palette_bytes=palette_bytes;
    nvrhi::IBindingSet* taa_geometry=nullptr;
    if(taa) {
        auto& slot=taa->slots[skin_slot];
        const auto& previous=taa_history ? frames_[(submitted_-1)%frames_.size()] : frame;
        taa->objects.assign(std::max<std::size_t>(1,instances.size()),{});
        // Retained objects carry their own previous-frame state; only the compatibility path
        // still looks objects up by identity.
        const bool retained_motion=indirect_ && !force_direct_submission_ && instances.size()<=scene_table_limit_;
        taa->current_objects.clear();
        if(!retained_motion)taa->current_objects.reserve(instances.size());
        // Both are relative to the previous frame's eye, like the current frame's clip positions.
        const auto previous_clip=XMLoadFloat4x4(&taa->previous_view_projection);
        const auto previous_eye=taa->previous_camera.position;
        for(std::size_t i=0;i<instances.size();++i) {
            const auto& instance=instances[i];
            const auto& object=prepared[i];
            if(!object.valid || !object.main_visible || !instance.render_identity || !instance.content_revision || instance.impostor)continue;
            const auto palette=object.constants.normal[0].extra,morph=object.constants.normal[2].extra;
            if(auto* cached=retained_motion ? indirect_->active_objects[i] : nullptr) {
                if(taa_history && cached->motion_frame==submitted_ && cached->motion_mesh==instance.mesh && cached->motion_revision==instance.content_revision) {
                    auto& motion=taa->objects[i];
                    XMStoreFloat4x4(&motion.clip,eye_relative(cached->motion_world,previous_eye)*previous_clip);
                    motion.skin={cached->motion_palette,cached->motion_morph,1,0};
                }
                cached->motion_world=object.world;cached->motion_frame=submitted_+1;cached->motion_mesh=instance.mesh;
                cached->motion_revision=instance.content_revision;cached->motion_palette=palette;cached->motion_morph=morph;
                continue;
            }
            taa->current_objects.emplace(instance.render_identity,TemporalAA::Object{object.world,instance.mesh,instance.content_revision,palette,morph});
            if(!taa_history)continue;
            const auto old=taa->previous_objects.find(instance.render_identity);
            if(old==taa->previous_objects.end() || old->second.mesh!=instance.mesh || old->second.revision!=instance.content_revision)continue;
            auto& motion=taa->objects[i];
            XMStoreFloat4x4(&motion.clip,eye_relative(old->second.world,previous_eye)*previous_clip);
            motion.skin={old->second.palette,old->second.morph,1,0};
        }
        const auto bytes=taa->objects.size()*sizeof(TemporalAA::Motion);
        if(!slot.objects || slot.objects->getDesc().byteSize<bytes) {
            slot.objects=device_->createBuffer(nvrhi::BufferDesc().setByteSize(std::bit_ceil(taa->objects.size())*sizeof(TemporalAA::Motion))
                .setStructStride(sizeof(TemporalAA::Motion)).setDebugName("TAA previous geometry")
                .enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
            check(bool(slot.objects),"TAA motion buffer unavailable");
        }
        write(slot.objects,taa->objects.data(),bytes);
        slot.geometry=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,slot.objects))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,previous.skin_palette))
            .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,previous.morph_buffer))
            .addItem(nvrhi::BindingSetItem::ConstantBuffer(0,taa->jitter)),taa->geometry_layout);
        check(bool(slot.geometry),"TAA geometry binding unavailable");
        taa_geometry=slot.geometry;
    }
    frame.metrics.skin_palettes_prevalidated_total=skin_palettes_prevalidated_total_;
    frame.metrics.skin_matrices_validated_total=skin_matrices_validated_total_;
    if (diagnostics) {
        std::lock_guard lock(resources_);
        for(const auto& slot:meshes_) if(slot.mesh && slot.mesh->weights) frame.metrics.skin_weight_bytes+=slot.mesh->weights->getDesc().byteSize;
        for(const auto& retired:retired_) if(retired.mesh.weights) frame.metrics.skin_weight_bytes+=retired.mesh.weights->getDesc().byteSize;
    }
    const auto skin_binding=[&](std::uint64_t handle) {
        auto found=frame.skin_bindings.find(handle);
        if(found==frame.skin_bindings.end()) {
            auto* weights=handle==no_texture ? zero_weights_.Get() : meshes_[std::uint32_t(handle)].mesh->weights.Get();
            auto binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,frame.skin_palette))
                .addItem(nvrhi::BindingSetItem::RawBuffer_SRV(1,weights)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,frame.morph_buffer))
                .addItem(nvrhi::BindingSetItem::RawBuffer_SRV(3,skin_open_buffer_)),skin_layout_);
            check(bool(binding),"skin binding creation failed");
            found=frame.skin_bindings.emplace(handle,std::move(binding)).first;
        }
        return found->second.Get();
    };
    if (detailed) frame.metrics.resource_prepare_ms=milliseconds(resource_prepare_start,Clock::now());
    segment(2);
    const auto sort_start=stamp();
    if(indirect_ && !force_direct_submission_ && !cross_page_indirect_ && !opaque.empty() &&
       std::any_of(opaque.begin(),opaque.end(),[&](const auto& draw){return draw.mesh->index_page!=opaque.front().mesh->index_page;})) {
        if(!run_occlusion)scratch.batch_projection.clear(view_projection);
        std::size_t begin=0;OcclusionBuffer::Bounds occupied;
        const auto group=[&](std::size_t end) {
            // Overlapping objects retain input order, including coplanar depth-test ties.
            std::stable_sort(opaque.begin()+begin,opaque.begin()+end,[](const Draw& a,const Draw& b) {
                return std::less<IndexPage*>{}(a.mesh->index_page.get(),b.mesh->index_page.get());
            });
            begin=end;occupied={};
        };
        for(std::size_t first=0;first<opaque.size();) {
            const auto object_index=opaque[first].object;
            auto end=first+1;while(end<opaque.size() && opaque[end].object==object_index)++end;
            const auto& object=prepared[object_index];
            const auto bounds=run_occlusion ? object.screen : scratch.batch_projection.project(object.sphere);
            if(!bounds.valid) {group(first);begin=end;}
            else {
                if(occupied.valid && bounds.x0<=occupied.x1 && bounds.x1>=occupied.x0 &&
                   bounds.y0<=occupied.y1 && bounds.y1>=occupied.y0)group(first);
                if(!occupied.valid)occupied=bounds;
                else {
                    occupied.x0=std::min(occupied.x0,bounds.x0);occupied.x1=std::max(occupied.x1,bounds.x1);
                    occupied.y0=std::min(occupied.y0,bounds.y0);occupied.y1=std::max(occupied.y1,bounds.y1);
                }
            }
            first=end;
        }
        group(opaque.size());
    }
    // Per-pixel lists need no draw order.
    if(!oit)std::stable_sort(transparent.begin(),transparent.end(),[](const Draw& a,const Draw& b) { return a.depth>b.depth; });
    if (detailed) frame.metrics.sort_ms=milliseconds(sort_start,Clock::now());
    resource_prepare_start=stamp();
    const auto prepare_surface=[&](const std::shared_ptr<const material::BoundSurface>& owner)->PreparationState::Surface& {
        auto& cached=scratch.surfaces[owner.get()];
        if(cached.seen!=submitted_ || !cached.revision) {
            unsigned ready=0;
            for(unsigned i=0;i<6;++i)if(texture_ready(owner->textures[i].handle))ready|=1u<<i;
            if(!cached.revision || cached.owner.expired() || cached.source!=*owner || cached.ready!=ready) {
                cached.owner=owner;cached.source=*owner;cached.ready=ready;cached.revision=++scratch.surface_revision;
            }
            cached.seen=submitted_;
        }
        return cached;
    };
    // The set this frame gave a ground, filled in below before any face asks.
    const auto terrain_set=[&](const material::BoundTerrain* value)->std::uint32_t {
        for(const auto& known:scratch.frame_terrain)if(known.first==value)return known.second;
        return 0;
    };
    const auto material_values=[&](const FaceMaterial& material,const material::BoundSurface* layer=nullptr) {
        MaterialConstants value{};
        value.scale_offset={material.scale.x,material.scale.y,material.offset.x,material.offset.y};
        value.rotation_flags={std::cos(material.rotation),std::sin(material.rotation),material.fullbright ? 1.f : 0.f,
                              material.alpha_mask ? material.alpha_cutoff : -1.f};
        if (layer || material.surface) {
            const auto& surface=layer ? *layer : *material.surface;
            auto* cached=layer ? nullptr : &prepare_surface(material.surface);
            const bool hit=cached && cached->packed_revision==cached->revision;
            if(hit) {
                const auto scale=value.scale_offset,rotation=value.rotation_flags;
                value=cached->value;value.scale_offset=scale;value.rotation_flags=rotation;
            } else {
            value.base_color={surface.base_color[0],surface.base_color[1],surface.base_color[2],surface.base_color[3]};
            value.emissive_strength={surface.emissive[0],surface.emissive[1],surface.emissive[2],surface.emissive_strength};
            value.pbr_factors={surface.metallic,surface.roughness,surface.normal_scale,surface.occlusion_strength};
            value.legacy_factors={surface.legacy_exponent,surface.legacy_environment,surface.alpha_cutoff,surface.glow};
            value.legacy_specular={surface.legacy_specular_color[0]/255.f,surface.legacy_specular_color[1]/255.f,
                                   surface.legacy_specular_color[2]/255.f,surface.legacy_specular_color[3]/255.f};
            value.normal_frame={surface.normal_frame[0],surface.normal_frame[1],surface.normal_frame[2],surface.normal_frame[3]};
            value.flags={unsigned(surface.model)+1u,unsigned(surface.alpha),0,0};
            for (unsigned i=0;i<6;++i) {
                const auto& texture=surface.textures[i];
                value.uv_rows[2*i]={texture.uv.u[0],texture.uv.u[1],texture.uv.u[2],0};
                value.uv_rows[2*i+1]={texture.uv.v[0],texture.uv.v[1],texture.uv.v[2],0};
            }
            if (surface.fullbright) value.flags.w|=1u<<6;
            if (surface.double_sided) value.flags.w|=1u<<7;
            if (surface.planar) value.flags.w|=1u<<8;
            if (surface.skin) value.flags.w|=1u<<9;
            if (surface.skin_layer) value.flags.w|=1u<<11;
            if (surface.skin_mesh) value.flags.w|=1u<<12;
            if (surface.hair) value.flags.w|=1u<<13;
            if (surface.hair_across) value.flags.w|=1u<<14;
            if (surface.probe_volume) value.flags.w|=1u<<15;
            if(cached){cached->value=value;cached->packed_revision=cached->revision;}
            }
            value.flags.w&=~(63u|1u<<10);
            for(unsigned i=0;i<6;++i)if(surface.textures[i].present &&
                (cached ? bool(cached->ready&(1u<<i)) : texture_ready(surface.textures[i].handle)))value.flags.w|=1u<<i;
            // The rez effect (scene.hlsl, rez_surface): a base map asked for and still loading, or when the one
            // there arrived (read from the material by the direct renderer only; Renderer::texture_arrival).
            if(surface.textures[0].present && !(value.flags.w&1u))value.flags.w|=1u<<10;
            value.rez={-1e6f,0,0,0};
            if(!layer && (value.flags.w&1u)) {const auto arrival=texture_arrival(surface.textures[0].handle);value.rez={arrival.x,arrival.y,0,0};}
        }
        if (material.terrain) {value.flags.x=4;value.flags.z=terrain_set(material.terrain.get());}
        if (material.impostor) value.flags.x=5;
        if (const auto& a=material.animation;a.mode) {
            value.animation={a.start,a.length,a.rate,a.began};value.animation_mode={a.mode,a.size_x,a.size_y,0};
        }
        return value;
    };
    // Every PBR ground in the frame, once each: this region's and those of the regions beside it. A
    // region's patches follow one another, so the last ground seen answers nearly every time.
    auto& frame_terrain=scratch.frame_terrain;frame_terrain.clear();
    const material::BoundTerrain* last_terrain=nullptr;
    const auto note_terrain=[&](const material::BoundTerrain* value) {
        if(value==last_terrain)return;
        last_terrain=value;
        for(const auto& known:frame_terrain)if(known.first==value)return;
        frame_terrain.push_back({value,terrain_set_count});
    };
    if(gpu_scene) {
        for(std::size_t i=0;i<instances.size();++i) {
            const auto* object=indirect_->active_objects[i];
            if(!object)continue;
            if(object->terrain)note_terrain(object->terrain);
            if(instances[i].hud && !(instances[i].render_identity && instances[i].content_revision))
                for(const auto& face:instances[i].faces)if(face.terrain)note_terrain(face.terrain.get());
        }
    } else for (std::size_t i=0;i<instances.size();++i) for (const auto& face:instances[i].faces) if (face.terrain) note_terrain(face.terrain.get());
    // Grounds already holding a set keep it, then the new ones take sets nothing in this frame uses.
    auto& terrain_sets=scratch.terrain_sets;const auto terrain_serial=++scratch.terrain_serial;
    for(auto& [value,set]:frame_terrain)for(unsigned i=0;i<terrain_set_count;++i)if(terrain_sets[i].seen && terrain_sets[i].value==*value) {
        set=i;terrain_sets[i].seen=terrain_serial;break;
    }
    bool terrain_overflow=false;
    for(auto& [value,set]:frame_terrain)if(set==terrain_set_count) {
        for(unsigned i=0;i<terrain_set_count && set==terrain_set_count;++i)
            if(terrain_sets[i].seen==terrain_serial && terrain_sets[i].value==*value)set=i;
        for(unsigned i=0;i<terrain_set_count && set==terrain_set_count;++i)if(terrain_sets[i].seen!=terrain_serial) {
            terrain_sets[i].value=*value;terrain_sets[i].seen=terrain_serial;set=i;
        }
        // More grounds in view than sets: the rest are drawn with the first set's, rather than not at all.
        if(set==terrain_set_count) {set=0;terrain_overflow=true;}
    }
    // A ground borrowing a set can be given its own in any later frame, which no content revision
    // reports: while any borrow, and the frame after, have the terrain faces compare their records again.
    if(gpu_scene && (terrain_overflow || scratch.terrain_overflow))for(std::size_t i=0;i<instances.size();++i)
        if(auto* object=indirect_->active_objects[i];object && object->terrain)++object->content_revision;
    scratch.terrain_overflow=terrain_overflow;
    auto& terrain_constants=scratch.terrain_constants;auto& terrain_wanted=scratch.terrain_wanted;
    terrain_constants.resize(4*terrain_set_count);terrain_wanted.assign(20*terrain_set_count,white_texture_.Get());
    unsigned terrain_used=1;
    for(unsigned set=0;set<terrain_set_count;++set) {
        const bool live=terrain_sets[set].seen==terrain_serial;
        if(live)terrain_used=set+1;
        for(unsigned layer=0;layer<4;++layer) {
            const auto& surface=terrain_sets[set].value[layer];
            terrain_constants[set*4+layer]=live ? material_values(FaceMaterial{},&surface) : MaterialConstants{};
            if(live)for(unsigned slot=0;slot<5;++slot)if(const auto handle=surface.textures[slot].handle;texture_ready(handle))
                terrain_wanted[set*20+layer*5+slot]=textures_[std::uint32_t(handle)].texture->texture.Get();
        }
    }
    // 320 descriptors: made again only when a map changes, not every frame.
    if(!scratch.terrain_binding || terrain_wanted!=scratch.terrain_textures) {
        auto terrain_binding=nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,terrain_buffer_));
        for(unsigned i=0;i<terrain_wanted.size();++i) {
            const auto slot=i%5;
            auto item=nvrhi::BindingSetItem::Texture_SRV(0,terrain_wanted[i],sampled_format(terrain_wanted[i],slot==0 || slot==3));
            terrain_binding.addItem(item.setArrayElement(i));
        }
        scratch.terrain_binding=device_->createBindingSet(terrain_binding,terrain_layout_);
        check(bool(scratch.terrain_binding),"terrain material binding creation failed");
        scratch.terrain_textures=terrain_wanted;
    }
    write(terrain_buffer_,terrain_constants.data(),sizeof(MaterialConstants)*4*terrain_used);
    frame.terrain_binding=scratch.terrain_binding;
    if (detailed) frame.metrics.resource_prepare_ms+=milliseconds(resource_prepare_start,Clock::now());
    segment(3);
    const auto indirect_prepare_start=stamp();
    auto indirect_phase_start=indirect_prepare_start;
    const auto finish_indirect_phase=[&](double& duration) {
        if(detailed) {const auto now=Clock::now();duration+=milliseconds(indirect_phase_start,now);indirect_phase_start=now;}
    };
    // Operations and record tables retain capacity across frames; source pointers live for this call only.
    std::vector<IndirectState::Operation> unused_operations;
    auto& opaque_operations=indirect_ ? indirect_->opaque_operations : unused_operations;
    auto& transparent_operations=indirect_ ? indirect_->transparent_operations : unused_operations;
    opaque_operations.clear();transparent_operations.clear();
    scratch.retained_pages.clear();
    for(const auto& page:frame.index_pages)scratch.retained_pages.insert(page.get());
    const auto retain_page=[&](const std::shared_ptr<IndexPage>& page) {
        if(page && scratch.retained_pages.insert(page.get()).second)frame.index_pages.push_back(page);
    };
    unsigned main_indirect_count=0;
    bool main_cross_page=false; // Packed draws stay cheaper when no batch crosses a page.
    IndirectState::Slot* indirect_slot=nullptr;
    // References a frame slot gives up one at a time while it records (a texture replaced by a
    // sharper one, a removed mesh); they go to the background releaser together when the frame is recorded.
    struct Dropped {
        DeferredRelease& releaser;std::vector<nvrhi::TextureHandle> textures;std::vector<nvrhi::BufferHandle> buffers;
        std::vector<std::shared_ptr<IndexPage>> pages;
        ~Dropped() {
            if(!textures.empty())releaser.release(std::move(textures));if(!buffers.empty())releaser.release(std::move(buffers));
            if(!pages.empty())releaser.release(std::move(pages));
        }
    } dropped{deferred_release_};
    indirect::Frame pass_constants{};
    const float animation_time=animation_clock();
    pass_constants.clock={animation_time,0,0,0};
    if (indirect_ && !force_direct_submission_ && instances.size()<=scene_table_limit_) {
        auto& state=*indirect_;
        auto& slot=state.slots[std::size_t(&frame-frames_.data())]; indirect_slot=&slot;
        const auto serial=submitted_+1;
        finish_indirect_phase(frame.metrics.indirect_setup_ms);
        state.view_masks.assign(state.objects.size(),0);
        // Each object's record is formed and compared with the table's on the pool: one object, one
        // record, one word of views, and nothing shared but what is only read. What differs, and what
        // the table does not hold yet, is then written here in the order one pass would have met it.
        for(auto& list:state.changed_objects)list.clear();
        for(auto& list:state.arrived_objects)list.clear();
        const auto object_ranges=pooled(PreparationState::site_objects,instances.size(),[&](std::size_t first,std::size_t last,unsigned range) {
        auto& changed=state.changed_objects[range];auto& arrived=state.arrived_objects[range];
        for (std::size_t i=first;i<last;++i) {
            const auto& instance=instances[i]; indirect::Object object{};
            if(!state.active_objects[i])continue;
            auto& cached=*state.active_objects[i];
            const auto& source=prepared[i]; if (!source.valid && (!gpu_scene || !cached.handle)) continue;
            cached.seen=serial;
            cached.faces.resize(meshes_[std::uint32_t(instance.mesh)].mesh->sections.size());
            // An object that no view draws this frame keeps its record as it stands. Its views are
            // empty (view_masks), so nothing reads the record, and rewriting it from a source that
            // was not prepared would upload it once on leaving every view and again on coming back:
            // each probe face has its own set of objects that only it sees.
            if(gpu_scene && !source.valid)continue;
            object.world=source.world;
            for (unsigned row=0;row<3;++row) {
                const auto n=source.constants.normal[row].value;
                object.normal[row]={n.x,n.y,n.z,0};
            }
            object.tint={instance.color.x,instance.color.y,instance.color.z,1};
            if(instance.avatar && !instance.avatar_preview && silhouette(instance.avatar_root,instance.avatar_own || instance.animesh_object))object.tint={0,0,0,1};
            object.scale={instance.scale.x,instance.scale.z,instance.scale.y,0};
            object.sphere=source.sphere;
            object.skin={source.constants.normal[0].extra,source.constants.normal[2].extra,source.constants.normal[1].extra>>1,0};
            unsigned views=0;
            if(gpu_scene && !instance.hud && source.valid) {
                views=unsigned(source.main_visible) | ((source.shadow_mask&3)<<1) | ((source.shadow_mask&28)<<2) | (unsigned(source.probe_visible)<<3);
                object.visibility={0,unsigned(i),source.center_base,0};
            }
            if(taa || oit)object.visibility.w=unsigned(i);
            if(!cached.handle) {arrived.push_back({std::uint32_t(i),views,object});continue;}
            // A handle the table no longer knows is left for the write below to refuse, on this frame's own thread.
            if(!state.objects.valid(cached.handle)) {changed.push_back({std::uint32_t(i),views,object});continue;}
            state.view_masks[cached.handle.index]=views;
            if(std::memcmp(&state.objects.value(cached.handle),&object,sizeof(object)))changed.push_back({std::uint32_t(i),views,object});
        }
        });
        for(unsigned range=0;range<object_ranges;++range) {
            for(const auto& item:state.changed_objects[range])state.objects.update(state.active_objects[item.index]->handle,item.object);
            for(const auto& item:state.arrived_objects[range]) {
                auto& cached=*state.active_objects[item.index];
                cached.handle=state.objects.create(item.object);
                if(cached.handle) {
                    if(state.view_masks.size()<=cached.handle.index)state.view_masks.resize(cached.handle.index+1);
                    state.view_masks[cached.handle.index]=item.views;
                }
            }
        }
        frame.metrics.indirect_retained_objects=state.retained_objects.size();
        frame.metrics.indirect_texture_dependencies=state.texture_dependencies;
        finish_indirect_phase(frame.metrics.indirect_objects_ms);
        std::size_t record_count=0;state.order.clear();
        std::vector<IndirectState::CachedDraw*> evictable;
        bool collected_evictions=false;
        const auto allocate_draw=[&](IndirectState::CachedDraw& draw) {
            if(draw.handle)return true;
            draw.handle=state.draws.create();if(draw.handle)return true;
            if(gpu_scene)return false;
            // Preserve this frame's referenced records while reclaiming unused cache entries under pressure.
            if(!collected_evictions) {
                const auto collect=[&](auto& object) {for(auto& face:object.faces)if(face.handle && face.seen!=serial)evictable.push_back(&face);};
                for(auto& [id,object]:state.retained_objects)collect(object);
                for(auto& object:state.cached_objects)collect(object);
                collected_evictions=true;
            }
            while(!evictable.empty()) {
                auto* victim=evictable.back();evictable.pop_back();
                if(victim->seen==serial || !victim->handle)continue;
                state.release_draw(*victim);draw.handle=state.draws.create();return bool(draw.handle);
            }
            return false;
        };
        auto& vertex_seen=state.vertex_seen;auto& texture_seen=state.texture_seen;
        vertex_seen.assign(2*resource_slot_ceiling+1,0);texture_seen.assign(texture_descriptor_count,0);
        if (slot.texture_written[0]!=0) {
            check(device_->writeDescriptorTable(slot.textures,nvrhi::BindingSetItem::Texture_SRV(0,white_texture_,nvrhi::Format::RGBA8_UNORM)),
                  "white indirect descriptor failed");
            slot.texture_written[0]=0; ++frame.metrics.indirect_descriptor_updates;
        }
        // False on frames that reuse a slot's last walk: its references already cover every
        // published object, so per-record lookups must not append duplicates.
        bool collect_references=true;
        const auto vertex_descriptor=[&](std::uint64_t handle,bool weights=false) {
            const auto index=std::uint32_t(handle)+1+(weights ? resource_slot_ceiling : 0);
            check(index<slot.vertex_written.size(),"indirect vertex descriptor out of range");
            if(vertex_seen[index])return index;
            const auto& mesh=*meshes_[std::uint32_t(handle)].mesh;
            const auto& buffer=weights ? mesh.weights : mesh.vertices;
            if (slot.vertex_written[index]!=handle) {
                check(device_->writeDescriptorTable(slot.vertices,nvrhi::BindingSetItem::RawBuffer_SRV(index,buffer)),"indirect vertex descriptor failed");
                slot.vertex_written[index]=handle; ++frame.metrics.indirect_descriptor_updates;
            }
            if (!vertex_seen[index]) {
                vertex_seen[index]=1;
                if(collect_references) {
                    auto& held=slot.vertex_refs[index];
                    if(held && held.Get()!=buffer.Get())dropped.buffers.push_back(std::move(held));
                    held=buffer;
                }
            }
            // Native indirect IBVs need frame ownership; the vertex-visit cache deduplicates meshes.
            if(gpu_scene && !weights && !mesh.index_page && collect_references)frame.visibility_index_buffers.push_back(mesh.indices);
            return index;
        };
        const auto texture_descriptor=[&](std::uint64_t handle,bool color) {
            if (!texture_ready(handle)) return 0u;
            const auto index=1+std::uint32_t(handle)*2+unsigned(color);
            check(index<slot.texture_written.size(),"indirect texture descriptor out of range");
            if(texture_seen[index])return index;
            const auto& texture=*textures_[std::uint32_t(handle)].texture;
            if(texture.shown_at<0)texture_arrival(handle);
            if (slot.texture_written[index]!=handle) {
                check(device_->writeDescriptorTable(slot.textures,nvrhi::BindingSetItem::Texture_SRV(index,texture.texture,
                      sampled_format(texture.texture,color))),"indirect texture descriptor failed");
                slot.texture_written[index]=handle; ++frame.metrics.indirect_descriptor_updates;
            }
            if (!texture_seen[index]) {
                texture_seen[index]=1;
                if(collect_references) {
                    auto& held=slot.texture_refs[index];
                    if(held && held.Get()!=texture.texture.Get())dropped.textures.push_back(std::move(held));
                    held=texture.texture;
                }
            }
            return index;
        };
        if(!gpu_scene) {
            // Per-draw references this frame; they are dropped at the slot's fence as before.
            if(slot.walk_epoch) {
                release_later(deferred_release_,slot.vertex_refs);release_later(deferred_release_,slot.texture_refs);
                release_later(deferred_release_,slot.walk_pages);release_later(deferred_release_,slot.walk_index_buffers);slot.walk_epoch=0;
            }
        } else if(slot.walk_epoch!=state.resource_epoch) {
            // Every published object with a ready mesh, in view or not, so the result stays
            // valid as the camera moves and only resource_epoch can invalidate it.
            release_later(deferred_release_,slot.vertex_refs);release_later(deferred_release_,slot.texture_refs);
            release_later(deferred_release_,slot.walk_pages);release_later(deferred_release_,slot.walk_index_buffers);
            const auto first_buffer=frame.visibility_index_buffers.size();
            std::unordered_set<const IndexPage*> walked_pages;
            for(std::size_t i=0;i<instances.size();++i) {
                if(instances[i].hud || !state.active_objects[i])continue;
                const auto& mesh=*meshes_[std::uint32_t(instances[i].mesh)].mesh;
                if(!mesh.ready)continue;
                vertex_descriptor(instances[i].mesh);if(mesh.weights)vertex_descriptor(instances[i].mesh,true);
                if(mesh.index_page && walked_pages.insert(mesh.index_page.get()).second)slot.walk_pages.push_back(mesh.index_page);
                retain_page(mesh.index_page);
            }
            // Each texture once, not once per object that uses it: retained objects already
            // index their textures by handle.
            for(const auto& [texture,users]:state.texture_users) {texture_descriptor(texture,false);texture_descriptor(texture,true);}
            slot.walk_index_buffers.assign(frame.visibility_index_buffers.begin()+first_buffer,frame.visibility_index_buffers.end());
            slot.walk_epoch=state.resource_epoch;++frame.metrics.indirect_descriptor_walks;
            slot.texture_event_cursor=state.texture_event_base+state.texture_events.size();
            slot.mesh_event_cursor=state.mesh_event_base+state.mesh_events.size();
        } else {
            // The walk is current; add the meshes that arrived since this slot last drew.
            {
                const auto first_buffer=frame.visibility_index_buffers.size();const auto held=slot.walk_index_buffers.size();
                const auto end=state.mesh_event_base+state.mesh_events.size();bool removed=false;
                for(auto position=std::max(slot.mesh_event_cursor,state.mesh_event_base);position<end;++position) {
                    const auto handle=static_cast<decltype(instances[0].mesh)>(state.mesh_events[std::size_t(position-state.mesh_event_base)]);
                    if(!has_mesh(handle)) {
                        removed=true;
                        // Removed: nothing draws with it, so let go of its buffers unless a newer mesh took its place.
                        const auto first=std::uint32_t(handle)+1;
                        for(const auto index:{first,first+std::uint32_t(resource_slot_ceiling)})
                            if(index<slot.vertex_written.size() && slot.vertex_written[index]==handle)
                                if(auto node=slot.vertex_refs.extract(index))dropped.buffers.push_back(std::move(node.mapped()));
                        continue;
                    }
                    const auto& mesh=*meshes_[std::uint32_t(handle)].mesh;
                    if(!mesh.ready)continue; // its upload raises another event
                    vertex_descriptor(handle);if(mesh.weights)vertex_descriptor(handle,true);
                    if(mesh.index_page && std::find(slot.walk_pages.begin(),slot.walk_pages.end(),mesh.index_page)==slot.walk_pages.end())
                        slot.walk_pages.push_back(mesh.index_page);
                }
                slot.mesh_event_cursor=end;
                // A page whose last mesh went: the pool is bounded, and its bytes are not free for new
                // meshes until every slot has let go.
                if(removed)std::erase_if(slot.walk_pages,[&](auto& page) {
                    if(page->users)return false;
                    dropped.pages.push_back(std::move(page));return true;
                });
                slot.walk_index_buffers.insert(slot.walk_index_buffers.end(),frame.visibility_index_buffers.begin()+first_buffer,frame.visibility_index_buffers.end());
                frame.visibility_index_buffers.insert(frame.visibility_index_buffers.end(),slot.walk_index_buffers.begin(),slot.walk_index_buffers.begin()+std::ptrdiff_t(held));
            }
            // The walk is current; catch this slot up on individual textures.
            const auto end=state.texture_event_base+state.texture_events.size();
            for(auto position=std::max(slot.texture_event_cursor,state.texture_event_base);position<end;++position) {
                const auto handle=state.texture_events[std::size_t(position-state.texture_event_base)];
                const auto first=1+std::uint32_t(handle)*2;
                if(first+1>=slot.texture_written.size())continue; // not a texture the tables can hold
                if(texture_ready(handle) && state.texture_users.contains(handle)) {
                    const auto& texture=*textures_[std::uint32_t(handle)].texture;
                    for(unsigned color=0;color<2;++color) {
                        if(slot.texture_written[first+color]!=handle) {
                            check(device_->writeDescriptorTable(slot.textures,nvrhi::BindingSetItem::Texture_SRV(first+color,texture.texture,
                                  sampled_format(texture.texture,color!=0))),"indirect texture descriptor failed");
                            slot.texture_written[first+color]=handle;++frame.metrics.indirect_descriptor_updates;
                        }
                        auto& held=slot.texture_refs[first+color];
                        if(held && held.Get()!=texture.texture.Get())dropped.textures.push_back(std::move(held));
                        held=texture.texture;
                    }
                } else for(unsigned color=0;color<2;++color) {
                    // Gone or not ready: nothing draws with it, so let go of it unless a newer texture took the slot.
                    if(slot.texture_written[first+color]==handle)
                        if(auto node=slot.texture_refs.extract(first+color))dropped.textures.push_back(std::move(node.mapped()));
                }
            }
            slot.texture_event_cursor=end;
            collect_references=false;
            for(const auto& page:slot.walk_pages)retain_page(page);
        }
        {
            auto applied=state.texture_event_base+state.texture_events.size();
            for(const auto& other:state.slots)if(other.walk_epoch==state.resource_epoch)applied=std::min(applied,other.texture_event_cursor);
            if(applied>state.texture_event_base) {
                state.texture_events.erase(state.texture_events.begin(),state.texture_events.begin()+std::ptrdiff_t(applied-state.texture_event_base));
                state.texture_event_base=applied;
            }
            // A slot that is current but not being used (or a run of events nothing consumes) must not let the list grow.
            if(state.texture_events.size()>65536) {state.texture_event_base+=state.texture_events.size();state.texture_events.clear();++state.resource_epoch;}
            auto meshes_applied=state.mesh_event_base+state.mesh_events.size();
            for(const auto& other:state.slots)if(other.walk_epoch==state.resource_epoch)meshes_applied=std::min(meshes_applied,other.mesh_event_cursor);
            if(meshes_applied>state.mesh_event_base) {
                state.mesh_events.erase(state.mesh_events.begin(),state.mesh_events.begin()+std::ptrdiff_t(meshes_applied-state.mesh_event_base));
                state.mesh_event_base=meshes_applied;
            }
            if(state.mesh_events.size()>65536) {state.mesh_event_base+=state.mesh_events.size();state.mesh_events.clear();++state.resource_epoch;}
        }
        frame.metrics.indirect_epoch_reasons=state.epoch_reasons;state.epoch_reasons={};
        frame.metrics.indirect_position_misses=state.position_misses;state.position_misses=0;
        finish_indirect_phase(frame.metrics.indirect_setup_ms);
        const auto main_end=opaque.size()+transparent.size(),shadow_end=main_end+shadow_draws.size();
        const auto probe_opaque_end=shadow_end+probe_opaque.size(),probe_end=probe_opaque_end+probe_transparent.size();
        const auto hud_opaque_end=probe_end+hud_opaque.size(),all_end=hud_opaque_end+hud_transparent.size();
        for(std::size_t source=0;source<all_end+scratch.scene_updates.size();++source) {
            const bool scene_source=source>=all_end;
            const bool blended=source>=opaque.size() && source<opaque.size()+transparent.size();
            const bool main_source=source<opaque.size()+transparent.size();
            const auto shadow_source=source-opaque.size()-transparent.size();
            const bool shadow_source_item=source>=main_end && source<shadow_end;
            auto& item=scene_source ? scratch.scene_updates[source-all_end] : main_source ? (blended ? transparent[source-opaque.size()] : opaque[source]) :
                shadow_source_item ? shadow_draws[shadow_source].draw : source<probe_opaque_end ? probe_opaque[source-shadow_end] :
                source<probe_end ? probe_transparent[source-probe_opaque_end] : source<hud_opaque_end ? hud_opaque[source-probe_end] : hud_transparent[source-hud_opaque_end];
            auto& operations=blended ? transparent_operations : opaque_operations;
            if(shadow_source_item && prepared[item.object].main_visible)continue;
            const auto shadow_record_start=stamp();
            const auto& instance=*item.instance; const auto& mesh=*item.mesh; const auto& face=drawn_material(instance,*item.material);
            if ((!mesh.index_page && !scene_source) || (main_source && main_indirect_count>=std::min(65536u,scene_table_limit_))) {
                if(main_source)operations.push_back({&item,{},{},0});continue;
            }
            // Sampling avoids several clock reads on every face in a large crowd.
            const bool sample_record=detailed && frame.metrics.indirect_record_profile_candidates++%indirect_record_sample_stride==submitted_%indirect_record_sample_stride;
            auto sample_start=sample_record ? Clock::now() : Clock::time_point{};
            if(sample_record)++frame.metrics.indirect_record_profile_samples;
            const auto finish_record_sample=[&](double& duration) {
                if(sample_record) {const auto now=Clock::now();duration+=milliseconds(sample_start,now);sample_start=now;}
            };
            auto& cached_object=*state.active_objects[item.object];
            auto& cached=cached_object.faces[std::size_t(item.section-mesh.sections.data())];
            if(!cached_object.handle || !allocate_draw(cached)) {
                check(!scene_source,"GPU scene admission exceeded retained capacity");
                if(main_source)operations.push_back({&item,{},{},0});continue;
            }
            cached.seen=serial;
            IndirectState::FaceKey face_key;
            const bool unchanged=instance.render_identity && instance.content_revision &&
                cached.content_revision==cached_object.content_revision;
            if(!unchanged) {
                ++frame.metrics.indirect_content_checks;
                {
                    std::memcpy(face_key.values.data(),&face.color,sizeof(face.color));
                    std::memcpy(face_key.values.data()+4,&face.scale,sizeof(face.scale));
                    std::memcpy(face_key.values.data()+6,&face.offset,sizeof(face.offset));
                    face_key.values[8]=std::bit_cast<std::uint32_t>(face.rotation);
                    face_key.values[9]=std::bit_cast<std::uint32_t>(face.alpha_cutoff);
                    face_key.values[10]=unsigned(face.fullbright)|(unsigned(face.alpha_mask)<<1)|(unsigned(bool(face.terrain))<<2)|(unsigned(face.impostor)<<5);
                    if(face.terrain)face_key.values[10]|=terrain_set(face.terrain.get())<<8;
                    const auto& animation=face.animation;
                    face_key.values[11]=animation.mode|(unsigned(animation.size_x)<<8)|(unsigned(animation.size_y)<<16);
                    face_key.values[12]=std::bit_cast<std::uint32_t>(animation.start);face_key.values[13]=std::bit_cast<std::uint32_t>(animation.length);
                    face_key.values[14]=std::bit_cast<std::uint32_t>(animation.rate);face_key.values[15]=std::bit_cast<std::uint32_t>(animation.began);
                    if(face.surface)face_key.surface_revision=prepare_surface(face.surface).revision;
                    else {face_key.texture=face.texture;face_key.values[10]|=unsigned(texture_ready(face.texture))<<4;}
                }
            } else ++frame.metrics.indirect_content_reuses;
            const bool cached_material=cached.material_generation && (unchanged || cached.key==face_key) &&
                state.materials[cached.record.info.y].handle.generation==cached.material_generation;
            finish_record_sample(frame.metrics.indirect_cache_check_sample_ms);
            if(!cached_material) {
                if(sample_record)++frame.metrics.indirect_record_profile_misses;
                auto values=material_values(face);
                // Faces here read their maps' arrivals from texture_arrivals_ (scene.hlsl), so materials stay shared.
                values.rez={};
                state.release_material(cached);
                IndirectState::MaterialKey key{};std::memcpy(key.data(),&values,sizeof(values));
                const auto found=state.material_lookup.find(key);
                std::uint32_t material_index=0;
                if(found!=state.material_lookup.end())material_index=found->second;
                else {
                    const auto material_handle=state.material_values.create(values);
                    if(!material_handle) {
                        check(!scene_source,"GPU scene exceeded retained material capacity");
                        if(main_source)operations.push_back({&item,{},{},0});
                        finish_record_sample(frame.metrics.indirect_cache_resolve_sample_ms);continue;
                    }
                    material_index=material_handle.index;
                    if(state.materials.size()<=material_index)state.materials.resize(material_index+1);
                    auto& entry=state.materials[material_index];entry.key=key;entry.handle=material_handle;
                    state.material_lookup.emplace(key,material_index);
                }
                ++state.materials[material_index].references;
                cached.record={};cached.record.info.y=material_index;
                std::uint32_t maps[6]{};
                if(face.surface)for(unsigned i=0;i<6;++i) {
                    const auto& texture=face.surface->textures[i];
                    maps[i]=texture_descriptor(texture.handle,texture.sampling==material::SamplingClass::color);
                } else maps[0]=texture_descriptor(face.texture,false);
                cached.record.maps0={maps[0],maps[1],maps[2],maps[3]};cached.record.maps1={maps[4],maps[5],0,0};
                cached.record.face_tint=face.surface ? XMFLOAT4{1,1,1,1} : face.color;
                if(!unchanged)cached.key=face_key;
                cached.material_generation=state.materials[material_index].handle.generation;
                ++frame.metrics.indirect_record_cache_misses;
            } else {
                // Each frame slot owns its descriptors and references until its GPU fence completes.
                const std::array maps{cached.record.maps0.x,cached.record.maps0.y,cached.record.maps0.z,
                    cached.record.maps0.w,cached.record.maps1.x,cached.record.maps1.y};
                for(unsigned i=0;i<maps.size();++i)if(maps[i] && !texture_seen[maps[i]]) {
                    if(face.surface)texture_descriptor(face.surface->textures[i].handle,face.surface->textures[i].sampling==material::SamplingClass::color);
                    else texture_descriptor(face.texture,false);
                }
                ++frame.metrics.indirect_record_cache_hits;
            }
            cached.content_revision=cached_object.content_revision;
            finish_record_sample(frame.metrics.indirect_cache_resolve_sample_ms);
            auto record=cached.record;
            record.info.x=cached_object.handle.index;record.info.z=vertex_descriptor(instance.mesh);record.info.w=mesh.weights ? vertex_descriptor(instance.mesh,true) : 0;
            if(mesh.weights && main_source) ++frame.metrics.skin_draws;
            record.index_data={(mesh.index_page ? mesh.page_first_index : 0)+item.section->first_index,item.section->index_count,0,0};
            record.index_view=mesh.index_page ? mesh.index_page->view : mesh.index_view;
            if(scene_source) {
                const bool blend=is_blended(face);
                // Single-sided as scene.hlsl sees it (reject_face): a legacy or PBR surface not marked double-sided.
                const bool one_sided=blend && face.surface && !face.surface->double_sided && face.surface->model!=material::SurfaceModel::terrain &&
                    !face.terrain && !face.impostor;
                // Bits 16 to 20: what makes it blended (FaceMaterial::blend_class).
                record.index_data.z=1u|(unsigned(blend)<<1)|(item.shadow<<2)|(unsigned(one_sided)<<5)|(blend ? unsigned(face.blend_class)<<16 : 0u);
                cached_object.projector_casters_ready=false;
                record.index_data.w=unsigned(item.section-mesh.sections.data());
                const auto& center=mesh.section_centers[record.index_data.w];record.center={center.x,center.y,center.z,0};
            }
            state.draws.update(cached.handle,record);
            auto merged_count=item.section->index_count;
            finish_record_sample(frame.metrics.indirect_record_update_sample_ms);
            const auto record_index=cached.handle.index;
            item.record=record_index;
            const auto command_index=std::uint32_t(state.order.size());
            const auto pass_end=blended ? opaque.size()+transparent.size() : opaque.size();
            if(main_source && merge_faces_)while(source+1<pass_end) {
                const auto& next=blended ? transparent[source+1-opaque.size()] : opaque[source+1];
                if(next.object!=item.object || record.index_data.x+merged_count!=mesh.page_first_index+next.section->first_index ||
                   !same_face_material(*item.material,*next.material))break;
                merged_count+=next.section->index_count;++source;
                if(next.shadow!=UINT32_MAX)shadow_draws[next.shadow].record=record_index;
                if(draw_counts)++frame.metrics.merged_draws;
            }
            finish_record_sample(frame.metrics.indirect_merge_sample_ms);
            ++record_count;
            if(!scene_source && item.shadow!=UINT32_MAX)shadow_draws[item.shadow].record=record_index;
            if(!main_source) {
                retain_page(mesh.index_page);
                finish_record_sample(frame.metrics.indirect_batch_sample_ms);
                if(detailed && shadow_source_item)frame.metrics.shadow_submission_prepare_ms+=milliseconds(shadow_record_start,Clock::now());continue;
            }
            ++main_indirect_count;
            state.order.push_back({record_index,merged_count});
            // Only adjacent records share a batch: transparent depth order and fallback boundaries stay intact.
            retain_page(mesh.index_page); // Every address in the command stream must survive this frame's fence.
            if (!operations.empty() && !operations.back().fallback && (cross_page_indirect_ || operations.back().page==mesh.index_page.get()) &&
                operations.back().first+operations.back().count==command_index) {
                operations.back().multiple_pages|=operations.back().page!=mesh.index_page.get();++operations.back().count;
                main_cross_page|=operations.back().multiple_pages;
            } else operations.push_back({nullptr,mesh.index_page.get(),command_index,1});
            finish_record_sample(frame.metrics.indirect_batch_sample_ms);
        }
        finish_indirect_phase(frame.metrics.indirect_records_ms);
        // Only a place whose instance has no identity uses its own object (cached_used); the rest are empty.
        for(std::size_t i=0;i<state.cached_objects.size();++i)if(state.cached_used[i])
            if(auto& object=state.cached_objects[i];object.seen+3<serial && !object.faces.empty()) {
                state.release_object(object);std::vector<IndirectState::CachedDraw>{}.swap(object.faces);
            }
        frame.metrics.indirect_candidates=gpu_scene ? unsigned(frame.metrics.opaque_candidates+frame.metrics.transparent_candidates) : main_indirect_count;
        frame.metrics.indirect_retained_draws=state.draws.live();frame.metrics.indirect_retained_materials=state.material_values.live();
        finish_indirect_phase(frame.metrics.indirect_cleanup_ms);
        if (record_count || (gpu_scene && state.draws.live())) {
            const auto ensure=[&](nvrhi::BufferHandle& buffer,std::size_t& capacity,std::size_t required,std::size_t stride,bool uav,bool args) {
                if (buffer && capacity>=required) return false;
                capacity=std::max<std::size_t>(64,std::bit_ceil(required));
                check(capacity<=scene_table_limit_,"indirect table exceeds memory budget");
                buffer=device_->createBuffer(nvrhi::BufferDesc().setByteSize(capacity*stride).setStructStride(unsigned(stride))
                    .setCanHaveUAVs(uav).setIsDrawIndirectArgs(args).setDebugName("indirect table")
                    .enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
                check(bool(buffer),"indirect table allocation failed");
                return true;
            };
            const bool new_draws=ensure(slot.draws,slot.draw_capacity,state.draws.size(),sizeof(indirect::Draw),false,false);
            const bool new_objects=ensure(slot.objects,slot.object_capacity,state.objects.size(),sizeof(indirect::Object),false,false);
            const bool new_materials=ensure(slot.materials,slot.material_capacity,state.material_values.size(),sizeof(indirect::Material),false,false);
            const bool new_order=ensure(slot.order,slot.order_capacity,std::max<std::size_t>(1,state.order.size()),sizeof(indirect::Command),false,false);
            bool rebind=new_draws || new_objects || new_materials || new_order;
            if (new_order) {
                slot.uploaded_order.clear();
                // ExecuteIndirect validates offset + count * stride, including the fixed-page signature's 16-byte offset.
                slot.arguments=device_->createBuffer(nvrhi::BufferDesc().setByteSize(slot.order_capacity*sizeof(indirect::PageArguments)+offsetof(indirect::PageArguments,index_count))
                    .setCanHaveRawViews(true).setCanHaveUAVs(true).setIsDrawIndirectArgs(true)
                    .setDebugName("indirect arguments").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
                check(bool(slot.arguments),"indirect argument allocation failed");
            }
            if (!slot.visible) {
                slot.visible=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCanHaveRawViews(true).setCanHaveUAVs(true)
                    .setDebugName("indirect visible count").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
                slot.readback=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCpuAccess(nvrhi::CpuAccessMode::Read)
                    .setDebugName("indirect visible readback").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
                slot.frame=device_->createBuffer(nvrhi::BufferDesc().setByteSize(sizeof(indirect::Frame)).setIsConstantBuffer(true).setIsVolatile(true)
                    .setMaxVersions(8).setDebugName("indirect frame constants"));
                check(slot.visible && slot.readback && slot.frame,"indirect frame buffers unavailable"); rebind=true;
            }
            if (rebind || !slot.graphics_binding || !slot.cull_binding || slot.sampler!=(taa ? taa_sampler_generation_ : 0u)) {
                slot.sampler=taa ? taa_sampler_generation_ : 0u;
                auto bindings=nvrhi::BindingSetDesc()
                    .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,slot.draws)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,slot.objects))
                    .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,slot.materials)).addItem(nvrhi::BindingSetItem::ConstantBuffer(0,slot.frame))
                    .addItem(nvrhi::BindingSetItem::Sampler(0,taa ? texture_sampler_taa_ : texture_sampler_))
                    .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(3,texture_arrivals_));
                slot.graphics_binding=device_->createBindingSet(bindings,state.graphics_layout);
                bindings.addItem(nvrhi::BindingSetItem::PushConstants(1,sizeof(std::uint32_t)));
                slot.hud_binding=device_->createBindingSet(bindings,state.hud_layout);
                slot.cull_binding=device_->createBindingSet(nvrhi::BindingSetDesc()
                    .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0,slot.draws)).addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,slot.objects))
                    .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2,slot.order)).addItem(nvrhi::BindingSetItem::RawBuffer_UAV(0,slot.arguments))
                    .addItem(nvrhi::BindingSetItem::RawBuffer_UAV(1,slot.visible)).addItem(nvrhi::BindingSetItem::ConstantBuffer(0,slot.frame)),state.cull_layout);
                check(slot.graphics_binding && slot.hud_binding && slot.cull_binding,"indirect frame bindings unavailable");
            }
            finish_indirect_phase(frame.metrics.indirect_buffers_ms);
            if (!state.instance_indices || state.instance_indices->getDesc().byteSize<slot.draw_capacity*sizeof(std::uint32_t)) {
                state.instance_indices=device_->createBuffer(nvrhi::BufferDesc().setByteSize(slot.draw_capacity*sizeof(std::uint32_t)).setIsVertexBuffer(true)
                    .setDebugName("indirect draw record indices").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
                check(bool(state.instance_indices),"indirect record index allocation failed");
                std::vector<std::uint32_t> indices(slot.draw_capacity); std::iota(indices.begin(),indices.end(),0);
                write(state.instance_indices,indices.data(),indices.size()*sizeof(indices[0]));
                commands->setPermanentBufferState(state.instance_indices,nvrhi::ResourceStates::VertexBuffer);
                frame.metrics.indirect_table_upload_bytes+=indices.size()*sizeof(indices[0]);
            }
            const auto upload_table=[&](auto& table,nvrhi::IBuffer* buffer,bool replaced,double& duration,std::uint64_t& uploaded) {
                const auto started=stamp();
                // Skinned objects change every frame and lie scattered among ones that do not: some
                // 3,000 separate ranges a frame in a crowd, each a copy command, a state lookup and
                // a kept reference. Up to sixteen unchanged records between two changed ones go along.
                const auto bytes=table.upload(unsigned(&frame-frames_.data()),replaced,[&](const void* data,std::size_t count,std::size_t offset) {
                    write(buffer,data,count,offset);++frame.metrics.indirect_upload_ranges;
                },16);
                frame.metrics.indirect_table_upload_bytes+=bytes;
                if(detailed && bytes) {duration=milliseconds(started,Clock::now());uploaded=bytes;}
            };
            upload_table(state.draws,slot.draws,new_draws,frame.metrics.indirect_draw_upload_ms,frame.metrics.indirect_draw_upload_bytes);
            upload_table(state.objects,slot.objects,new_objects,frame.metrics.indirect_object_upload_ms,frame.metrics.indirect_object_upload_bytes);
            upload_table(state.material_values,slot.materials,new_materials,frame.metrics.indirect_material_upload_ms,frame.metrics.indirect_material_upload_bytes);
            // Arrivals fixed while the records above were made, before anything draws with them; neighbours in one copy.
            if(!texture_arrivals_changed_.empty()) {
                auto& changed=texture_arrivals_changed_;std::sort(changed.begin(),changed.end());
                for(std::size_t first=0;first<changed.size();) {
                    auto last=first;while(last+1<changed.size() && changed[last+1]<=changed[last]+1)++last;
                    write(texture_arrivals_,&texture_arrival_values_[changed[first]],(changed[last]-changed[first]+1)*sizeof(XMFLOAT2),changed[first]*sizeof(XMFLOAT2));
                    first=last+1;
                }
                changed.clear();
            }
            if(slot.uploaded_order.size()!=state.order.size() ||
               (!state.order.empty() && std::memcmp(slot.uploaded_order.data(),state.order.data(),state.order.size()*sizeof(indirect::Command)))) {
                const auto started=stamp();const auto bytes=state.order.size()*sizeof(indirect::Command);
                if(bytes)write(slot.order,state.order.data(),bytes);slot.uploaded_order=state.order;
                frame.metrics.indirect_table_upload_bytes+=bytes;
                if(detailed && bytes) {frame.metrics.indirect_order_upload_bytes=bytes;frame.metrics.indirect_order_upload_ms=milliseconds(started,Clock::now());}
            }
            const auto axes=camera_basis(camera);const auto &r=axes.right,&u=axes.up,&f=axes.forward;
            const float tany=std::tan(XMConvertToRadians(30.f)),tanx=tany*float(width_)/float(height_);
            pass_constants={{camera.position.x,camera.position.y,camera.position.z,0},{r.x,r.y,r.z,tanx},
                                      {u.x,u.y,u.z,tany},{f.x,f.y,f.z,bounded_draw_distance(camera.draw_distance)},{main_indirect_count,unsigned(main_cross_page),0,0}};
            XMStoreFloat4x4(&pass_constants.view_projection,relative_view_projection);
            // Set again: the assignment above clears it, and texture animations then stay on their first frame.
            pass_constants.clock={animation_time,0,0,0};
            const std::uint32_t zero=0;
            write(slot.frame,&pass_constants,sizeof(pass_constants)); write(slot.visible,&zero,sizeof(zero));
            frame.metrics.indirect_table_upload_bytes+=sizeof(pass_constants)+sizeof(zero);
            finish_indirect_phase(frame.metrics.indirect_upload_ms);
            if (detailed) frame.metrics.indirect_prepare_ms=milliseconds(indirect_prepare_start,Clock::now());
            if(main_indirect_count && !gpu_scene) {
            pass_start=stamp();begin_stage(visibility);
            commands->setComputeState(nvrhi::ComputeState().setPipeline(state.cull_pipeline).addBindingSet(slot.cull_binding));
            commands->dispatch((main_indirect_count+63)/64);
            end_stage(visibility,pass_start);
            }
            if (!gpu_scene && (metrics_file_.is_open() || detailed)) {commands->copyBuffer(slot.readback,0,slot.visible,0,sizeof(zero));slot.visible_pending=true;}
        } else {
            if(detailed)frame.metrics.indirect_prepare_ms=milliseconds(indirect_prepare_start,Clock::now());
            if(metrics_file_.is_open() || detailed)frame.metrics.indirect_visible_sampled=1;
        }
        if (diagnostics) {
            frame.metrics.indirect_table_logical_bytes=state.instance_indices ? state.instance_indices->getDesc().byteSize : 0;
            for (const auto& item:state.slots) {
                frame.metrics.indirect_table_logical_bytes+=item.draw_capacity*sizeof(indirect::Draw)+
                    item.order_capacity*(sizeof(indirect::Command)+sizeof(indirect::PageArguments))+
                    item.object_capacity*sizeof(indirect::Object)+item.material_capacity*sizeof(indirect::Material)+(item.arguments ? offsetof(indirect::PageArguments,index_count) : 0)+
                    (item.visible ? 8+sizeof(indirect::Frame) : 0);
            }
            frame.metrics.indirect_descriptor_capacity=unsigned(state.slots.size()*(2*resource_slot_ceiling+1+texture_descriptor_count));
            frame.metrics.indirect_descriptor_payload_bytes=std::uint64_t(frame.metrics.indirect_descriptor_capacity)*
                native_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
    }
    GpuVisibility::Slot* visibility_slot=nullptr;
    if(gpu_scene && indirect_slot && indirect_->draws.live() && (!frame.index_pages.empty() || !frame.visibility_index_buffers.empty())) {
        segment(4);
        const auto visibility_prepare_start=stamp();
        visibility_slot=&indirect_->visibility->prepare(commands,unsigned(&frame-frames_.data()),indirect_slot->draws,indirect_slot->objects,
            unsigned(indirect_->draws.size()),scratch.skin_centers,indirect_->view_masks);
        if(detailed)frame.metrics.visibility_prepare_ms=milliseconds(visibility_prepare_start,Clock::now());
        frame.metrics.visibility_sort_capacity=visibility_slot->capacity;
        frame.metrics.visibility_record_extent=visibility_slot->draw_count;
        frame.metrics.visibility_center_upload_bytes=scratch.skin_centers.size()*sizeof(XMFLOAT3);
        frame.metrics.indirect_table_upload_bytes+=frame.metrics.visibility_center_upload_bytes;
        frame.metrics.visibility_view_upload_bytes=visibility_slot->view_upload_bytes;
        frame.metrics.indirect_table_upload_bytes+=frame.metrics.visibility_view_upload_bytes;
        frame.upload_written+=(frame.metrics.visibility_center_upload_bytes+255)&~std::uint64_t(255);
        for(const auto& slot:indirect_->visibility->slots)frame.metrics.visibility_scratch_bytes+=
            std::uint64_t(slot.capacity)*(GpuVisibility::key_bytes+16+4*36)+slot.capacity/256*16+slot.center_capacity*sizeof(XMFLOAT3)+(slot.counts ? 64+GpuVisibility::view_count*64+16 : 0);
    }
    const auto build_visibility=[&](unsigned view_id) {
        if(!visibility_slot)return;
        const auto direction=planar ? planar_forward : probe_capture ? ReflectionProbes::direction(probe_capture->face) : XMFLOAT3{};
        const XMFLOAT2 blend_skip=view_id==0 ? XMFLOAT2{transparency_settings_.skip_classes,transparency_settings_.skip_range} : XMFLOAT2{};
        indirect_->visibility->build(commands,*visibility_slot,view_id,view,direction,merge_faces_,diagnostics,view_id==0 && blend_cull,view_id==0 && oit,blend_skip);
        frame.metrics.visibility_dispatches+=visibility_slot->dispatches;
    };
    const auto draw_visible=[&](nvrhi::GraphicsState graphics,unsigned kind,unsigned view_id=0) {
        if(!visibility_slot || !(visibility_kinds[view_id]&(1u<<kind)))return 0u;
        // Packed pages and original mesh IBVs both survive until this frame's fence completes.
        const auto& indices=frame.index_pages.empty() ? frame.visibility_index_buffers.front() : frame.index_pages.front()->buffer;
        graphics.setIndirectParams(visibility_slot->arguments).setIndirectCountBuffer(visibility_slot->counts)
            .setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(indices).setFormat(nvrhi::Format::R32_UINT));
        draw_indexed_pages(commands,indirect_->page_signature.Get(),graphics,kind*visibility_slot->capacity,visibility_slot->capacity,true,kind*4);return 1u;
    };
    if (timed) commands->beginTimerQuery(frame.timer);
    const auto shadow_submission_start=stamp();
    // The probe's map is drawn once per capture (share_probe_shadow); nothing is compared per face.
    const bool reuse_probe_shadow=share_probe_shadow;
    if(!reuse_probe_shadow && !planar)shadows_->probe_cached=false; // a planar reflection's frame leaves a capture's map standing
    frame.metrics.probe_shadow_reused=unsigned(reuse_probe_shadow);
    // The lists are the scratch state's (PreparationState): cleared here, their storage kept.
    auto& shadow_ranges=scratch.shadow_ranges;auto& shadow_operations=scratch.shadow_operations;
    auto& shadow_arguments=scratch.shadow_arguments;auto& shadow_page_arguments=scratch.shadow_page_arguments;
    for(auto& ranges:shadow_ranges)ranges.clear();for(auto& operations:shadow_operations)operations.clear();
    shadow_arguments.clear();shadow_page_arguments.clear();
    auto& shadow_slot=shadows_->slots[std::size_t(&frame-frames_.data())];
    // Projector tiles always take CPU-built lists: GPU visibility sorts the whole retained table
    // per view, which costs more than the few objects in a projector's frustum. In the GPU scene a
    // retained object's faces are not in shadow_draws. Each object keeps its caster faces as merged
    // ranges (CachedObject::projector_casters), so a tile takes an object's ranges as they are:
    // no face is visited and nothing is sorted while the object's records stand.
    const unsigned projector_bits=((1u<<projector_list.size())-1)&~projector_invalid;
    // Hair depth tiles gather as projector tiles do, after them; one whose casters could not all be prepared is not drawn.
    const unsigned hair_tiles=hair_drawn&~(projector_invalid>>projector_shadows::max_slots);
    const unsigned tile_bits=projector_bits|hair_tiles<<projector_shadows::max_slots;
    auto& projector_ranges=scratch.projector_ranges;
    for(auto& pass:projector_ranges)for(auto& tile:pass)for(auto& ranges:tile)ranges.clear();
    // The pass over the instances runs on the pool: with a crowd some 20,000 casters reach a tile, each
    // one a kept object, its mesh and its ranges to fetch, and it took 8 to 13 ms on one thread. A
    // range of instances writes its own lists and counts; they are joined in order afterwards.
    struct ProjectorPass {
        std::uint64_t casters=0,draws=0,triangles=0,masked=0,skinned=0;
        std::vector<std::shared_ptr<IndexPage>> pages;
        std::vector<std::remove_reference_t<decltype(shadow_draws)>::value_type> fallbacks;
        // Diagnostic (set_instance_pass_once off): triangles by how many of its tile's texels a caster's bounds
        // are across (under 1, 2, 4, 8, 16, more), skinned and not, and casters and triangles by tile.
        std::array<std::array<std::uint64_t,6>,2> by_size{};
        std::array<std::uint64_t,projector_shadows::max_slots> tile_triangles{},tile_casters{};
    };
    static_assert(PreparationState::max_workers<=8);
    std::array<ProjectorPass,PreparationState::max_workers> projector_passes;
    unsigned projector_pass_count=0;
    if(tile_bits) {
        projector_pass_count=pooled(PreparationState::site_projectors,instances.size(),[&](std::size_t first_instance,std::size_t last_instance,unsigned pass_index) {
        auto& pass=projector_passes[pass_index];auto& pass_ranges=projector_ranges[pass_index];
        const IndexPage* retained_page=nullptr;
        for(std::size_t i=first_instance;i<last_instance;++i) {
            const auto& object=prepared[i];const unsigned mask=(object.shadow_mask>>shadows::map_count)&tile_bits;
            if(!mask)continue;
            const unsigned tiles=unsigned(std::popcount(mask&projector_bits)); // what the projectors' counts take
            pass.casters+=tiles;
            if(!gpu_scene || !object.valid || !indirect_->active_objects[i])continue;
            auto& cached=*indirect_->active_objects[i];const auto& instance=instances[i];const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
            if(!mesh.index_page || !indirect_slot) {
                // No packed index page: these faces are drawn one by one, as the sun's fallbacks are.
                for(std::size_t section=0;section<cached.faces.size() && section<mesh.sections.size();++section) {
                    const auto& face=cached.faces[section];
                    if(!face.handle || !indirect_->draws.valid(face.handle))continue;
                    const unsigned kind=(indirect_->draws.value(face.handle).index_data.z>>2)&7;
                    if(!kind)continue;
                    const Draw draw{&instance,&mesh,&mesh.sections[section],section<instance.faces.size() ? &instance.faces[section] : &default_material,0,
                        object.constants.normal[0].extra,object.constants.normal[2].extra,std::uint32_t(i)};
                    pass.fallbacks.push_back({draw,kind-1,mask<<shadows::map_count,UINT32_MAX});
                }
                continue;
            }
            if(!cached.projector_casters_ready) {
                auto& ranges=cached.projector_casters;ranges.clear();
                for(std::size_t section=0;section<cached.faces.size() && section<mesh.sections.size();++section) {
                    const auto& face=cached.faces[section];
                    if(!face.handle || !indirect_->draws.valid(face.handle) || !mesh.sections[section].index_count)continue;
                    const unsigned kind=(indirect_->draws.value(face.handle).index_data.z>>2)&7;
                    if(kind)ranges.push_back({mesh.sections[section].first_index,mesh.sections[section].index_count,face.handle.index,kind-1});
                }
                std::stable_sort(ranges.begin(),ranges.end(),[](const auto& a,const auto& b) {return a.kind!=b.kind ? a.kind<b.kind : a.first<b.first;});
                std::size_t merged=0;
                for(const auto range:ranges) {
                    // Opaque casters need nothing of their face but its object, so one record serves a run.
                    if(merged && range.kind<2 && ranges[merged-1].kind==range.kind && ranges[merged-1].first+ranges[merged-1].count==range.first)
                        ranges[merged-1].count+=range.count;
                    else ranges[merged++]=range;
                }
                ranges.resize(merged);
                cached.projector_caster_triangles=cached.projector_caster_masked=0;
                for(const auto& range:ranges) {cached.projector_caster_triangles+=range.count/3;cached.projector_caster_masked+=range.kind>=2;}
                cached.projector_casters_ready=true;
            }
            const auto& ranges=cached.projector_casters;
            if(ranges.empty())continue;
            if(mesh.index_page.get()!=retained_page) {pass.pages.push_back(mesh.index_page);retained_page=mesh.index_page.get();}
            const unsigned draws=unsigned(ranges.size())*tiles;
            pass.draws+=draws;pass.triangles+=std::uint64_t(cached.projector_caster_triangles)*tiles;
            pass.masked+=cached.projector_caster_masked*tiles;if(mesh.weights)pass.skinned+=draws;
            if(!instance_pass_once_)for(unsigned bits=mask&projector_bits;bits;bits&=bits-1) {
                const auto k=unsigned(std::countr_zero(bits));const auto& shadow=projector_list[k];
                const float depth=XMVectorGetW(XMVector3Transform(XMLoadFloat4(&object.sphere),XMLoadFloat4x4(&shadow.view_projection)));
                const float texels=object.sphere.w*float(shadow.tile.size)/(std::max(depth,shadow.near_distance)*shadow.tangent);
                const unsigned bucket=texels<1 ? 0 : texels<2 ? 1 : texels<4 ? 2 : texels<8 ? 3 : texels<16 ? 4 : 5;
                pass.by_size[mesh.weights ? 0 : 1][bucket]+=cached.projector_caster_triangles;
                pass.tile_triangles[k]+=cached.projector_caster_triangles;++pass.tile_casters[k];
            }
            for(unsigned bits=mask;bits;bits&=bits-1) {
                auto& tile=pass_ranges[std::countr_zero(bits)];
                for(const auto& range:ranges)tile[range.kind].push_back({mesh.index_page.get(),mesh.page_first_index+range.first,range.count,range.record});
            }
        }
        });
        for(unsigned p=0;p<projector_pass_count;++p) {
            auto& pass=projector_passes[p];
            frame.metrics.projector_shadow_casters+=pass.casters;frame.metrics.projector_shadow_draws+=pass.draws;
            frame.metrics.projector_shadow_triangles+=pass.triangles;frame.metrics.projector_shadow_masked+=pass.masked;
            frame.metrics.projector_shadow_skinned+=pass.skinned;
            for(const auto& page:pass.pages)retain_page(page);
            shadow_draws.insert(shadow_draws.end(),pass.fallbacks.begin(),pass.fallbacks.end());
        }
        if(!instance_pass_once_) {
            static std::array<std::array<std::uint64_t,6>,2> by_size{};
            static std::array<std::uint64_t,projector_shadows::max_slots> tile_triangles{},tile_casters{};
            static unsigned frames=0;
            for(unsigned p=0;p<projector_pass_count;++p) {
                const auto& pass=projector_passes[p];
                for(unsigned s=0;s<2;++s)for(unsigned b=0;b<6;++b)by_size[s][b]+=pass.by_size[s][b];
                for(unsigned k=0;k<projector_shadows::max_slots;++k) {tile_triangles[k]+=pass.tile_triangles[k];tile_casters[k]+=pass.tile_casters[k];}
            }
            if(++frames==600) {
                std::cerr << "projector tiles (size, casters, thousand triangles a frame):";
                for(unsigned k=0;k<projector_list.size();++k)std::cerr << "  " << projector_list[k].tile.size << ' ' << tile_casters[k]/frames << ' ' << tile_triangles[k]/frames/1000;
                std::cerr << std::endl;
                for(unsigned s=0;s<2;++s) {
                    std::cerr << "projector casters, " << (s ? "rigid" : "skinned") << ": thousand triangles a frame by texels across (<1, <2, <4, <8, <16, more):";
                    for(unsigned b=0;b<6;++b)std::cerr << ' ' << by_size[s][b]/frames/1000;
                    std::cerr << std::endl;
                }
                by_size={};tile_triangles={};tile_casters={};frames=0;
            }
        }
    }
    // Projector views gather their faces in one pass over the casters; the sun's gather their own.
    if(tile_bits)for(unsigned i=0;i<shadow_draws.size();++i)
        for(unsigned bits=(shadow_draws[i].mask>>shadows::map_count)&tile_bits;bits;bits&=bits-1) {
            const auto& draw=shadow_draws[i].draw;
            shadow_ranges[shadows::map_count+std::countr_zero(bits)].push_back({i,draw.section->first_index,draw.section->index_count});
        }
    const auto build_shadow_ranges=[&](unsigned c) {
        const bool sun=c<shadows::map_count;
        auto& ranges=shadow_ranges[c];
        if(sun)for(unsigned i=0;i<shadow_draws.size();++i)if(shadow_draws[i].mask&(1u<<c)) {
            const auto& draw=shadow_draws[i].draw;ranges.push_back({i,draw.section->first_index,draw.section->index_count});
        }
        std::sort(ranges.begin(),ranges.end(),[&](const auto& a,const auto& b) {
            const auto& x=shadow_draws[a.draw];const auto& y=shadow_draws[b.draw];
            if(x.kind!=y.kind)return x.kind<y.kind;
            if(x.draw.mesh->index_page!=y.draw.mesh->index_page)return std::less<IndexPage*>{}(x.draw.mesh->index_page.get(),y.draw.mesh->index_page.get());
            if(x.draw.object!=y.draw.object)return x.draw.object<y.draw.object;
            return a.first<b.first;
        });
        std::size_t merged=0;
        for(const auto range:ranges) {
            if(merged) {
                auto& previous=ranges[merged-1];const auto& a=shadow_draws[previous.draw];const auto& b=shadow_draws[range.draw];
                if(a.kind<2 && a.kind==b.kind && a.draw.object==b.draw.object && previous.first+previous.count==range.first &&
                   (a.record==UINT32_MAX)==(b.record==UINT32_MAX)) {previous.count+=range.count;continue;}
            }
            ranges[merged++]=range;
        }
        ranges.resize(merged);
        auto& operations=shadow_operations[c];
        for(unsigned i=0;i<ranges.size();++i) {
            const auto& range=ranges[i];const auto& item=shadow_draws[range.draw];const auto& mesh=*item.draw.mesh;
            if(sun) {
                ++frame.metrics.shadow_draws[c];frame.metrics.shadow_triangles[c]+=range.count/3;
                frame.metrics.shadow_masked[c]+=item.kind>=2;frame.metrics.shadow_skinned[c]+=bool(mesh.weights);
            } else if(c<shadows::map_count+projector_shadows::max_slots) {
                ++frame.metrics.projector_shadow_draws;frame.metrics.projector_shadow_triangles+=range.count/3;
                frame.metrics.projector_shadow_masked+=item.kind>=2;frame.metrics.projector_shadow_skinned+=bool(mesh.weights);
            }
            if(!indirect_slot || item.record==UINT32_MAX) {
                operations.push_back({i,0,0,nullptr,item.kind});(sun ? frame.metrics.shadow_fallbacks[c] : frame.metrics.projector_shadow_fallbacks)+=bool(indirect_);continue;
            }
            const auto first=unsigned(cross_page_indirect_ ? shadow_page_arguments.size() : shadow_arguments.size());
            if(cross_page_indirect_)shadow_page_arguments.push_back({mesh.index_page->view,range.count,1,mesh.page_first_index+range.first,0,item.record});
            else shadow_arguments.push_back(nvrhi::DrawIndexedIndirectArguments().setIndexCount(range.count).setInstanceCount(1)
                .setStartIndexLocation(mesh.page_first_index+range.first).setStartInstanceLocation(item.record));
            if(!operations.empty() && operations.back().page && (cross_page_indirect_ || operations.back().page==mesh.index_page.get()) && operations.back().kind==item.kind &&
               operations.back().first+operations.back().count==first) {
                operations.back().multiple_pages|=operations.back().page!=mesh.index_page.get();++operations.back().count;
            } else operations.push_back({i,first,1,mesh.index_page.get(),item.kind});
            retain_page(mesh.index_page);
        }
    };
    for(unsigned c=0;c<shadows::map_count;++c)if(!gpu_scene && cascades[c].valid && !(c==shadows::probe_map && reuse_probe_shadow))build_shadow_ranges(c);
    for(unsigned k=0;k<projector_shadows::max_slots+hair_depth::max_tiles;++k)if(tile_bits&(1u<<k)) {
        build_shadow_ranges(shadows::map_count+k);
        auto& operations=shadow_operations[shadows::map_count+k];
        for(unsigned kind=0;kind<4;++kind) {
            auto& ranges=scratch.projector_merged;ranges.clear();
            for(unsigned p=0;p<projector_pass_count;++p) {const auto& part=projector_ranges[p][k][kind];ranges.insert(ranges.end(),part.begin(),part.end());}
            // Objects arrive in list order. A submission may cross index pages unless pages are bound per batch.
            if(!cross_page_indirect_)std::stable_sort(ranges.begin(),ranges.end(),[](const auto& a,const auto& b) {return std::less<IndexPage*>{}(a.page,b.page);});
            for(const auto& range:ranges) {
                const auto first=unsigned(cross_page_indirect_ ? shadow_page_arguments.size() : shadow_arguments.size());
                if(cross_page_indirect_)shadow_page_arguments.push_back({range.page->view,range.count,1,range.first,0,range.record});
                else shadow_arguments.push_back(nvrhi::DrawIndexedIndirectArguments().setIndexCount(range.count).setInstanceCount(1)
                    .setStartIndexLocation(range.first).setStartInstanceLocation(range.record));
                if(!operations.empty() && operations.back().page && (cross_page_indirect_ || operations.back().page==range.page) && operations.back().kind==kind &&
                   operations.back().first+operations.back().count==first) {
                    operations.back().multiple_pages|=operations.back().page!=range.page;++operations.back().count;
                } else operations.push_back({0,first,1,range.page,kind});
            }
        }
    }
    if(!shadow_arguments.empty() || !shadow_page_arguments.empty()) {
        const auto bytes=cross_page_indirect_ ? shadow_page_arguments.size()*sizeof(shadow_page_arguments[0]) : shadow_arguments.size()*sizeof(shadow_arguments[0]);
        const auto required=bytes+(cross_page_indirect_ ? offsetof(indirect::PageArguments,index_count) : 0);
        if(!shadow_slot.arguments || shadow_slot.capacity<required) {
            shadow_slot.capacity=std::bit_ceil(required);
            shadow_slot.arguments=device_->createBuffer(nvrhi::BufferDesc().setByteSize(shadow_slot.capacity).setIsDrawIndirectArgs(true)
                .setDebugName("shadow indirect arguments").enableAutomaticStateTracking(nvrhi::ResourceStates::Common));
            check(bool(shadow_slot.arguments),"Shadow arguments unavailable");
        }
        write(shadow_slot.arguments,cross_page_indirect_ ? static_cast<const void*>(shadow_page_arguments.data()) : shadow_arguments.data(),bytes);
        frame.metrics.shadow_upload_bytes+=bytes;
    }
    for(const auto& slot:shadows_->slots)frame.metrics.shadow_argument_bytes+=slot.capacity;
    if(detailed)frame.metrics.shadow_submission_prepare_ms+=milliseconds(shadow_submission_start,Clock::now());
    segment(5);
    // Casters are drawn relative to the camera, as receivers are looked up (shadows::constants).
    const auto set_caster_view=[&](const XMFLOAT4X4& view_projection) {
        const struct {XMFLOAT4X4 clip;XMFLOAT4 origin;} caster_view{eye_relative_clip(view_projection,camera.position),
            {camera.position.x,camera.position.y,camera.position.z,0}};
        write(shadows_->view,&caster_view,sizeof(caster_view));
        frame.metrics.shadow_upload_bytes+=sizeof(caster_view);
        return caster_view.clip;
    };
    // The CPU-built lists of shadow view `c` into `target` within `viewport`; returns submissions. With `density`, a hair
    // depth tile's second pass (HairDepthState).
    const auto draw_shadow_operations=[&](unsigned c,nvrhi::IFramebuffer* target,const nvrhi::Viewport& viewport,const XMFLOAT4X4& clip,bool density=false) {
        unsigned batches=0;
        for(const auto& op:shadow_operations[c]) {
            auto state=nvrhi::GraphicsState().setFramebuffer(target).setViewport(nvrhi::ViewportState().addViewportAndScissorRect(viewport));
            if(op.page) {
                auto& slot=*indirect_slot;
                state.setPipeline(density ? hair_maps.indirect[op.kind] : shadows_->indirect[op.kind]).addBindingSet(slot.graphics_binding).addBindingSet(slot.vertices)
                    .addBindingSet(slot.textures).addBindingSet(skin_binding(no_texture)).addBindingSet(frame.terrain_binding).addBindingSet(shadows_->view_binding)
                    .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(indirect_->instance_indices).setSlot(0))
                    .setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(op.page->buffer).setFormat(nvrhi::Format::R32_UINT))
                    .setIndirectParams(shadow_slot.arguments);
                if(density)state.addBindingSet(hair_maps.caster_binding);
                if(cross_page_indirect_)draw_indexed_pages(commands,op.multiple_pages ? indirect_->page_signature.Get() : indirect_->fixed_page_signature.Get(),
                                                          state,op.first,op.count,op.multiple_pages);
                else {commands->setGraphicsState(state);commands->drawIndexedIndirect(op.first*sizeof(nvrhi::DrawIndexedIndirectArguments),op.count);}
                ++batches;
            } else {
                const auto& range=shadow_ranges[c][op.range];const auto& item=shadow_draws[range.draw];const auto& draw=item.draw;
                const auto& mesh=*draw.mesh;const auto& object=prepared[draw.object];const auto& material=drawn_material(*draw.instance,*draw.material);
                // Opaque draws bind a shared harmless material but never upload or sample one.
                state.setPipeline(density ? hair_maps.direct[op.kind] : shadows_->direct[op.kind]).addBindingSet(material_binding(op.kind>=2 ? material : default_material))
                    .addBindingSet(skin_binding(mesh.weights ? draw.instance->mesh : no_texture)).addBindingSet(taa ? material_sampler_binding_taa_ : material_sampler_binding_).addBindingSet(frame.terrain_binding)
                    .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh.vertices).setSlot(0))
                    .setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(mesh.indices).setFormat(nvrhi::Format::R32_UINT));
                if(density)state.addBindingSet(hair_maps.caster_binding);
                if(op.kind>=2) {
                    auto value=material_values(material);value.world=object.world;value.animation_mode.w=std::bit_cast<std::uint32_t>(animation_time);
                    value.object_scale={draw.instance->scale.x,draw.instance->scale.z,draw.instance->scale.y,0};
                    write(material_buffer_,&value,sizeof(value));frame.metrics.shadow_upload_bytes+=sizeof(value);
                }
                auto constants=object.constants;
                XMStoreFloat4x4(&constants.wvp,eye_relative(object.world,camera.position)*XMLoadFloat4x4(&clip));
                constants.tint=material.surface ? XMFLOAT4{1,1,1,1} : material.color;
                commands->setGraphicsState(state);commands->setPushConstants(&constants,sizeof(constants));
                commands->drawIndexed(nvrhi::DrawArguments().setVertexCount(range.count).setStartIndexLocation(range.first));
            }
        }
        return batches;
    };
    const nvrhi::Viewport sun_viewport{float(shadows::resolution),float(shadows::resolution)};
    if(shadow_constants.flags.x || projector_bits || hair_tiles) {
        const MaterialConstants empty_shadow_material{};
        write(material_buffer_,&empty_shadow_material,sizeof(empty_shadow_material));
        frame.metrics.shadow_upload_bytes+=sizeof(empty_shadow_material);
    }
    if(shadow_constants.flags.x) {
        pass_start=stamp();begin_stage(shadow_depth);
        for(unsigned c=0;c<shadows::map_count;++c)if(c!=shadows::ring_map && cascades[c].valid && !(c==shadows::probe_map && reuse_probe_shadow)) {
            ++frame.metrics.shadow_maps;
            if(c==shadows::probe_map) {
                shadows_->probe_cached=true;shadows_->probe_cascade=cascades[c];
                shadows_->probe_id=probe_capture->probe.id;shadows_->probe_lifetime=probe_capture->probe.lifetime;
                shadows_->probe_slot=probe_capture->slot;shadows_->probe_epoch=lighting->epoch;shadows_->probe_sun=sun;
            }
            commands->clearDepthStencilTexture(shadows_->depth,{0,1,c,1},true,1.f,false,0);
            const auto clip=set_caster_view(cascades[c].view_projection);
            if(visibility_slot) {
                const auto visibility_start=stamp();const auto visibility_stage=c==shadows::detail_map ? visibility_shadow_detail : c==shadows::probe_map ? visibility_probe_shadow : c ? visibility_shadow1 : visibility_shadow0;
                begin_stage(visibility_stage);build_visibility(shadows::visibility_view(c));end_stage(visibility_stage,visibility_start);
                for(unsigned kind=0;kind<4;++kind) {
                    auto graphics=nvrhi::GraphicsState().setFramebuffer(shadows_->targets[c])
                        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(sun_viewport))
                        .setPipeline(shadows_->indirect[kind]).addBindingSet(indirect_slot->graphics_binding).addBindingSet(indirect_slot->vertices)
                        .addBindingSet(indirect_slot->textures).addBindingSet(skin_binding(no_texture)).addBindingSet(frame.terrain_binding).addBindingSet(shadows_->view_binding)
                        .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(indirect_->instance_indices).setSlot(0));
                    frame.metrics.shadow_batches[c]+=draw_visible(graphics,kind,shadows::visibility_view(c));
                }
            }
            frame.metrics.shadow_batches[c]+=draw_shadow_operations(c,shadows_->targets[c],sun_viewport,clip);
        }
        end_stage(shadow_depth,pass_start);
    }
    // A part of a cached ring (ShadowState::Ring) into the spare layer, cleared before the first part. After the
    // last, the drawing is the one in use from the next frame on, and the layer of the one before it is spare.
    if(shadow_state.drawing>=0 && cascades[shadows::ring_map].valid) {
        pass_start=stamp();begin_stage(shadow_rings);
        auto& ring=shadow_state.rings[shadow_state.drawing];const unsigned layer=shadow_state.drawing_layer;
        if(!shadow_state.part)commands->clearDepthStencilTexture(shadows_->depth,{0,1,layer,1},true,1.f,false,0);
        const auto clip=set_caster_view(cascades[shadows::ring_map].view_projection);
        if(visibility_slot) {
            const auto visibility_start=stamp();
            begin_stage(visibility_shadow_ring);build_visibility(shadows::visibility_view(shadows::ring_map));end_stage(visibility_shadow_ring,visibility_start);
            for(unsigned kind=0;kind<4;++kind) {
                auto graphics=nvrhi::GraphicsState().setFramebuffer(shadows_->targets[layer])
                    .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(sun_viewport))
                    .setPipeline(shadows_->indirect[kind]).addBindingSet(indirect_slot->graphics_binding).addBindingSet(indirect_slot->vertices)
                    .addBindingSet(indirect_slot->textures).addBindingSet(skin_binding(no_texture)).addBindingSet(frame.terrain_binding).addBindingSet(shadows_->view_binding)
                    .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(indirect_->instance_indices).setSlot(0));
                frame.metrics.shadow_batches[shadows::ring_map]+=draw_visible(graphics,kind,shadows::visibility_view(shadows::ring_map));
            }
        }
        frame.metrics.shadow_batches[shadows::ring_map]+=draw_shadow_operations(shadows::ring_map,shadows_->targets[layer],sun_viewport,clip);
        end_stage(shadow_rings,pass_start);
        frame.metrics.shadow_ring_drawn=unsigned(shadow_state.drawing)+1;frame.metrics.shadow_ring_part=shadow_state.part+1;
        frame.metrics.shadow_ring_parts=shadow_state.parts;frame.metrics.shadow_ring_whole=unsigned(shadow_state.whole);
        if(++shadow_state.part>=shadow_state.parts) {
            if(ring.layer>=0)shadow_state.free_layers.push_back(unsigned(ring.layer));
            ring.layer=int(layer);ring.front=ring.next;ring.front_eye=ring.next_eye;ring.front_sun=ring.next_sun;ring.front_key=ring.next_key;
            shadow_state.drawing=-1;frame.metrics.shadow_ring_finished=1;
        }
    }
    // Projector tiles into the atlas, and what receivers need to find them.
    ProjectorShadowConstants projector_constants{};
    projector_constants.flags={0,projector.size.width,projector.size.height,0};
    projector_constants.origin={camera.position.x,camera.position.y,camera.position.z,shadow_settings_.projector_soft ? shadow_settings_.projector_size : 0.f};
    // The projectors the contact pass marches toward this frame, in its view space: the camera's, with z into the screen.
    ContactShadows::Projectors contact_projectors{};std::array<SceneId,projector_shadows::max_slots> contact_projector_ids{};unsigned contact_projector_count=0;
    auto contact_rotation=camera_view(camera);contact_rotation.r[3]=XMVectorSet(0,0,0,1);
    const auto contact_from_view=XMMatrixScaling(1,1,-1)*XMMatrixTranspose(contact_rotation);
    if(projector_bits) {
        pass_start=stamp();begin_stage(projector_shadow_depth);
        commands->clearDepthStencilTexture(projector.atlas,nvrhi::AllSubresources,true,1.f,false,0);
        const float width=float(projector.size.width),height=float(projector.size.height);
        for(unsigned k=0;k<projector_list.size();++k)if(projector_bits&(1u<<k)) {
            const auto& shadow=projector_list[k];const auto& tile=shadow.tile;
            const auto clip=set_caster_view(shadow.view_projection);
            const nvrhi::Viewport viewport{float(tile.x),float(tile.x+tile.size),float(tile.y),float(tile.y+tile.size),0.f,1.f};
            frame.metrics.projector_shadow_batches+=draw_shadow_operations(shadows::map_count+k,projector.target,viewport,clip);
            auto& slot=projector_constants.slots[k];
            slot.clip=eye_relative_clip(shadow.view_projection,camera.position);
            slot.tile={tile.x/width,tile.y/height,(tile.x+tile.size)/width,(tile.y+tile.size)/height};
            const float aspect=selected.lights[shadow.light].projector ? selected.lights[shadow.light].projector->aspect : 1.f;
            slot.depth={shadow.near_distance,shadow.far_distance,2*shadow.tangent*std::max(1.f,aspect)/float(tile.size),shadow.fade};
            auto& lights=projector_constants.lights[shadow.light/4];
            (shadow.light%4==0 ? lights.x : shadow.light%4==1 ? lights.y : shadow.light%4==2 ? lights.z : lights.w)=k+1;
            ++projector_constants.flags.x;
            // Its contact shadows: the last frame's to read, wherever that frame kept them, and this frame's to find.
            if(contact_readable && shadow_settings_.projector_contact)for(unsigned j=0;j<contact->projector_count;++j)
                if(contact->projector_ids[j]==shadow.id)projector_constants.flags.w|=(j+1)<<(4*k);
            if(contact && shadow_settings_.projector_contact && selected.lights[shadow.light].projector) {
                const auto& origin=selected.lights[shadow.light].projector->origin;auto& p=contact_projectors[contact_projector_count];
                XMFLOAT3 from;XMStoreFloat3(&from,XMVector3TransformNormal(XMVectorSet(origin.x-camera.position.x,origin.y-camera.position.y,origin.z-camera.position.z,0),contact_rotation));
                XMStoreFloat4x4(&p.clip,contact_from_view*XMLoadFloat4x4(&slot.clip));
                p.light={from.x,from.y,-from.z,shadow.near_distance};p.limit={shadow.far_distance,0,0,0};
                contact_projector_ids[contact_projector_count++]=shadow.id;
            }
        }
        end_stage(projector_shadow_depth,pass_start);
    }
    frame.metrics.projector_shadow_capacity_failures+=std::popcount(projector_invalid&((1u<<projector_list.size())-1));
    {
        const auto& counts=projector.selector.counts();auto& m=frame.metrics;
        m.projector_shadow_count=projector_constants.flags.x;m.projector_shadow_candidates=counts.candidates;m.projector_shadow_changes=counts.changes;
        m.projector_shadow_shrunk=counts.shrunk;m.projector_shadow_dropped=counts.dropped;m.projector_shadow_atlas_bytes=projector.allocation_bytes;
        for(const auto& shadow:projector_list)m.projector_shadow_texels+=shadow.tile.size*shadow.tile.size/1024;
    }
    // Hair depth tiles: in each, the nearest surface its light meets, then how opaque what lies behind that is.
    if(hair_tiles) {
        pass_start=stamp();begin_stage(hair_depth_maps);
        if(!hair_maps.full)make_hair_depth_atlas(true);
        commands->clearDepthStencilTexture(hair_maps.depth,nvrhi::AllSubresources,true,1.f,false,0);
        commands->clearTextureFloat(hair_maps.density,nvrhi::AllSubresources,nvrhi::Color(0.f));
        const auto& tiles=hair_maps.planner.tiles();
        for(unsigned t=0;t<hair_depth::max_tiles;++t)if(hair_tiles&(1u<<t)) {
            const auto& tile=tiles[t];const auto corner=hair_depth::tile_corner(t);const auto view=hair_shift+t;
            const nvrhi::Viewport viewport{float(corner.x),float(corner.x+hair_depth::tile_size),float(corner.y),float(corner.y+hair_depth::tile_size),0.f,1.f};
            const auto clip=set_caster_view(tile.view_projection);
            draw_shadow_operations(view,hair_maps.depth_target,viewport,clip);
            const XMFLOAT4 caster{tile.near_distance,tile.far_distance,tile.orthographic ? 1.f : 0.f,0};
            write(hair_maps.caster,&caster,sizeof(caster));
            draw_shadow_operations(view,hair_maps.density_target,viewport,clip,true);
        }
        end_stage(hair_depth_maps,pass_start);
    }
    {
        hair_depth::Constants hair_constants;
        hair_maps.planner.constants(hair_constants,camera.position,std::clamp(3/hair_settings.depth,.25f,4.f),hair_settings.softness,hair_settings.opacity,hair_tiles);
        write(hair_maps.constants,&hair_constants,sizeof(hair_constants));
        frame.metrics.shadow_upload_bytes+=sizeof(hair_constants);
    }
    write(projector.constants,&projector_constants,sizeof(projector_constants));
    frame.metrics.shadow_upload_bytes+=sizeof(projector_constants);
    write(shadows_->constants,&shadow_constants,sizeof(shadow_constants));
    frame.metrics.shadow_upload_bytes+=sizeof(shadow_constants);
    if(lighting && lighting->environment.atmosphere.enabled && lighting->environment.atmosphere.physical) {
        // The physical sky's tables, before probe captures, impostor captures and the main view show the sky.
        pass_start=stamp();begin_stage(prism::physical_sky);
        auto& sky=*physical_sky_;const auto& p=lighting->environment.atmosphere.physical_values;
        PhysicalSky::Constants constants{light_constants.physical_rayleigh,{lighting::physical_mie_albedo,p.ozone,0,0},
            light_constants.physical_sun,light_constants.physical_moon,light_constants.physical_sun_source,light_constants.physical_moon_source,
            light_constants.sun_direction,light_constants.atmosphere_flags,light_constants.atmosphere_light,light_constants.atmosphere_sunlit,
            light_constants.atmosphere_blue_density,light_constants.atmosphere_blue_horizon,light_constants.atmosphere_haze,
            light_constants.atmosphere_glow,light_constants.atmosphere_ambient,
            {p.highlight_start,p.highlight_strength,p.highlight_whitening,p.glow_strength},{p.sun_core,p.sun_core_g,p.colour_match,0}};
        write(sky.constants,&constants,sizeof(constants));
        const auto run=[&](unsigned i,unsigned x,unsigned y) {
            commands->setComputeState(nvrhi::ComputeState().setPipeline(sky.pipelines[i]).addBindingSet(sky.bindings[i]));commands->dispatch(x,y);
        };
        // Transmittance and multiple scattering depend only on the atmosphere, not on the sun, moon or camera.
        const std::array<XMFLOAT4,2> atmosphere{constants.rayleigh,constants.mie};
        if(!sky.built || std::memcmp(sky.built->data(),atmosphere.data(),sizeof(atmosphere))!=0) {
            run(0,(PhysicalSky::transmittance_width+7)/8,(PhysicalSky::transmittance_height+7)/8);
            run(1,PhysicalSky::scattering_size,PhysicalSky::scattering_size);
            sky.built=atmosphere;
        }
        run(2,(PhysicalSky::view_width+7)/8,(PhysicalSky::view_height+7)/8);
        if(!sky.bindings[3]) {
            using Set=nvrhi::BindingSetItem;
            sky.bindings[3]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::ConstantBuffer(0,sky.constants)).addItem(Set::Texture_SRV(2,sky.view))
                .addItem(Set::Sampler(0,sky.sampler)).addItem(Set::StructuredBuffer_UAV(3,sky.summary)).addItem(Set::StructuredBuffer_SRV(4,exposure_value_)),sky.summary_layout);
            check(bool(sky.bindings[3]),"Physical sky summary binding unavailable");
        }
        run(3,1,1);
        // The haze table: what the haze toward surfaces takes from the tables above at the summary's gains, for every
        // direction (physical_sky.hlsl, haze), so that a lit pixel reads it and does not work it out.
        if(!sky.bindings[4]) {
            using Set=nvrhi::BindingSetItem;
            sky.bindings[4]=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::ConstantBuffer(0,sky.constants)).addItem(Set::Texture_SRV(0,sky.transmittance))
                .addItem(Set::Texture_SRV(2,sky.view)).addItem(Set::StructuredBuffer_SRV(3,sky.summary)).addItem(Set::StructuredBuffer_SRV(4,exposure_value_))
                .addItem(Set::Sampler(0,sky.sampler))
                .addItem(Set::Texture_UAV(4,sky.haze,nvrhi::Format::UNKNOWN,
                    nvrhi::TextureSubresourceSet(0,1,0,nvrhi::TextureSubresourceSet::AllArraySlices),nvrhi::TextureDimension::Texture2DArray)),sky.haze_layout);
            check(bool(sky.bindings[4]),"Physical sky haze binding unavailable");
        }
        run(4,(PhysicalSky::haze_width+7)/8,(PhysicalSky::haze_height+7)/8);
        const auto slot=std::size_t(&frame-frames_.data());
        commands->copyBuffer(sky.readback[slot],0,sky.summary,0,PhysicalSky::summary_size*sizeof(XMFLOAT4));sky.pending[slot]=true;
        end_stage(prism::physical_sky,pass_start);
    }
    if(fog) {
        // From this frame's shadow maps, before anything that reads the haze is drawn. The volume follows
        // the main camera; probe captures leave it off (below).
        pass_start=stamp();begin_stage(prism::volumetric_fog);
        VolumetricFog::Constants constants{};
        XMStoreFloat4x4(&constants.inverse_clip,XMMatrixInverse(nullptr,relative_view_projection));
        constants.eye={camera.position.x-shadow_constants.camera.x,camera.position.y-shadow_constants.camera.y,
                       camera.position.z-shadow_constants.camera.z,VolumetricFog::reach};
        // Noise that changes each frame is averaged by temporal antialiasing; without it the noise stays put.
        // The mist belongs to the region's air: where the sky's own scatters next to nothing (a space sky, its densities, its
        // horizon colours or max_y 0) there is none. What that air scatters straight up is .0044 for the thinnest of Second
        // Life's own skies and .1 for the default midday; from .002 the mist is whole.
        const auto& air=lighting->environment.atmosphere;
        const float scatters=std::max(0.f,(.2126f*air.blue_density.x*air.blue_horizon.x+.7152f*air.blue_density.y*air.blue_horizon.y+
            .0722f*air.blue_density.z*air.blue_horizon.z+air.haze_density*air.haze_horizon)*air.density_multiplier*air.max_y);
        constants.mist={fog_settings.density*volumetric_fog_mist*std::min(scatters*500,1.f),float(taa ? fog->sequence++%64 : 0),fog_settings.start,fog_settings.ambient};
        constants.size={fog->columns,fog->rows,VolumetricFog::slices,VolumetricFog::samples};
        constants.sun_direction=light_constants.sun_direction;constants.atmosphere_flags=light_constants.atmosphere_flags;
        constants.atmosphere_light=light_constants.atmosphere_light;constants.atmosphere_sunlit=light_constants.atmosphere_sunlit;
        constants.atmosphere_blue_density=light_constants.atmosphere_blue_density;constants.atmosphere_blue_horizon=light_constants.atmosphere_blue_horizon;
        constants.atmosphere_haze=light_constants.atmosphere_haze;constants.atmosphere_glow=light_constants.atmosphere_glow;
        constants.atmosphere_ambient=light_constants.atmosphere_ambient;constants.sun_color=light_constants.sun_color;
        // The physical haze thickened as surfaces get it (scene.hlsl, physical_haze), in physical_moon_source.w.
        const float thicker=light_constants.physical_moon_source.w;const auto& rayleigh=light_constants.physical_rayleigh;
        constants.physical_moon=light_constants.physical_moon;constants.physical_rayleigh={rayleigh.x*thicker,rayleigh.y*thicker,rayleigh.z*thicker,rayleigh.w*thicker};
        // The caustics are the ones the water made last frame (WaterRenderer::prepare runs later), which the
        // shafts cannot tell from this frame's.
        if(fog_water)constants.water={*lighting->water_height-shadow_constants.camera.y,water_look_now.underwater/(water_tuning.clarity*water_tuning.underwater_clarity),water_tuning.god_rays,1};
        constants.water_caustic={light_constants.water_caustic.x,light_constants.water_light.y,shadow_constants.camera.x,shadow_constants.camera.z};
        constants.water_tint=light_constants.water_tint;constants.water_absorb=light_constants.water_absorb;
        write(fog->constants,&constants,sizeof(constants));
        auto* caustics=render_water ? water_->caustics() : white_texture_.Get();
        if(!fog->binding || fog->caustics!=caustics) {
            fog->binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,fog->constants))
                .addItem(nvrhi::BindingSetItem::Texture_UAV(0,fog->shadow)).addItem(nvrhi::BindingSetItem::Texture_UAV(1,fog->light))
                .addItem(nvrhi::BindingSetItem::Texture_SRV(0,cloud_eye_light_))
                .addItem(nvrhi::BindingSetItem::Texture_SRV(1,caustics,render_water ? nvrhi::Format::UNKNOWN : sampled_format(white_texture_,false)))
                .addItem(nvrhi::BindingSetItem::Sampler(0,wrap_sampler_)),fog->layout);
            check(bool(fog->binding),"Volumetric fog binding unavailable");fog->caustics=caustics;
        }
        if(!cloud_eye_light_written_)commands->clearTextureFloat(cloud_eye_light_,nvrhi::AllSubresources,nvrhi::Color(1.f));
        cloud_eye_light_written_=false;
        commands->setComputeState(nvrhi::ComputeState().setPipeline(fog->pipeline).addBindingSet(fog->binding).addBindingSet(fog->shadow_binding));
        commands->dispatch((fog->columns+7)/8,(fog->rows+7)/8);
        end_stage(prism::volumetric_fog,pass_start);
        XMStoreFloat4x4(&light_constants.fog_clip,relative_view_projection);
        light_constants.fog_flags={fog_water ? 2.f : 1.f,fog_settings.shadowing,VolumetricFog::reach,float(VolumetricFog::slices)};
        write(lighting_buffer_,&light_constants,sizeof(light_constants));
    }
    // Alpha in the HDR scene target is glow, so it starts with none.
    commands->clearTextureFloat(scene_target, nvrhi::AllSubresources, cutout ? nvrhi::Color(0.f) : nvrhi::Color(.12f,.19f,.26f,lighting ? 0.f : 1.f));
    commands->clearDepthStencilTexture(depth_, nvrhi::AllSubresources, true, 1.f, false, 0);
    if(taa)commands->clearTextureFloat(taa->motion,nvrhi::AllSubresources,nvrhi::Color(0,0,0,1));
    // No face has written its normal yet (scene.hlsl, packed_normal: 0 says none).
    if(lighting)commands->clearTextureUInt(shading_normal_,nvrhi::AllSubresources,0);
    // Nothing is skin until a face says so; the light is only read where one did.
    if(skin)commands->clearTextureFloat(skin->surface,nvrhi::AllSubresources,nvrhi::Color(0.f));
    nvrhi::FramebufferHandle hud_framebuffer;
    const auto retained_view=[&](const XMFLOAT3& eye,FXMMATRIX projection) {
        if(!indirect_slot || !indirect_slot->frame)return;
        pass_constants.camera={eye.x,eye.y,eye.z,0};XMStoreFloat4x4(&pass_constants.view_projection,projection);
        write(indirect_slot->frame,&pass_constants,sizeof(pass_constants));frame.metrics.indirect_table_upload_bytes+=sizeof(pass_constants);
    };
    // The extra view's target: a probe's cube face, or the water's planar reflection.
    nvrhi::IFramebuffer* extra_framebuffer=probe_capture ? probes_->framebuffer(probe_capture->face) : nullptr;
    unsigned extra_width=probe_resolution,extra_height=probe_resolution;
    nvrhi::Rect extra_scissor(0,int(probe_resolution),0,int(probe_resolution));
    const auto extra_viewport=[&] {
        return nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(extra_width),float(extra_height))).addScissorRect(extra_scissor);
    };
    const auto draw_face=[&](const Draw& item,bool blended,const ReflectionProbes::Capture* capture=nullptr,std::uint32_t hud_pick=0,unsigned index_count=0,std::uint32_t selection_id=0,unsigned pointer=0,int impostor_capture=-1) {
        const auto& instance=*item.instance; const auto& mesh=*item.mesh; const auto& material=drawn_material(instance,*item.material);
        const auto& object=prepared[item.object];
        if (impostor_capture<0 && !(hud_pick || (selection_id && instance.hud) ? object.hud_visible : capture ? object.probe_visible : object.main_visible)) return;
        if((capture || hud_pick) && indirect_slot && item.record!=UINT32_MAX) {
            auto& state=*indirect_;auto& slot=*indirect_slot;
            auto graphics=nvrhi::GraphicsState().setPipeline(hud_pick ? (blended ? state.hud_blend_pipeline.Get() : state.hud_pipeline.Get()) :
                    (blended ? state.probe_blend_pipeline.Get() : state.probe_pipeline.Get()))
                .setFramebuffer(hud_pick ? hud_framebuffer.Get() : extra_framebuffer)
                .setViewport(hud_pick ? nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))) : extra_viewport())
                .addBindingSet(hud_pick ? slot.hud_binding : slot.graphics_binding).addBindingSet(frame.lighting_binding).addBindingSet(slot.vertices).addBindingSet(slot.textures)
                .addBindingSet(skin_binding(no_texture)).addBindingSet(frame.terrain_binding).addBindingSet(shadows_->receive_binding)
                .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(state.instance_indices).setSlot(0))
                .setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(mesh.index_page->buffer).setFormat(nvrhi::Format::R32_UINT));
            if(!index_count)index_count=item.section->index_count;
            commands->setGraphicsState(graphics);if(hud_pick)commands->setPushConstants(&hud_pick,sizeof(hud_pick));
            commands->drawIndexed(nvrhi::DrawArguments().setVertexCount(index_count).setStartIndexLocation(mesh.page_first_index+item.section->first_index)
                .setStartInstanceLocation(item.record));
            if(detailed && capture) {++frame.metrics.probe_draws;frame.metrics.probe_triangles+=index_count/3;}
            ++frame.metrics.indirect_auxiliary_draws;
            if(diagnostics) {++frame.metrics.draws;if(mesh.weights)++frame.metrics.skin_draws;}
            return;
        }
        const auto eye=capture ? capture->probe.position : camera.position;
        const bool main_view=!capture && !hud_pick && !selection_id && !pointer && impostor_capture<0;
        const bool temporal=taa && main_view,listed=oit && blended && main_view;
        auto* binding=material_binding(material);
        auto state = nvrhi::GraphicsState().setPipeline(hud_pick ? (blended ? attachment_hud.blend.Get() : attachment_hud.opaque.Get()) : capture ? (blended ? probe_blend_pipeline_.Get() : probe_pipeline_.Get()) : lighting ? (blended ? hdr_blend_pipeline_.Get() : hdr_pipeline_.Get()) :
                                                        (blended ? blend_pipeline_.Get() : pipeline_.Get())).setFramebuffer(hud_pick ? hud_framebuffer.Get() : capture ? extra_framebuffer : scene_framebuffer)
            .setViewport(capture ? extra_viewport() : nvrhi::ViewportState().addViewportAndScissorRect(hud_pick || selection_id ? nvrhi::Viewport(float(width_),float(height_)) : nvrhi::Viewport(float(scene_width_),float(scene_height_))))
            .addBindingSet(binding).addBindingSet(frame.lighting_binding).addBindingSet(skin_binding(mesh.weights ? instance.mesh : no_texture))
            .addBindingSet(taa ? material_sampler_binding_taa_ : material_sampler_binding_).addBindingSet(frame.terrain_binding).addBindingSet(listed ? oit->store_binding : shadows_->receive_binding).addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(mesh.vertices).setSlot(0))
            .setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(mesh.indices).setFormat(nvrhi::Format::R32_UINT).setOffset(0));
        auto material_constants=material_values(material);
        material_constants.world=object.world;material_constants.animation_mode.w=std::bit_cast<std::uint32_t>(animation_time);
        material_constants.camera_position={eye.x,eye.y,eye.z,std::bit_cast<float>(temporal || listed ? item.object : selection_id ? selection_id : hud_pick)};
        material_constants.object_scale={instance.scale.x,instance.scale.z,instance.scale.y,0};
        // pointer 2: a face that takes the click whatever its own alpha; only its texture's alpha still cuts it out.
        if(pointer==2)material_constants.base_color.w=1;
        write(material_buffer_,&material_constants,sizeof(material_constants));
        if (diagnostics) frame.metrics.material_constant_bytes+=sizeof(material_constants);
        if(temporal) {
            state.setPipeline(listed ? (covering ? oit->temporal_cover[0] : oit->temporal_store[0]) : blended ? taa->blend[0] : taa->opaque[0]).addBindingSet(taa_geometry);
            if(listed)state.setFramebuffer(oit->temporal_framebuffer);
        } else if(listed) {
            state.setPipeline(covering ? oit->cover[0] : oit->store[0]).setFramebuffer(oit->framebuffer);
        } else if(impostor_capture>=0) {
            const auto& entry=*impostors_->updates[impostor_capture];
            auto* pipeline=entry.picture ? (blended ? impostors_->picture_blend.Get() : impostors_->picture_opaque.Get()) :
                (blended ? impostors_->blend.Get() : impostors_->opaque.Get());
            state.setPipeline(pipeline).setFramebuffer(entry.target)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(entry.width ? entry.width : entry.resolution),float(entry.height ? entry.height : entry.resolution))));
        } else if(pointer) {
            const auto [x,y]=world_pointer_.sample_pixel;
            state.setPipeline(world_pointer_.pipeline).setFramebuffer(world_pointer_.framebuffer)
                .setViewport(nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(-x),float(int(width_)-x),
                    float(-y),float(int(height_)-y),0,1)).addScissorRect(nvrhi::Rect(1,1)));
        } else if(selection_id) {
            // A click picks what is visible; the outline traces the selected object's whole shape.
            // (The shape pipeline has no alpha test, so a transparent pick takes the nearest face of any kind.)
            state.setPipeline(selection_pixel_ && !selection_transparent_ ? selection_pipeline_ : selection_shape_pipeline_).setFramebuffer(selection_framebuffer_);
            if(selection_pixel_) {
                const auto [x,y]=*selection_pixel_;
                state.setViewport(nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(width_),float(height_)))
                    .addScissorRect(nvrhi::Rect(x,x+1,y,y+1)));
            }
        }
        if(main_view && lighting && !blended && !temporal)state.setPipeline(normal_pipeline_).setFramebuffer(normal_framebuffer_);
        if(skin && main_view && !blended)state.setPipeline(temporal ? skin->temporal[0] : skin->opaque[0]).setFramebuffer(opaque_framebuffer);
        if(opaque_coarse && main_view && !blended)state.setFramebuffer(opaque_rates->coarse(device_,state.framebuffer)).setShadingRateState(coarse_shading);
        commands->setGraphicsState(state);
        auto constants=object.constants;
        if (capture) constants.wvp=object.probe_wvp;
        if(impostor_capture>=0) {
            const auto capture_clip=eye_relative_clip(impostors_->updates[impostor_capture]->projection,camera.position);
            XMStoreFloat4x4(&constants.wvp,eye_relative(object.world,camera.position)*XMLoadFloat4x4(&capture_clip));
        }
        constants.tint = material.surface ? XMFLOAT4{instance.color.x,instance.color.y,instance.color.z,1} :
            XMFLOAT4{instance.color.x*material.color.x,instance.color.y*material.color.y,instance.color.z*material.color.z,material.color.w};
        if(pointer==2)constants.tint.w=1;
        if(impostor_capture<0 && instance.avatar && !instance.avatar_preview && silhouette(instance.avatar_root,instance.avatar_own || instance.animesh_object))constants.tint={0,0,0,constants.tint.w};
        commands->setPushConstants(&constants,sizeof(constants));
        if(!index_count)index_count=item.section->index_count;
        commands->drawIndexed(nvrhi::DrawArguments().setVertexCount(index_count).setStartIndexLocation(item.section->first_index));
        if (detailed && capture) {++frame.metrics.probe_draws;frame.metrics.probe_triangles+=index_count/3;}
        if (draw_counts && !capture && !hud_pick && !selection_id && impostor_capture<0) ++frame.metrics.main_direct_draws;
        if (diagnostics) {
            if (!capture && !hud_pick && !selection_id && impostor_capture<0 && blended) ++frame.metrics.transparent_direct_draws;
            if (!capture && !hud_pick && !selection_id && impostor_capture<0 && !blended && indirect_) ++frame.metrics.opaque_direct_fallbacks;
            ++frame.metrics.draws; if(mesh.weights) ++frame.metrics.skin_draws;
        }
    };
    const auto draw_faces=[&](std::span<const Draw> draws,bool blended,const ReflectionProbes::Capture* capture=nullptr) {
        for(std::size_t i=0;i<draws.size();) {
            const auto& first=draws[i++];unsigned count=first.section->index_count;
            while(merge_faces_ && i<draws.size() && draws[i].object==first.object &&
                  first.section->first_index+count==draws[i].section->first_index &&
                  same_face_material(*first.material,*draws[i].material)) {
                count+=draws[i++].section->index_count;
                if(draw_counts)++frame.metrics.merged_draws;
            }
            draw_face(first,blended,capture,0,count);
        }
    };
    // The retained scene's faces in the extra view, through the lists GPU visibility builds for it.
    const auto draw_extra_visible=[&] {
        if(!visibility_slot)return;
        const auto visibility_start=stamp();begin_stage(visibility_probe);build_visibility(3);end_stage(visibility_probe,visibility_start);
        for(unsigned blend=0;blend<2;++blend) {
            auto graphics=nvrhi::GraphicsState().setPipeline(blend ? indirect_->probe_blend_pipeline.Get() : indirect_->probe_pipeline.Get())
                .setFramebuffer(extra_framebuffer).setViewport(extra_viewport())
                .addBindingSet(indirect_slot->graphics_binding).addBindingSet(frame.lighting_binding).addBindingSet(indirect_slot->vertices).addBindingSet(indirect_slot->textures)
                .addBindingSet(skin_binding(no_texture)).addBindingSet(frame.terrain_binding).addBindingSet(shadows_->receive_binding)
                .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(indirect_->instance_indices).setSlot(0));
            draw_visible(graphics,blend,3);
        }
    };
    // The blended faces drawn one by one, farthest first along the view's direction.
    const auto draw_extra_blended=[&](const XMFLOAT3& dir,const ReflectionProbes::Capture& capture) {
        // Preserve the existing tie order for transparent faces within an object.
        std::stable_sort(probe_transparent.begin(),probe_transparent.end(),[](const Draw& a,const Draw& b){return a.depth>b.depth;});
        std::vector<const Draw*> sorted; sorted.reserve(probe_transparent.size());
        for (const auto& item:probe_transparent) sorted.push_back(&item);
        std::stable_sort(sorted.begin(),sorted.end(),[&](const auto* a,const auto* b) {
            const auto depth=[&](const Draw* d) {const auto p=d->instance->position; return p.x*dir.x+p.y*dir.y+p.z*dir.z;};
            return depth(a)>depth(b);
        });
        for (const auto* item:sorted) draw_face(*item,true,&capture);
    };
    if (probe_capture && lighting) {
        pass_start=stamp();begin_stage(prism::probe_capture);
        retained_view(probe_capture->probe.position,probe_relative_view_projection);
        auto probe_shadow_constants=shadow_constants;probe_shadow_constants.flags.w=1;
        write(shadows_->constants,&probe_shadow_constants,sizeof(probe_shadow_constants));
        frame.metrics.shadow_upload_bytes+=sizeof(probe_shadow_constants);
        // Reflection captures do not receive projector shadows (doc/projector-shadows.md).
        auto probe_projector_constants=projector_constants;probe_projector_constants.flags.x=0;
        write(projector.constants,&probe_projector_constants,sizeof(probe_projector_constants));
        // As in SL, the irradiance pass sees direct light only: the sky's ambient light is off, and
        // local lights are dimmed so that the probe's ambiance, which multiplies the result, cannot
        // boost them past the cap. The sky itself still shows through openings. The radiance pass
        // is lit as the main view is, by the probes including this one's new irradiance.
        auto capture_lights=light_constants;
        capture_lights.fog_flags={}; // the fog volume is the main camera's
        capture_lights.cloud_reflection={}; // a capture is kept while the clouds move on
        if (!probe_capture->radiance) {
            capture_lights.flags.z=0;
            capture_lights.horizon={}; capture_lights.zenith={}; capture_lights.ground={};
            // Second Life draws this pass with no ambient light and its probes at ambiance 0 (llsettingsvo.cpp,
            // llreflectionmapmanager.cpp's ambscale), so a surface's ambient is its amblit from no ambient: the
            // share cloud cover adds, grey (diffuse_sky with no ambiance).
            capture_lights.atmosphere_flags.w=0; capture_lights.atmosphere_ambient={};
            // Second Life greys its blues for every shader in this pass, so the surfaces' sunlight and haze are grey
            // too, and under the physical sky they are Second Life's, as is the sky probe_filter.hlsl draws here.
            if (const auto& env=lighting->environment; env.atmosphere.enabled) {
                const auto grey=[](XMFLOAT4& c) {const float v=(std::max(std::max(c.x,c.y),c.z)+std::min(std::min(c.x,c.y),c.z))/2; c.x=c.y=c.z=v;};
                grey(capture_lights.atmosphere_blue_density); grey(capture_lights.atmosphere_blue_horizon);
                capture_lights.atmosphere_glow.z=0;
                capture_lights.atmosphere_sunlit={env.irradiance_sunlit.x,env.irradiance_sunlit.y,env.irradiance_sunlit.z,capture_lights.atmosphere_sunlit.w};
                capture_lights.sun_color={env.irradiance_sun_color.x,env.irradiance_sun_color.y,env.irradiance_sun_color.z,capture_lights.sun_color.w};
            }
            const float capture_light_scale=lighting::probe_light_scale(probe_capture->probe.ambiance);
            for (unsigned i=0;i<light_constants.flags.y;++i) {
                auto& c=capture_lights.lights[i].color_falloff; c.x*=capture_light_scale; c.y*=capture_light_scale; c.z*=capture_light_scale;
            }
        } else capture_lights.flags.z=probes_->constants(capture_lights.probes,light_constants.atmosphere_flags.w,true);
        write(lighting_buffer_,&capture_lights,sizeof(capture_lights));
        probes_->sky(commands,*probe_capture,lighting->environment,std::array{light_constants.physical_sun,light_constants.physical_moon,
            light_constants.physical_sun_source,light_constants.physical_moon_source,light_constants.physical_rayleigh});
        draw_extra_visible();
        draw_faces(probe_opaque,false,&*probe_capture);
        draw_extra_blended(ReflectionProbes::direction(probe_capture->face),*probe_capture);
        end_stage(prism::probe_capture,pass_start);
        if (probe_capture->face==5) {pass_start=stamp();begin_stage(probe_filter);}
        probes_->finish_face(commands,*probe_capture);
        if (probe_capture->face==5) end_stage(probe_filter,pass_start);
        light_constants.flags.z=probes_->constants(light_constants.probes,light_constants.atmosphere_flags.w);
        write(lighting_buffer_,&light_constants,sizeof(light_constants));
    }
    if(probe_capture && lighting) {
        retained_view(camera.position,relative_view_projection);
        write(shadows_->constants,&shadow_constants,sizeof(shadow_constants));
        frame.metrics.shadow_upload_bytes+=sizeof(shadow_constants);
        write(projector.constants,&projector_constants,sizeof(projector_constants));
    }
    if(impostors_ && !impostors_->updates.empty()) {
        pass_start=stamp();begin_stage(impostor_capture);
        if(!impostors_->opaque) make_impostor_pipelines(*impostors_);
        if(!impostors_->picture_opaque && std::any_of(impostors_->updates.begin(),impostors_->updates.end(),[](const auto* entry){return entry->picture;}))
            make_picture_pipelines(*impostors_);
        for(const auto* entry:impostors_->updates) {
            commands->clearTextureFloat(entry->color,nvrhi::AllSubresources,nvrhi::Color(0.f));
            commands->clearDepthStencilTexture(entry->depth,nvrhi::AllSubresources,true,1.f,false,0);
        }
        for(const auto& draw:scratch.impostor_opaque)draw_face(draw,false,nullptr,0,0,0,false,prepared[draw.object].impostor_capture);
        std::stable_sort(scratch.impostor_transparent.begin(),scratch.impostor_transparent.end(),[](const Draw& a,const Draw& b){return a.depth>b.depth;});
        for(const auto& draw:scratch.impostor_transparent)draw_face(draw,true,nullptr,0,0,0,false,prepared[draw.object].impostor_capture);
        record_picture_readbacks(commands);
        end_stage(impostor_capture,pass_start);
    }
    if(visibility_slot) {
        pass_start=stamp();begin_stage(visibility);build_visibility(0);end_stage(visibility,pass_start);
    }
    // Measurement only (agent switches debug.opaque_hidden and debug.opaque_shading, the opaque stage below): the
    // floor of the main view's depth range, raised for a first, untimed draw of the opaque faces.
    float main_depth_floor=0;
    const auto draw_main=[&](const auto& operations,const auto& draws,bool blended) {
    if (indirect_ && indirect_slot) {
        auto& state=*indirect_; auto& slot=*indirect_slot;
        auto graphics=nvrhi::GraphicsState().setPipeline(blended ? (lighting ? state.hdr_blend_pipeline.Get() : state.blend_pipeline.Get()) : (lighting ? state.hdr_pipeline.Get() : state.pipeline.Get()))
            .setFramebuffer(scene_framebuffer)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(0,float(scene_width_),0,float(scene_height_),main_depth_floor,1)))
            .addBindingSet(slot.graphics_binding).addBindingSet(frame.lighting_binding).addBindingSet(slot.vertices).addBindingSet(slot.textures)
            .addBindingSet(skin_binding(no_texture)).addBindingSet(frame.terrain_binding).addBindingSet(blended && oit ? oit->store_binding : shadows_->receive_binding)
            .addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(state.instance_indices).setSlot(0)).setIndirectParams(slot.arguments);
         if(taa)graphics.setPipeline(blended ? (oit ? (covering ? oit->temporal_cover[1] : oit->temporal_store[1]) : taa->blend[1]) : taa->opaque[1]).addBindingSet(taa_geometry);
         else if(blended && oit)graphics.setPipeline(covering ? oit->cover[1] : oit->store[1]);
         else if(!blended && lighting)graphics.setPipeline(state.normal_pipeline).setFramebuffer(normal_framebuffer_);
         if(blended && oit) {
             const bool coarse=blend_coarse && !covering;
             graphics.setFramebuffer(taa ? (coarse ? oit->coarse_temporal_framebuffer : oit->temporal_framebuffer) : (coarse ? oit->coarse_framebuffer : oit->framebuffer));
             // The rate image's rate for every face: the cover pass stays per pixel, as its depth must.
             if(coarse)graphics.setShadingRateState(nvrhi::VariableRateShadingState().setEnabled(true).setShadingRate(nvrhi::VariableShadingRate::e1x1)
                 .setPipelinePrimitiveCombiner(nvrhi::ShadingRateCombiner::Passthrough).setImageCombiner(nvrhi::ShadingRateCombiner::Override));
         }
         if(skin && !blended)graphics.setPipeline(taa ? skin->temporal[1] : skin->opaque[1]).setFramebuffer(opaque_framebuffer);
         if(opaque_coarse && !blended)graphics.setFramebuffer(opaque_rates->coarse(device_,graphics.framebuffer)).setShadingRateState(coarse_shading);
        if(visibility_slot) {
            frame.metrics.indirect_batches+=draw_visible(graphics,unsigned(blended));
            if(blended && blend_cull) {
                graphics.setPipeline(taa ? (covering ? oit->temporal_cover_culled : oit->temporal_store_culled) : (covering ? oit->cover_culled : oit->store_culled));
                frame.metrics.indirect_batches+=draw_visible(graphics,2);
            }
            return;
        }
        for (const auto& operation:operations) {
            if (operation.fallback) { draw_face(*operation.fallback,blended); continue; }
            graphics.setIndexBuffer(nvrhi::IndexBufferBinding().setBuffer(operation.page->buffer).setFormat(nvrhi::Format::R32_UINT));
            if(main_cross_page)draw_indexed_pages(commands,operation.multiple_pages ? state.page_signature.Get() : state.fixed_page_signature.Get(),
                                                      graphics,operation.first,operation.count,operation.multiple_pages);
            else {commands->setGraphicsState(graphics);commands->drawIndexedIndirect(operation.first*sizeof(nvrhi::DrawIndexedIndirectArguments),operation.count);}
            frame.metrics.draws+=operation.count; ++frame.metrics.indirect_batches;
        }
    } else {
        draw_faces(draws,blended);
    }
    };
    if(render_water) {
        const auto water_start=stamp();begin_stage(water_simulation);
        const bool mirrored=planar_ && planar_->valid;
        water_->reflection(mirrored ? planar_->color.Get() : nullptr,mirrored ? XMLoadFloat4x4(&planar_->view_projection) : XMMatrixIdentity());
        water_->prepare(commands,camera,jittered_view_projection,animation_clock(),*lighting->water_height,hdr_framebuffer_,lighting_layout_,shadows_->receive_layout,lighting->water,lighting->wakes,water_look_now);
        if(!cutout)water_->sky(commands,hdr_framebuffer_,frame.lighting_binding,shadows_->receive_binding);
        if(const auto& a=lighting->environment.atmosphere; a.enabled && !cutout) {
            // The sun (only where the sky names a texture for it), the moon and the stars, over the sky.
            if(!sky_bodies_)make_sky_bodies();
            auto& bodies=*sky_bodies_;
            const auto texture=[&](unsigned i)->nvrhi::ITexture* {
                const auto handle=lighting->sky_textures[i];
                return handle!=no_texture && texture_ready(handle) ? textures_[std::uint32_t(handle)].texture->texture.Get() : nullptr;
            };
            auto* sun_texture=texture(0);auto* moon_texture=texture(1);auto* star_texture=texture(2);
            SkyBodies::Constants constants{};
            XMStoreFloat4x4(&constants.view_projection,taa ? relative_view_projection*XMMatrixTranslation(2*jitter.x/float(scene_width_),-2*jitter.y/float(scene_height_),0) :
                relative_view_projection);
            // Half a quad at unit distance: Second Life's disc radius (0.5 sun, 0.45 moon) times 0.1 times the scale.
            constants.sun={a.sun_body.x,a.sun_body.y,a.sun_body.z,sun_texture && a.sun_body.y>0 ? .05f*a.sun_scale : 0.f};
            constants.moon={a.moon_body.x,a.moon_body.y,a.moon_body.z,a.moon_body.y>0 ? .045f*a.moon_scale : 0.f};
            // The field turns 0.01 degrees a second about the vertical, as Second Life's does.
            const double sky_seconds=animation_clock();
            constants.stars={a.star_brightness/500,float(std::fmod(sky_seconds*.01*XM_PI/180,2*XM_PI)),
                             float(std::fmod(sky_seconds,3600.)),a.moon_brightness};
            constants.textures={sun_texture ? 1u : 0u,moon_texture ? 1u : 0u,star_texture ? 1u : 0u,0};
            write(bodies.constants,&constants,sizeof(constants));
            const auto bind=[&](unsigned slot,nvrhi::ITexture* image) {
                return image ? nvrhi::BindingSetItem::Texture_SRV(slot,image,sampled_format(image,true)) :
                    nvrhi::BindingSetItem::Texture_SRV(slot,white_texture_,sampled_format(white_texture_,false));
            };
            const auto binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::ConstantBuffer(0,bodies.constants))
                .addItem(bind(0,sun_texture)).addItem(bind(1,moon_texture)).addItem(bind(2,star_texture))
                .addItem(nvrhi::BindingSetItem::Sampler(0,bodies.sampler)),bodies.layout);
            check(bool(binding),"Sky body binding creation failed");
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(bodies.pipeline).setFramebuffer(hdr_framebuffer_)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(scene_width_),float(scene_height_))))
                .addBindingSet(binding).addBindingSet(frame.lighting_binding));
            commands->draw(nvrhi::DrawArguments().setVertexCount(6*SkyBodies::quads));
        }
        end_stage(water_simulation,water_start);
    }
    // Measurement only, the retained (indirect) faces. With debug.opaque_hidden false they are drawn once before the
    // timed pass, a little further off (2.5 mm for each metre from the eye), so the timed pass shades what shows and
    // nothing behind it: what the pass would cost after a depth pass. With debug.opaque_shading false the timed pass
    // runs against a depth buffer at the near plane, where no fragment passes: the pass's geometry alone; the faces
    // are then drawn as usual, untimed. Either way the picture and the depth end as they would have.
    if(!opaque_hidden_) {main_depth_floor=.0025f;draw_main(opaque_operations,opaque,false);main_depth_floor=0;}
    else if(!opaque_shading_)commands->clearDepthStencilTexture(depth_,nvrhi::AllSubresources,true,0.f,false,0);
    pass_start=stamp();begin_stage(prism::opaque);
    draw_main(opaque_operations,opaque,false);
    end_stage(prism::opaque,pass_start);
    if(opaque_hidden_ && !opaque_shading_) {
        commands->clearDepthStencilTexture(depth_,nvrhi::AllSubresources,true,1.f,false,0);
        draw_main(opaque_operations,opaque,false);
    }
    if(skin) {
        // Before anything blended is drawn over the skin, and before the passes below read the depth.
        pass_start=stamp();begin_stage(prism::skin_diffusion);
        const SkinShading::Parameters parameters{XMVectorGetZ(projection.r[2]),XMVectorGetZ(projection.r[3]),
            .5f*float(scene_height_)*XMVectorGetY(projection.r[1]),unsigned(skin_settings.samples),skin_scatter,taa ? skin->sequence++%64 : 0};
        const auto pass=[&](nvrhi::IGraphicsPipeline* pipeline,nvrhi::IFramebuffer* target,nvrhi::IBindingSet* binding) {
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(pipeline).setFramebuffer(target)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(scene_width_),float(scene_height_)))).addBindingSet(binding));
            commands->setPushConstants(&parameters,sizeof(parameters));
            commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        };
        commands->clearTextureFloat(skin->change,nvrhi::AllSubresources,nvrhi::Color(0.f));
        pass(skin->across,skin->spread_target,skin->across_binding);
        pass(skin->down,skin->scene_target,skin->down_binding);
        end_stage(prism::skin_diffusion,pass_start);
    }
    if(ambient) {
        // The depth now holds every opaque face and nothing else. Next frame's opaque faces read the result.
        pass_start=stamp();begin_stage(prism::ambient_occlusion);
        const float scale_x=XMVectorGetX(projection.r[0]),scale_y=XMVectorGetY(projection.r[1]);
        // Noise that changes each frame is averaged by temporal antialiasing; without it the noise stays
        // put and a second blur pass smooths it instead.
        AmbientOcclusion::Parameters parameters{scene_width_,scene_height_,XMVectorGetZ(projection.r[2]),XMVectorGetZ(projection.r[3]),
            {2/scale_x,-2/scale_y},{-1/scale_x,1/scale_y},taa ? ambient->sequence++%64 : 0,ambient->mips,1.2f/5,
            ambient_settings.radius,ambient_settings.falloff,ambient_settings.contrast};
        const auto pass=[&](nvrhi::IComputePipeline* pipeline,nvrhi::IBindingSet* binding,unsigned tile) {
            commands->setComputeState(nvrhi::ComputeState().setPipeline(pipeline).addBindingSet(binding));
            commands->setPushConstants(&parameters,sizeof(parameters));
            commands->dispatch((scene_width_+tile-1)/tile,(scene_height_+tile-1)/tile);
        };
        pass(ambient->prefilter,ambient->prefilter_binding,16);
        pass(ambient->occlusion,ambient->occlusion_binding,8);
        unsigned source=0;
        if(!taa) {pass(ambient->denoise,ambient->denoise_binding[0],8);source=1;}
        parameters.blur=1.2f;
        pass(ambient->denoise_final,ambient->final_binding[source],8);
        XMStoreFloat4x4(&ambient->view_projection,taa ? relative_view_projection*XMMatrixTranslation(2*jitter.x/float(scene_width_),-2*jitter.y/float(scene_height_),0) : relative_view_projection);
        ambient->eye=camera.position;ambient->epoch=lighting->epoch;ambient->valid=true;
        end_stage(prism::ambient_occlusion,pass_start);
    }
    // The sun's marches go with its shadow maps; a projector's with its tile.
    const bool contact_sun=sun_contact && render_shadows;
    if(contact && !contact_sun && !contact_projector_count)contact->valid=false;
    else if(contact) {
        pass_start=stamp();begin_stage(prism::contact_shadows);
        const float scale_x=XMVectorGetX(projection.r[0]),scale_y=XMVectorGetY(projection.r[1]);
        // The shader's view space has z into the screen; the camera's looks down -z.
        XMFLOAT3 toward{};if(contact_sun)XMStoreFloat3(&toward,XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&sun),camera_view(camera))));
        const ContactShadows::Parameters parameters{scene_width_,scene_height_,XMVectorGetZ(projection.r[2]),XMVectorGetZ(projection.r[3]),
            {2/scale_x,-2/scale_y},{-1/scale_x,1/scale_y},{toward.x,toward.y,-toward.z},shadow_settings_.contact_length,
            taa ? contact->sequence++%64 : 0,shadow_settings_.contact_thickness,unsigned(shadow_settings_.contact_steps),contact_projector_count};
        write(contact->constants,&contact_projectors,sizeof(contact_projectors));
        commands->setComputeState(nvrhi::ComputeState().setPipeline(contact->pipeline).addBindingSet(contact->binding));
        commands->setPushConstants(&parameters,sizeof(parameters));
        commands->dispatch((scene_width_+7)/8,(scene_height_+7)/8);
        XMStoreFloat4x4(&contact->view_projection,taa ? relative_view_projection*XMMatrixTranslation(2*jitter.x/float(scene_width_),-2*jitter.y/float(scene_height_),0) : relative_view_projection);
        contact->eye=camera.position;contact->epoch=lighting->epoch;contact->valid=true;
        contact->sun=contact_sun;contact->projector_ids=contact_projector_ids;contact->projector_count=contact_projector_count;
        end_stage(prism::contact_shadows,pass_start);
    }
    if(screen) {
        // The scene target and the depth now hold the sky and every opaque face, and nothing else. Next frame's
        // opaque faces read the results.
        pass_start=stamp();begin_stage(screen->bounce ? prism::screen_space_gi : prism::screen_space_reflections);
        const float scale_x=XMVectorGetX(projection.r[0]),scale_y=XMVectorGetY(projection.r[1]);
        const auto clip=taa ? relative_view_projection*XMMatrixTranslation(2*jitter.x/float(scene_width_),-2*jitter.y/float(scene_height_),0) : relative_view_projection;
        // What earlier frames gathered holds while it is of this scene and from about here.
        const auto moved=XMLoadFloat3(&camera.position)-XMLoadFloat3(&screen->eye);
        const bool history=screen->valid && screen->epoch==lighting->epoch && XMVectorGetX(XMVector3LengthSq(moved))<16.f*16.f;
        ScreenSpace::Constants constants{};
        XMStoreFloat4x4(&constants.reproject,XMMatrixInverse(nullptr,clip)*XMMatrixTranslationFromVector(moved)*XMLoadFloat4x4(&screen->view_projection));
        constants.scene_width=scene_width_;constants.scene_height=scene_height_;constants.width=screen->width;constants.height=screen->height;
        constants.projection_z=XMVectorGetZ(projection.r[2]);constants.projection_w=XMVectorGetZ(projection.r[3]);
        constants.view_scale={2/scale_x,-2/scale_y};constants.view_offset={-1/scale_x,1/scale_y};
        // The bounced light's noise changes every frame, since its own history averages it; the reflections' only
        // while temporal antialiasing does.
        constants.noise=screen->sequence++%64;constants.mips=screen->mips;
        constants.bounce_radius=gi_settings.radius;constants.bounce_history=history ? gi_settings.steadiness : 0;
        constants.bounce_slices=unsigned(gi_settings.directions);constants.bounce_steps=unsigned(gi_settings.steps);
        constants.reflect_reach=mirror_settings.distance;constants.reflect_thickness=mirror_settings.thickness;
        constants.reflect_steps=screen->reflections ? unsigned(mirror_settings.steps) : 0;constants.reflect_noise=taa ? constants.noise : 0;
        // The lit normals are in the world's frame: the view's axes in it, x right, y up and z into the screen.
        XMFLOAT4X4 axes;XMStoreFloat4x4(&axes,camera_view(camera));
        constants.world_to_view[0]={axes._11,axes._21,axes._31,0};constants.world_to_view[1]={axes._12,axes._22,axes._32,0};
        constants.world_to_view[2]={-axes._13,-axes._23,-axes._33,0};
        constants.jitter=jitter;constants.jitter_before=screen->jitter;constants.reflect_history=history ? 16.f : 0;
        write(screen->constants,&constants,sizeof(constants));
        const auto pass=[&](nvrhi::IComputePipeline* pipeline,nvrhi::IBindingSet* binding,unsigned width,unsigned height) {
            commands->setComputeState(nvrhi::ComputeState().setPipeline(pipeline).addBindingSet(binding));
            commands->dispatch((width+7)/8,(height+7)/8);
        };
        pass(screen->prepare,screen->prepare_binding,screen->width,screen->height);
        if(screen->bounce) {
            const unsigned next=1-screen->current;
            pass(screen->trace,screen->trace_binding,screen->width,screen->height);
            pass(screen->gather,screen->gather_binding[next],screen->width,screen->height);
            pass(screen->smooth,screen->smooth_binding[next],screen->width,screen->height);
            pass(screen->smooth_wide,screen->wide_binding,screen->width,screen->height);
            screen->current=next;
        }
        if(screen->bounce && screen->reflections) {
            end_stage(prism::screen_space_gi,pass_start);
            pass_start=stamp();begin_stage(prism::screen_space_reflections);
        }
        if(screen->reflections) {
            pass(screen->mirror,screen->mirror_binding,screen->width,screen->height);
            screen->kept_last=1-screen->kept_last;
            pass(screen->steady,screen->steady_binding[screen->kept_last],screen->width,screen->height);
            pass(screen->spread,screen->spread_binding,(screen->width+1)/2,(screen->height+1)/2);
        }
        end_stage(screen->reflections ? prism::screen_space_reflections : prism::screen_space_gi,pass_start);
        XMStoreFloat4x4(&screen->view_projection,clip);
        screen->eye=camera.position;screen->epoch=lighting->epoch;screen->valid=true;screen->jitter=jitter;
    }
    // The water's planar reflection is drawn here, once the main view's solid faces are down: its picture
    // is then drawn only where they leave water showing (WaterRenderer::reflection_mask), which is all the
    // surface reads. A thing on land mirrors onto the ground in front of it, where there is no water.
    if (planar) {
        const auto reflection_start=stamp();begin_stage(water_reflection);
        if(!planar_)planar_=std::make_shared<PlanarReflection>();
        auto& target=*planar_;
        const float share=bounded_water_settings(lighting->water).planar_resolution;
        const unsigned target_width=std::max(16u,unsigned(float(scene_width_)*share+.5f)),target_height=std::max(16u,unsigned(float(scene_height_)*share+.5f));
        if(target.width!=target_width || target.height!=target_height) {
            // The extra view's pipelines are made for the scene target's formats.
            const auto& formats=hdr_framebuffer_->getFramebufferInfo();
            target.color=device_->createTexture(nvrhi::TextureDesc().setWidth(target_width).setHeight(target_height).setFormat(formats.colorFormats[0])
                .setIsRenderTarget(true).setDebugName("water planar reflection").enableAutomaticStateTracking(nvrhi::ResourceStates::ShaderResource));
            target.depth=device_->createTexture(nvrhi::TextureDesc().setWidth(target_width).setHeight(target_height).setFormat(formats.depthFormat)
                .setIsRenderTarget(true).setDebugName("water planar reflection depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
            target.framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(target.color).setDepthAttachment(target.depth));
            check(target.color && target.depth && target.framebuffer,"Water planar reflection targets unavailable");
            target.width=target_width;target.height=target_height;
        }
        extra_framebuffer=target.framebuffer;extra_width=target_width;extra_height=target_height;
        extra_scissor=nvrhi::Rect(int(planar_left*float(target_width)),int(std::ceil(planar_right*float(target_width))),
                                  int(planar_top*float(target_height)),int(std::ceil(planar_bottom*float(target_height))));
        ReflectionProbes::Capture mirrored{};mirrored.probe.position=planar_eye;
        retained_view(planar_eye,planar_relative_view_projection);
        // Lit as the main view is, under the same shadow maps, but without the projectors' shadows, as a
        // probe's capture is. The fog volume is the main camera's, and what lies under the water is not in
        // its reflection (scene.hlsl waterClip).
        auto mirrored_projectors=projector_constants;mirrored_projectors.flags.x=0;
        write(projector.constants,&mirrored_projectors,sizeof(mirrored_projectors));
        auto capture_lights=light_constants;
        capture_lights.fog_flags={};capture_lights.water_clip={planar_height,1,0,0};
        write(lighting_buffer_,&capture_lights,sizeof(capture_lights));
        // What is not drawn keeps an alpha the surface knows to pass over (water.hlsl planar_reflection).
        commands->clearTextureFloat(target.color,nvrhi::AllSubresources,nvrhi::Color(0,0,0,-1000));
        commands->clearDepthStencilTexture(target.depth,nvrhi::AllSubresources,true,1,true,0);
        check(bool(water_),"The water's planar reflection has no water renderer");
        water_->reflection_mask(commands,target.framebuffer,hdr_framebuffer_,extra_scissor,view_projection,camera.position,planar_height,planar_margin,
            2*bounded_draw_distance(camera.draw_distance),lighting_layout_,shadows_->receive_layout,frame.lighting_binding,shadows_->receive_binding);
        // The sky fills what is left of the picture; the scene is drawn over it.
        water_->reflection_sky(commands,target.framebuffer,hdr_framebuffer_,extra_scissor,planar_view_projection,planar_eye,planar_height,
            lighting_layout_,shadows_->receive_layout,frame.lighting_binding,shadows_->receive_binding);
        draw_extra_visible();
        draw_faces(probe_opaque,false,&mirrored);
        draw_extra_blended(planar_forward,mirrored);
        XMStoreFloat4x4(&target.view_projection,planar_view_projection);target.valid=true;target.age=0;
        write(lighting_buffer_,&light_constants,sizeof(light_constants));
        write(projector.constants,&projector_constants,sizeof(projector_constants));
        retained_view(camera.position,relative_view_projection);
        // The lists GPU visibility builds are one set of buffers, and the main view's blended faces are
        // still to come: its lists are built again.
        build_visibility(0);
        water_->reflection_done(commands,hdr_framebuffer_,target.color,planar_view_projection);
        end_stage(water_reflection,reflection_start);
    }
    // The clouds (renderer_clouds.cpp): the volumetric march reads the depth of the opaque faces alone.
    const auto cloud_mode=prepare_clouds(lighting,camera,relative_view_projection,projection,bool(taa));
    if(cloud_mode!=CloudMode::off) {pass_start=stamp();begin_stage(cloud_march);march_clouds(commands,frame.lighting_binding);end_stage(cloud_march,pass_start);}
    if(cloud_panorama_waiting()) {pass_start=stamp();begin_stage(prism::cloud_reflection);draw_cloud_panorama(commands,frame.lighting_binding);finish_cloud_panorama(commands);end_stage(prism::cloud_reflection,pass_start);}
    pass_start=stamp();begin_stage(prism::transparent);
    // Blended faces shaded as skin take the change skin diffusion made to the skin under them (scene.hlsl, skinChange).
    if(skin) {light_constants.skin_amount.w=1;write(lighting_buffer_,&light_constants,sizeof(light_constants));}
    // With exact transparency the faces only fill per-pixel lists; the resolve then blends each list in depth order.
    const auto fill_blended=[&] {
        commands->clearTextureUInt(oit->heads,nvrhi::AllSubresources,0);commands->clearTextureUInt(oit->tail,nvrhi::AllSubresources,0);
        if(transparency_cover_) {
            // Counted apart, so the frame's draw counters keep describing one pass over the scene.
            const auto counted=frame.metrics;
            covering=true;draw_main(transparent_operations,transparent,true);covering=false;
            const auto cover_draws=frame.metrics.transparency_cover_draws+(frame.metrics.draws-counted.draws)+(frame.metrics.indirect_batches-counted.indirect_batches);
            const auto used=frame.metrics.material_constant_bytes;
            frame.metrics=counted;frame.metrics.transparency_cover_draws=cover_draws;frame.metrics.material_constant_bytes=used;
        }
        draw_main(transparent_operations,transparent,true);
    };
    const auto resolve_blended=[&](GpuStage resolve_stage,bool far_side) {
        const auto resolve_start=stamp();begin_stage(resolve_stage);
        commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(far_side ? oit->resolve_far : oit->resolve).setFramebuffer(oit->resolve_framebuffer)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(scene_width_),float(scene_height_))))
            .addBindingSet(oit->resolve_binding));
        commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        end_stage(resolve_stage,resolve_start);
    };
    const auto draw_blended=[&](GpuStage resolve_stage) {
        if(!oit) {draw_main(transparent_operations,transparent,true);return;}
        fill_blended();resolve_blended(resolve_stage,false);
    };
    // Where there is water the blended faces lie on both sides of its surface, which is drawn between them. They
    // were drawn twice for it, each pass throwing away the other side's fragments: four passes over every blended
    // face with the cover pass. With exact transparency they are drawn once, each fragment marked with its side,
    // and the two composites take one side each. A face opaque where drawn hides what is behind it on either side:
    // from an eye above the water nothing under it is nearer than anything over it, and the other way about.
    const bool blended_once=oit && blended_once_;
    if(oit) {
        // Fragments from both sides of the water share one pool for the frame.
        const std::uint32_t zero[4]{};write(oit->counts,zero,sizeof(zero));
        commands->copyTexture(oit->depth,nvrhi::TextureSlice(),depth_,nvrhi::TextureSlice());
        if(rate_pass)commands->clearTextureUInt(oit->deep_flags,nvrhi::AllSubresources,0);
        frame.metrics.transparency_bytes=oit->bytes;frame.metrics.transparency_capacity=oit->capacity;
    }
    if(render_water && !cutout) {
        // Both passes retain the same sorted list; fragments crossing the plane select their own side.
        const float side=camera.position.y>=*lighting->water_height ? -1.f : 1.f;
        if(blended_once)light_constants.water_clip={*lighting->water_height,0,side,0};
        else light_constants.water_clip={*lighting->water_height,side,0,0};
        write(lighting_buffer_,&light_constants,sizeof(light_constants));
        if(blended_once) {
            // Set throughout with the switch off, so the far composite walks every list, as before 2026-12-03.
            commands->clearTextureUInt(oit->far_flags,nvrhi::AllSubresources,far_flags_ ? 0 : 1);
            fill_blended();resolve_blended(transparency_resolve_far,true);
        }
        else draw_blended(transparency_resolve_far);
        light_constants.water_clip={};
        write(lighting_buffer_,&light_constants,sizeof(light_constants));
        const auto water_start=stamp();begin_stage(water_surface);
        water_->surface(commands,scene_framebuffer,frame.lighting_binding,shadows_->receive_binding);
        // How much of it showed, for the planar reflection of the frames to come (water_showing above). The
        // surface itself will not do for the count: it paints the water out to the horizon, and the horizon
        // shows between any two buildings.
        ID3D12GraphicsCommandList* water_query=nullptr;const auto water_slot=UINT(&frame-frames_.data());
        if(water_visibility_ && water_query_ready())
            water_query=static_cast<ID3D12GraphicsCommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::D3D12_GraphicsCommandList));
        if(water_query) {
            water_query->BeginQuery(water_query_heap_.Get(),D3D12_QUERY_TYPE_OCCLUSION,water_slot);
            water_->showing(commands,scene_framebuffer,frame.lighting_binding,shadows_->receive_binding);
            water_query->EndQuery(water_query_heap_.Get(),D3D12_QUERY_TYPE_OCCLUSION,water_slot);
            water_query->ResolveQueryData(water_query_heap_.Get(),D3D12_QUERY_TYPE_OCCLUSION,water_slot,1,water_query_results_.Get(),water_slot*sizeof(std::uint64_t));
            water_query_frame_[water_slot]=submitted_+1;
        }
        end_stage(water_surface,water_start);
        // The clouds lie over the water and what is beyond it, behind the blended faces in front of it. From
        // under the water they show only through the surface, which has drawn what it shows.
        if(cloud_mode!=CloudMode::off && !underwater) {const auto cloud_start=stamp();begin_stage(cloud_composite);composite_clouds(commands,frame.lighting_binding);end_stage(cloud_composite,cloud_start);}
        if(blended_once)resolve_blended(transparency_resolve,false);
        else {
            light_constants.water_clip={*lighting->water_height,-side,0,0};
            write(lighting_buffer_,&light_constants,sizeof(light_constants));
            draw_blended(transparency_resolve);
            light_constants.water_clip={};
            write(lighting_buffer_,&light_constants,sizeof(light_constants));
        }
    } else {
        if(cloud_mode!=CloudMode::off && !cutout) {const auto cloud_start=stamp();begin_stage(cloud_composite);composite_clouds(commands,frame.lighting_binding);end_stage(cloud_composite,cloud_start);}
        draw_blended(transparency_resolve);
    }
    if(oit) {
        const auto slot=std::size_t(&frame-frames_.data());
        commands->copyBuffer(oit->readback[slot],0,oit->counts,0,16);oit->pending[slot]=true;oit->recorded[slot]=oit->layers;
        if(rate_pass) {
            const auto& size=oit->rate->getDesc();const std::uint32_t tile[4]{oit->rate_tile,0,0,0};
            commands->setComputeState(nvrhi::ComputeState().setPipeline(oit->rate_pipeline).addBindingSet(oit->rate_binding));
            commands->setPushConstants(tile,sizeof(tile));commands->dispatch(size.width,size.height);
            oit->rate_ready=true;
        }
    }
    if(opaque_rates) {
        // Tiles with skin in them stay per pixel (SkinShading::surface, its amount in alpha, cleared each frame it draws).
        auto* const skin_mask=skin ? skin->surface.Get() : white_texture_.Get();
        if(opaque_rates->skin!=skin_mask || !opaque_rates->binding) {
            opaque_rates->binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,hdr_scene_))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1,exposure_value_)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,skin_mask))
                .addItem(nvrhi::BindingSetItem::Texture_UAV(0,opaque_rates->rate)).addItem(nvrhi::BindingSetItem::PushConstants(0,16)),opaque_rates->layout);
            check(bool(opaque_rates->binding),"Opaque shading rate binding unavailable");
            opaque_rates->skin=skin_mask;
        }
        const auto& size=opaque_rates->rate->getDesc();
        const struct {std::uint32_t tile;float threshold;std::uint32_t skin,unused;} constants{opaque_rates->tile,shading_rate_threshold_,skin ? 1u : 0u,0};
        commands->setComputeState(nvrhi::ComputeState().setPipeline(opaque_rates->pipeline).addBindingSet(opaque_rates->binding));
        commands->setPushConstants(&constants,sizeof(constants));commands->dispatch(size.width,size.height);
        opaque_rates->ready=true;
    }
    if(skin) {light_constants.skin_amount.w=0;write(lighting_buffer_,&light_constants,sizeof(light_constants));}
    end_stage(prism::transparent,pass_start);
    // Script particles over the blended faces (renderer_particles.cpp), each dimmed by the blended fragments in front
    // of it. Under temporal antialiasing they are drawn once the image is resolved: never jittered, never in its history.
    // Photo mode's lens is the exception: it blurs the scene before the resolve, so they are drawn into it first, their
    // depth with the blended faces' for the lens to read.
    frame.metrics.particle_vertices=particles_.vertices.size();frame.metrics.particle_runs=particles_.runs.size();
    const bool particles=lighting && !cutout && !particles_.vertices.empty() && !particles_.runs.empty();
    const bool lens_particles=particles && taa && lens && oit;
    const bool particle_canvas=particles && taa && !lens_particles;
    // Motion blur writes the resolved image, blurred, into the particle canvas, which bloom and tone mapping then read.
    const bool blurred=taa && taa->blur && taa_history;
    const bool canvas=particle_canvas || blurred;
    if(particles && (!taa || lens_particles)) {
        const auto particles_start=stamp();begin_stage(prism::particle_draw);
        draw_particles(commands,frame.lighting_binding,relative_view_projection,hdr_framebuffer_,scene_width_,scene_height_,camera.position.y,
            oit ? oit->heads.Get() : nullptr,oit ? oit->nodes.Get() : nullptr,lens_particles ? oit->depth_framebuffer.Get() : nullptr);
        end_stage(prism::particle_draw,particles_start);
    }
    if(taa) {
        pass_start=stamp();begin_stage(taa_resolve);
        if(lens && oit) {
            const auto lens_start=stamp();begin_stage(prism::photo_depth_of_field);
            // Photo mode's lens, counted with the resolve (and on its own, nested). The circle of a point infinitely far away has the
            // radius f*f/(2*N*(s-f)) on the frame, 24 mm tall, for a focal length f, an f-number N and a focus at s.
            auto& dof=*depth_of_field_;
            if(dof.heads!=oit->heads.Get() || dof.nodes!=oit->nodes.Get() || dof.blended_depth!=oit->depth.Get()) {
                using Set=nvrhi::BindingSetItem;
                const auto level=[&](unsigned mip) {return nvrhi::TextureSubresourceSet(std::min(mip,dof.mips-1),1,0,1);};
                auto bindings=nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,hdr_scene_)).addItem(Set::Texture_SRV(1,depth_))
                    .addItem(Set::Texture_SRV(2,oit->depth)).addItem(Set::Texture_SRV(3,oit->heads)).addItem(Set::StructuredBuffer_SRV(4,oit->nodes))
                    .addItem(Set::PushConstants(0,sizeof(DepthOfField::Constants))).addItem(Set::Texture_UAV(0,dof.circle))
                    .addItem(Set::Texture_UAV(1+4*DepthOfField::levels,dof.tiles));
                // A scene too small for every level writes the last one more than once.
                for(unsigned i=0;i<DepthOfField::levels;++i)
                    bindings.addItem(Set::Texture_UAV(1+i,dof.rest,nvrhi::Format::UNKNOWN,level(i))).addItem(Set::Texture_UAV(1+DepthOfField::levels+i,dof.rest_more,nvrhi::Format::UNKNOWN,level(i)))
                        .addItem(Set::Texture_UAV(1+2*DepthOfField::levels+i,dof.front,nvrhi::Format::UNKNOWN,level(i))).addItem(Set::Texture_UAV(1+3*DepthOfField::levels+i,dof.front_cover,nvrhi::Format::UNKNOWN,level(i)));
                dof.setup_binding=device_->createBindingSet(bindings,dof.setup_layout);
                check(bool(dof.setup_binding),"Depth of field bindings unavailable");
                dof.heads=oit->heads.Get();dof.nodes=oit->nodes.Get();dof.blended_depth=oit->depth.Get();
            }
            const auto settings=bounded_depth_of_field_settings(lighting->depth_of_field);
            const float fov=is_finite(camera.fov) ? std::clamp(camera.fov,.02f,2.6f) : default_camera_fov;
            const float focal=.012f/std::tan(.5f*fov),focus=std::max(lens_focus,std::max(2*focal,.1f));
            const float scale_x=XMVectorGetX(projection.r[0]),scale_y=XMVectorGetY(projection.r[1]);
            const DepthOfField::Constants constants{scene_width_,scene_height_,XMVectorGetZ(projection.r[2]),XMVectorGetZ(projection.r[3]),
                {2/scale_x,-2/scale_y},{-1/scale_x,1/scale_y},focus,focal*focal*float(scene_height_)/(.048f*lens_aperture*(focus-focal)),
                std::clamp(settings.reach*.01f*float(scene_height_),1.f,64.f),unsigned(settings.samples),dof.sequence++%64,cutout ? 1u : 0u,1u,settings.crisp};
            commands->setComputeState(nvrhi::ComputeState().setPipeline(dof.setup).addBindingSet(dof.setup_binding));
            commands->setPushConstants(&constants,sizeof(constants));
            commands->dispatch((scene_width_+7)/8,(scene_height_+7)/8);
            commands->setComputeState(nvrhi::ComputeState().setPipeline(dof.spread).addBindingSet(dof.spread_binding));
            commands->setPushConstants(&constants,sizeof(constants));
            commands->dispatch(((scene_width_+7)/8+7)/8,((scene_height_+7)/8+7)/8);
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(dof.gather).setFramebuffer(dof.target)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(scene_width_),float(scene_height_)))).addBindingSet(dof.gather_binding));
            commands->setPushConstants(&constants,sizeof(constants));
            commands->draw(nvrhi::DrawArguments().setVertexCount(3));
            end_stage(prism::photo_depth_of_field,lens_start);
        }
        TemporalAA::Resolve parameters{scene_width_,scene_height_,unsigned(taa_history),XMVectorGetZ(projection.r[2]),XMVectorGetZ(projection.r[3]),jitter.x,jitter.y};
        auto sky_camera=camera;sky_camera.position={};
        const auto sky_projection=camera_view(sky_camera)*projection;
        if(taa_history)XMStoreFloat4x4(&parameters.sky_to_previous_clip,XMMatrixInverse(nullptr,sky_projection)*XMLoadFloat4x4(&taa->previous_sky_projection));
        XMStoreFloat4x4(&taa->previous_sky_projection,sky_projection);
        sky_to_previous_clip=parameters.sky_to_previous_clip;
        // With exact transparency the depth also holds blended faces that are opaque where drawn, and the
        // resolve reads each pixel's blended fragments to follow and weigh their motion.
        if(oit && !oit->temporal_resolve[0])
            for(unsigned i=0;i<2;++i)oit->temporal_resolve[i]=taa->bind_resolve(device_,hdr_scene_,oit->depth,i,oit->heads,oit->nodes);
        parameters.lists=oit ? 1u : 0u;parameters.output_width=width_;parameters.output_height=height_;parameters.matte=cutout ? (lens && oit ? 2u : 1u) : 0u;
        bool upscaled=false;
        if(upscale) {
            // DLSS writes the resolved image where the resolve would have, so what reads it after is unchanged.
            if(!dlss_inputs_)make_dlss_inputs();
            auto& in=*dlss_inputs_;
            nvrhi::ITexture* const scene_depth=oit ? oit->depth.Get() : depth_.Get();
            nvrhi::ITexture* const heads=oit ? oit->heads.Get() : taa->no_heads.Get();
            nvrhi::IBuffer* const nodes=oit ? oit->nodes.Get() : taa->no_nodes.Get();
            if(in.sources[0]!=scene_depth || in.sources[1]!=taa->motion.Get() || in.sources[2]!=heads || in.sources[3]!=nodes) {
                using Set=nvrhi::BindingSetItem;
                in.binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(Set::Texture_SRV(0,scene_depth)).addItem(Set::Texture_SRV(1,taa->motion))
                    .addItem(Set::Texture_SRV(2,heads)).addItem(Set::StructuredBuffer_SRV(3,nodes)).addItem(Set::StructuredBuffer_SRV(4,exposure_value_))
                    .addItem(Set::Texture_UAV(0,in.motion)).addItem(Set::Texture_UAV(1,in.depth)).addItem(Set::Texture_UAV(2,in.bias)).addItem(Set::Texture_UAV(3,in.exposure))
                    .addItem(Set::PushConstants(0,sizeof(DlssInputs::Parameters))),in.layout);
                check(bool(in.binding),"DLSS input bindings unavailable");
                in.sources[0]=scene_depth;in.sources[1]=taa->motion.Get();in.sources[2]=heads;in.sources[3]=nodes;
            }
            const DlssInputs::Parameters prepare{parameters.sky_to_previous_clip,scene_width_,scene_height_,taa_history ? 1u : 0u,oit ? 1u : 0u};
            commands->setComputeState(nvrhi::ComputeState().setPipeline(in.pipeline).addBindingSet(in.binding));
            commands->setPushConstants(&prepare,sizeof(prepare));
            commands->dispatch((scene_width_+7)/8,(scene_height_+7)/8);
            // NVIDIA's work is recorded into this frame's list from the states it is told; NVRHI then binds afresh.
            for(auto* texture:{hdr_scene_.Get(),in.motion.Get(),in.depth.Get(),in.bias.Get(),in.exposure.Get()})
                commands->setTextureState(texture,nvrhi::AllSubresources,nvrhi::ResourceStates::ShaderResource);
            commands->setTextureState(taa->history[taa->output],nvrhi::AllSubresources,nvrhi::ResourceStates::UnorderedAccess);
            commands->commitBarriers();
            const auto native=[](nvrhi::ITexture* texture) {return static_cast<ID3D12Resource*>(texture->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource).pointer);};
            const Dlss::Inputs inputs{static_cast<ID3D12GraphicsCommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::D3D12_GraphicsCommandList).pointer),
                native(hdr_scene_),native(in.depth),native(in.motion),native(in.bias),native(in.exposure),native(taa->history[taa->output]),
                scene_width_,scene_height_,width_,height_,jitter,!taa_history,float(is_finite(interval_ms) ? interval_ms : 0.)};
            upscaled=dlss_->evaluate(inputs);
            commands->clearState();
            if(upscaled && !dlss_drawn_)std::cout << "DLSS: " << dlss_->describe() << std::endl;
            if(!upscaled) {dlss_refused_=true;dlss_unavailable_=true;std::cout << "DLSS: NVIDIA's runtime refused the frame; temporal antialiasing from now on" << std::endl;}
        }
        if(!upscaled) {
            if(upscale)parameters.use_history=0; // the history is DLSS's
            commands->setComputeState(nvrhi::ComputeState().setPipeline(taa->resolve)
                .addBindingSet(oit ? oit->temporal_resolve[taa->output] : taa->resolve_bindings[taa->output]));
            commands->setPushConstants(&parameters,sizeof(parameters));
            commands->dispatch((width_+7)/8,(height_+7)/8);
        }
        dlss_drawn_=upscaled;
        if(taa->depth_upscale) {
            const XMFLOAT2 scale{float(scene_width_)/float(width_),float(scene_height_)/float(height_)};
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(taa->depth_upscale).setFramebuffer(taa->depth_target)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_)))).addBindingSet(taa->depth_binding));
            commands->setPushConstants(&scale,sizeof(scale));
            commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        }
        end_stage(taa_resolve,pass_start);
        if(blurred) {
            const auto blur_start=stamp();begin_stage(prism::motion_blur);
            auto& blur=*taa->blur;
            // The blur covers what moves while the shutter is open: each part's strength times a 60 fps frame, so its
            // length does not change with the frame rate. The interval is smoothed so frame time spikes do not pulse it.
            if(is_finite(interval_ms))motion_blur_interval_=std::lerp(motion_blur_interval_,std::clamp(interval_ms,4.,100.),.1);
            MotionBlurState::Constants constants{};
            const auto& eye=camera.position,&last_eye=taa->previous_camera.position;
            XMStoreFloat4x4(&constants.clip_to_previous,XMMatrixInverse(nullptr,relative_view_projection)*
                XMMatrixTranslation(eye.x-last_eye.x,eye.y-last_eye.y,eye.z-last_eye.z)*XMLoadFloat4x4(&taa->previous_view_projection));
            constants.sky_to_previous=sky_to_previous_clip;
            constants.scene_width=scene_width_;constants.scene_height=scene_height_;constants.output_width=width_;constants.output_height=height_;
            constants.jitter={jitter.x/float(scene_width_),jitter.y/float(scene_height_)};
            constants.projection_z=XMVectorGetZ(projection.r[2]);constants.projection_w=XMVectorGetZ(projection.r[3]);
            constants.scale=float(.5*(1000./60)/motion_blur_interval_);
            constants.camera=blur_settings.camera ? blur_settings.camera_strength : 0.f;constants.objects=blur_settings.objects ? blur_settings.object_strength : 0.f;
            constants.max_radius=float(2*blur.tile);constants.tile=blur.tile;constants.frame=blur.frame++;
            constants.glow_offset=constants.jitter;constants.tiles_x=blur.tiles_x;constants.tiles_y=blur.tiles_y;
            write(blur.constants,&constants,sizeof(constants));
            const auto dispatch=[&](nvrhi::IComputePipeline* pipeline,nvrhi::IBindingSet* binding,unsigned x,unsigned y) {
                commands->setComputeState(nvrhi::ComputeState().setPipeline(pipeline).addBindingSet(binding));
                commands->dispatch((x+7)/8,(y+7)/8);
            };
            dispatch(blur.prepare,blur.prepare_binding,scene_width_,scene_height_);
            dispatch(blur.rows_pass,blur.rows_binding,blur.tiles_x,scene_height_);
            dispatch(blur.columns,blur.columns_binding,blur.tiles_x,blur.tiles_y);
            dispatch(blur.spread,blur.spread_binding,blur.tiles_x,blur.tiles_y);
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(blur.gather).setFramebuffer(taa->canvas_framebuffer)
                .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
                .addBindingSet(blur.gather_binding[taa->output]));
            commands->draw(nvrhi::DrawArguments().setVertexCount(3));
            end_stage(prism::motion_blur,blur_start);
        }
        if(particle_canvas) {
            const auto particles_start=stamp();begin_stage(prism::particle_draw);
            // The resolved image, its alpha the scene's glow as bloom would have read it (bloom.hlsl, maskOffset).
            // Motion blur has put it there already.
            if(!blurred) {
                const XMFLOAT4 fill{jitter.x/float(scene_width_),jitter.y/float(scene_height_),1.f/float(width_),1.f/float(height_)};
                commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(taa->canvas_fill).setFramebuffer(taa->canvas_framebuffer)
                    .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
                    .addBindingSet(taa->canvas_fill_bindings[taa->output]));
                commands->setPushConstants(&fill,sizeof(fill));
                commands->draw(nvrhi::DrawArguments().setVertexCount(3));
            }
            draw_particles(commands,frame.lighting_binding,relative_view_projection,taa->canvas_framebuffer,width_,height_,camera.position.y,
                oit ? oit->heads.Get() : nullptr,oit ? oit->nodes.Get() : nullptr);
            end_stage(prism::particle_draw,particles_start);
        }
    }
    if (lighting) {
        pass_start=stamp();begin_stage(tone_map);
        const bool automatic=lighting->automatic_exposure;
        // A cut-out avatar keeps the exposure the whole scene last set: alone over black it would meter far too dark.
        const bool held=cutout && exposure_initialized_;
        const bool reset=!held && (!exposure_initialized_ || exposure_epoch_!=lighting->epoch || exposure_automatic_!=automatic);
        if(held) {
        } else if(automatic) {
            // SL's bounds: 1/(2*sqrt(gamma)) to 2*sqrt(gamma) for a PBR-era sky, fixed at 1 for a classic one.
            // Without a sky's own values, Deterministic Midday 2's (gamma 1).
            const auto& sky=lighting->environment.atmosphere;
            const float low=sky.enabled ? sky.exposure_min : .5f,high=sky.enabled ? sky.exposure_max : 2.f;
            const XMFLOAT4 parameters{float(is_finite(interval_ms) ? std::clamp(interval_ms*.001,0.,.25) : 0.),low,high,float(reset)};
            const auto exposure_start=stamp();begin_stage(prism::exposure_meter);
            // Second Life meters its forward-drawn water as what lies behind it (exposure.hlsl), so where the water
            // surface was drawn the meter reads the depth from before it: WaterRenderer's copy.
            nvrhi::IBindingSet* meter_binding=exposure_binding_;
            if (render_water && !cutout) {
                auto* before=water_->scene_depth();
                if (exposure_water_depth_!=before) {
                    exposure_water_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,hdr_scene_))
                        .addItem(nvrhi::BindingSetItem::Texture_SRV(1,before)).addItem(nvrhi::BindingSetItem::Sampler(0,exposure_sampler_))
                        .addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(0,exposure_luminance_)).addItem(nvrhi::BindingSetItem::StructuredBuffer_UAV(1,exposure_value_))
                        .addItem(nvrhi::BindingSetItem::PushConstants(0,16)),exposure_layout_);
                    check(bool(exposure_water_binding_),"exposure binding creation failed");
                    exposure_water_depth_=before;
                }
                meter_binding=exposure_water_binding_;
            }
            commands->setComputeState(nvrhi::ComputeState().setPipeline(exposure_meter_).addBindingSet(meter_binding));
            commands->setPushConstants(&parameters,sizeof(parameters));commands->dispatch(16,16);
            commands->setBufferState(exposure_luminance_,nvrhi::ResourceStates::UnorderedAccess);
            commands->setComputeState(nvrhi::ComputeState().setPipeline(exposure_adapt_).addBindingSet(exposure_binding_));
            commands->setPushConstants(&parameters,sizeof(parameters));commands->dispatch(1);
            end_stage(prism::exposure_meter,exposure_start);
        } else if(reset) {
            const float fixed=1;write(exposure_value_,&fixed,sizeof(fixed));
        }
        if(!held) {exposure_initialized_=true;exposure_epoch_=lighting->epoch;exposure_automatic_=automatic;}
        {
            // SL shows a pre-PBR sky, and one with no probe ambiance, without the tone curve; otherwise Hill ACES
            // at 70% (pipeline.cpp, legacy_gamma and getTonemapMix).
            const auto& sky=lighting->environment.atmosphere;
            const float mix=sky.enabled && (sky.classic || sky.legacy_gamma) ? 0.f : .7f;write(exposure_value_,&mix,sizeof(mix),4);
        }
        {
            // Face glow always feeds the pyramid; bright areas only when enabled. Nested in tone_map.
            const auto bloom_start=stamp();begin_stage(prism::bloom);
            const auto settings=bounded_bloom_settings(lighting->bloom);
            const auto& levels=bloom_->levels;
            // Under temporal antialiasing the colour is the resolved image and the glow amounts are this frame's jittered ones.
            // The particle canvas has the glow at the window's size already.
            const bool jittered=taa && !canvas;
            Bloom::Parameters parameters{{1.f/float(width_),1.f/float(height_)},{},{jittered ? jitter.x/float(scene_width_) : 0.f,jittered ? jitter.y/float(scene_height_) : 0.f},
                settings.glow,settings.automatic ? settings.strength : 0.f,settings.threshold,std::lerp(.3f,.95f,settings.spread)};
            const auto pass=[&](nvrhi::IGraphicsPipeline* pipeline,const Bloom::Level& target,nvrhi::IBindingSet* source) {
                parameters.target={1.f/float(target.width),1.f/float(target.height)};
                commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(pipeline).setFramebuffer(target.target)
                    .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(target.width),float(target.height))))
                    .addBindingSet(source));
                commands->setPushConstants(&parameters,sizeof(parameters));
                commands->draw(nvrhi::DrawArguments().setVertexCount(3));
            };
            pass(bloom_->prefilter,levels[0],taa ? (canvas ? taa->canvas_bloom.Get() : taa->bloom_bindings[taa->output].Get()) : bloom_->scene.Get());
            for(std::size_t i=1;i<levels.size();++i) {
                parameters.texel={1.f/float(levels[i-1].width),1.f/float(levels[i-1].height)};
                pass(bloom_->down,levels[i],levels[i-1].source);
            }
            for(std::size_t i=levels.size()-1;i-->0;) {
                parameters.texel={1.f/float(levels[i+1].width),1.f/float(levels[i+1].height)};
                pass(bloom_->up,levels[i],levels[i+1].source);
            }
            if(!cutout && !(lighting->water_height && camera.position.y<*lighting->water_height))
                draw_sun_flare(commands,*lighting,relative_view_projection,projection,oit ? oit->depth.Get() : depth_.Get());
            end_stage(prism::bloom,bloom_start);
        }
        const auto state=nvrhi::GraphicsState().setPipeline(taa ? taa->tone : tone_pipeline_).setFramebuffer(resolved_framebuffer)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
            .addBindingSet(taa ? (canvas ? taa->canvas_tone : taa->tone_bindings[taa->output]) : tone_binding_);
        commands->setGraphicsState(state);
        ToneConstants constants{};
        {
            // With the sharpening, the grid behind a cut-out avatar: the size of its squares, negative on the frame that
            // is saved, which leaves the avatar's own colour and its cover as alpha (tonemap.hlsl, checker). Then photo
            // mode's look.
            const float square=float(std::max(8u,height_/90));
            const auto grade=photo_grade_.load(std::memory_order_relaxed);
            // So does its gamma curve on the picture (postDeferredTonemap.glsl, legacyGamma).
            const auto& sky=lighting->environment.atmosphere;
            const float sky_gamma=sky.enabled && sky.legacy_gamma && std::isfinite(sky.gamma) ? std::clamp(sky.gamma,.01f,20.f) : 1.f;
            constants={taa && is_finite(lighting->sharpen) ? std::clamp(lighting->sharpen,0.f,1.f) : 0.f,
                taa && cutout ? (capture && capture_scene_only ? -square : square) : 0.f,
                grade.brightness,grade.contrast,grade.gamma,grade.saturation,grade.sepia,grade.neutral() ? 0u : 1u,sky_gamma,
                hdr_output_ ? std::max(hdr_peak_/hdr_paper_white_,1.01f) : 0.f,grade.aberration,grade.vignette,grade.frame_x,grade.frame_y,
                grade.highlights,grade.shadows,white_balance(grade.temperature,grade.tint),grade.grain,grain_seed_++%1024};
            commands->setPushConstants(&constants,sizeof(constants));
        }
        commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        // HDR output: the light past white, from the tone pass's own inputs; none behind photo mode's cut-out avatar.
        if(hdr_output_) {
            auto& output=*hdr_output_;
            output.excess_written=!(taa && cutout);
            if(output.excess_written) {
                if(taa && output.taa_layout!=taa->tone_layout.Get()) {
                    auto desc=taa->tone->getDesc();desc.setPixelShader(output.excess_shader);
                    output.excess_taa=device_->createGraphicsPipeline(desc,output.excess_target->getFramebufferInfo());
                    check(bool(output.excess_taa),"HDR excess pipeline unavailable");
                    output.taa_layout=taa->tone_layout.Get();
                }
                commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(taa ? output.excess_taa : output.excess_plain).setFramebuffer(output.excess_target)
                    .setViewport(state.viewport).addBindingSet(state.bindings[0]));
                commands->setPushConstants(&constants,sizeof(constants));
                commands->draw(nvrhi::DrawArguments().setVertexCount(3));
            }
        }
        end_stage(tone_map,pass_start);
    } else {exposure_initialized_=false;if(hdr_output_)hdr_output_->excess_written=false;}
    // RLV's vision spheres: part of the scene, so before what is drawn over it and before frame generation takes it.
    if(vision.sphere_count)draw_vision(commands,resolved_target,vision,relative_view_projection,camera,jitter,taa!=nullptr,
        oit ? oit->heads.Get() : nullptr,oit ? oit->nodes.Get() : nullptr);
    // Frame generation takes the finished scene before what is drawn over it: build handles, the selection outline and
    // HUD objects then differ from the back buffer as the interface does, and are kept from being warped as it is.
    const bool generate=(frame_generation_on_ || (dlssg_frames_ && !dlssg_closing_)) && taa && ui && lighting;
    if(generate) {
        if(!frame_generation_targets_ || frame_generation_targets_->source!=taa->motion.Get())make_frame_generation_targets(taa->motion);
        auto& targets=*frame_generation_targets_;
        if(hdr_output_) {
            auto& output=*hdr_output_;
            if(output.hudless!=targets.hudless.Get()) {
                output.hudless_target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(targets.hudless));output.hudless=targets.hudless.Get();
            }
            if(output.scene_source!=ui_scene_.Get()) {output.scene=output.bind(device_,ui_scene_);output.scene_source=ui_scene_.Get();}
            draw_hdr_output(commands,output.hudless_target,output.scene,output.excess_written);
        } else commands->copyTexture(targets.hudless,nvrhi::TextureSlice(),ui_scene_,nvrhi::TextureSlice());
        const FrameGenerationTargets::Parameters parameters{sky_to_previous_clip,scene_width_,scene_height_,taa_history ? 1u : 0u,0};
        commands->setComputeState(nvrhi::ComputeState().setPipeline(targets.pipeline).addBindingSet(targets.binding));
        commands->setPushConstants(&parameters,sizeof(parameters));
        commands->dispatch((scene_width_+7)/8,(scene_height_+7)/8);
    }
    if(selection_.root) {
        bool present=false;
        for(std::size_t i=0;i<instances.size();++i)present|=instances[i].selection==selection_;
        if(!present)clear_selection();
    }
    if(selection_pixel_) {
        const auto [x,y]=*selection_pixel_;
        if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)clear_selection();
    }
    if(!selection_.root)arrival_key_={}; // so selecting the same object again plays its arrival again
    // Whether an object is outlined with the selection. The other selected objects (Shift+click) are outlined whole, or the
    // one prim picked in each (`more`); the selection may be narrowed to the picked faces' prims (`by_face`), or to one prim.
    struct Outlined {bool drawn=false,more=false,by_face=false;};
    const auto outlined=[&](const auto& instance) {
        Outlined result;
        result.more=instance.selection.root && instance.selection!=selection_ &&
            std::ranges::any_of(std::ranges::equal_range(more_selected_,instance.selection.root,{},[](const Selected& s){return s.key.root;}),
                [&](const Selected& s){return s.key==instance.selection && (!s.part || s.part==instance.id);});
        if(!result.more && (!selection_.root || instance.selection!=selection_))return result;
        result.by_face=!result.more && !outline_faces_.empty();
        if(result.by_face && std::none_of(outline_faces_.begin(),outline_faces_.end(),[&](const auto& f){return f.first==instance.id;}))return result;
        result.drawn=result.more || result.by_face || !outline_part_ || instance.id==outline_part_;
        return result;
    };
    const bool outline_hidden=std::exchange(outline_hidden_,false);
    if(selection_pixel_ || ((selection_.root || !more_selected_.empty()) && !outline_hidden)) {
        prepare_selection();
        nvrhi::Rect outline_bounds(int(width_),0,int(height_),0);
        if(!selection_pixel_)scratch.batch_projection.clear(view_projection);
        commands->clearTextureUInt(selection_mask_,nvrhi::AllSubresources,0);
        commands->clearDepthStencilTexture(selection_depth_,nvrhi::AllSubresources,true,1.f,false,0);
        // The selection's arrival plays when what is outlined becomes something else; its bounds are the outlined prims'.
        if(!selection_pixel_) {
            if(selection_.root && (selection_!=arrival_key_ || outline_part_!=arrival_part_ || outline_faces_.size()!=arrival_faces_))
            {
                arrival_start_=std::chrono::steady_clock::now();
                POINT cursor{};arrival_pixel_={-1,-1};
                if(window_ && GetCursorPos(&cursor) && ScreenToClient(window_,&cursor))arrival_pixel_={float(cursor.x),float(cursor.y)};
            }
            arrival_key_=selection_;arrival_part_=outline_part_;arrival_faces_=outline_faces_.size();
        }
        XMFLOAT3 arrival_low{1e30f,1e30f,1e30f},arrival_high{-1e30f,-1e30f,-1e30f};
        for(std::size_t i=0;i<instances.size();++i) {
            const auto& instance=instances[i];const auto& object=prepared[i];
            if(!object.valid || !object.main_visible || instance.hud || (!selection_pixel_ && out_of_sight(object.sphere)))continue; // to a click it is still in the way
            if(selection_pixel_ && instance.probe && !show_transparent_)continue;
            const auto outline=selection_pixel_ ? Outlined{} : outlined(instance);
            const bool more=outline.more,by_face=outline.by_face;
            if(!selection_pixel_ && !outline.drawn)continue;
            if(!more && !selection_pixel_) {
                const auto& s=object.sphere;
                arrival_low={std::min(arrival_low.x,s.x-s.w),std::min(arrival_low.y,s.y-s.w),std::min(arrival_low.z,s.z-s.w)};
                arrival_high={std::max(arrival_high.x,s.x+s.w),std::max(arrival_high.y,s.y+s.w),std::max(arrival_high.z,s.z+s.w)};
            }
            if(!selection_pixel_) {
                const auto bounds=scratch.batch_projection.project(object.sphere);
                const int extent=int(OcclusionBuffer::extent);
                if(!bounds.valid)outline_bounds=nvrhi::Rect(int(width_),int(height_));
                else {
                    // As far out as the outline reaches while the selection arrives (selection_outline.hlsl).
                    outline_bounds.minX=std::min(outline_bounds.minX,std::max(0,bounds.x0*int(width_)/extent-9));
                    outline_bounds.minY=std::min(outline_bounds.minY,std::max(0,bounds.y0*int(height_)/extent-9));
                    outline_bounds.maxX=std::max(outline_bounds.maxX,std::min(int(width_),(bounds.x1+1)*int(width_)/extent+10));
                    outline_bounds.maxY=std::max(outline_bounds.maxY,std::min(int(height_),(bounds.y1+1)*int(height_)/extent+10));
                }
            }
            const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
            const auto local_id=instance.selection_object ? instance.selection_object : instance.id;
            const auto token=std::uint32_t(i+1) | (!selection_pixel_ && local_id==selection_.root ? 0x80000000u : 0u);
            for(std::size_t f=0;f<mesh.sections.size();++f) {
                const auto& section=mesh.sections[f];const auto& material=f<instance.faces.size() ? instance.faces[f] : default_material;
                if(!section.index_count || material.hidden)continue;
                if(by_face && std::none_of(outline_faces_.begin(),outline_faces_.end(),[&](const auto& p){return p.first==instance.id && p.second==f;}))continue;
                const Draw draw{&instance,&mesh,&section,&material,0,0,0,std::uint32_t(i)};
                draw_face(draw,false,nullptr,0,0,token);
            }
        }
        if(!selection_pixel_ && outline_bounds.minX<outline_bounds.maxX && outline_bounds.minY<outline_bounds.maxY) {
            const auto target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(resolved_framebuffer->getDesc().colorAttachments[0]));
            check(bool(target),"selection outline target unavailable");
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(outline_pipeline_).setFramebuffer(target)
                .setViewport(nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(width_),float(height_))).addScissorRect(outline_bounds))
                .addBindingSet(outline_binding_));
            struct {XMFLOAT4X4 unproject;XMFLOAT4 sphere,arrival,origin,sight;} constants{};
            if(vision.sight!=std::numeric_limits<float>::infinity())constants.sight={vision.head.x-camera.position.x,vision.head.y-camera.position.y,
                vision.head.z-camera.position.z,std::max(vision.sight,.001f)};
            constants.origin={arrival_pixel_[0],arrival_pixel_[1],0,0};
            XMStoreFloat4x4(&constants.unproject,XMMatrixInverse(nullptr,relative_view_projection));
            const auto now=std::chrono::steady_clock::now();
            const float progress=std::chrono::duration<float>(now-arrival_start_).count()/.8f;
            constants.arrival={std::min(progress,2.f),std::chrono::duration<float>(now.time_since_epoch()%std::chrono::seconds(600)).count(),
                               float(width_)*.5f,float(height_)*.5f};
            if(arrival_low.x<=arrival_high.x) {
                const XMFLOAT3 middle{(arrival_low.x+arrival_high.x)*.5f-camera.position.x,(arrival_low.y+arrival_high.y)*.5f-camera.position.y,
                                      (arrival_low.z+arrival_high.z)*.5f-camera.position.z};
                const float dx=arrival_high.x-arrival_low.x,dy=arrival_high.y-arrival_low.y,dz=arrival_high.z-arrival_low.z;
                constants.sphere={middle.x,middle.y,middle.z,.5f*std::sqrt(dx*dx+dy*dy+dz*dz)};
                const auto clip=XMVector3TransformCoord(XMLoadFloat3(&middle),relative_view_projection);
                constants.arrival.z=(XMVectorGetX(clip)*.5f+.5f)*float(width_);constants.arrival.w=(.5f-XMVectorGetY(clip)*.5f)*float(height_);
            } else constants.arrival.x=2;
            if(arrival_pixel_[0]>=0){constants.arrival.z=arrival_pixel_[0];constants.arrival.w=arrival_pixel_[1];}
            commands->setPushConstants(&constants,sizeof(constants));
            commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        }
    }
    if(!overlay_.empty())draw_overlay(commands,resolved_framebuffer,relative_view_projection,camera);
    auto& pointer=world_pointer_;
    const auto hover_pixel=std::exchange(pointer.hover_pixel,std::nullopt);
    const auto pointer_now=Clock::now();
    bool pointer_submitted=false;
    const bool camera_pick=bool(pointer.camera_pixel);
    // An older request still being read back: wait for it, or leave the pick for the next frame.
    if(camera_pick)poll_world_pointer(pointer_wait_);
    if(!pointer.pending && (camera_pick || pointer.click_pixel || (hover_pixel && pointer_now-pointer.hover_started>=std::chrono::milliseconds(33)))) {
        const bool click=!camera_pick && bool(pointer.click_pixel);
        const bool any_face=click && std::exchange(pointer.click_any,false);
        const bool worn=click && std::exchange(pointer.click_worn,false);
        const auto pickable=[&](const Instance& instance) {
            return instance.touchable || instance.commerce_click || (!click && !camera_pick && instance.sit_click && !instance.click_ignore) || (any_face && !instance.avatar && !instance.hud) ||
                   (any_face && worn && instance.avatar && instance.avatar_self && !instance.hud && instance.selection.root);
        };
        const auto pixel=camera_pick ? *std::exchange(pointer.camera_pixel,std::nullopt) : click ? *std::exchange(pointer.click_pixel,std::nullopt) : *hover_pixel;
        const bool surface=camera_pick && std::exchange(pointer.camera_surface,false);
        const auto skip=surface ? std::exchange(pointer.camera_skip,{}) : std::vector<SceneId>{};
        const auto [x,y]=pixel;
        if(!click && !camera_pick)pointer.hover_started=pointer_now;
        if(x>=0 && y>=0 && unsigned(x)<width_ && unsigned(y)<height_) {
            const float ndc_x=(float(x)+.5f)*2.f/float(width_)-1.f;
            const float ndc_y=1.f-(float(y)+.5f)*2.f/float(height_);
            const ViewFrustum pixel_frustum(view_projection*XMMatrixTranslation(-ndc_x,-ndc_y,0)*
                XMMatrixScaling(float(width_),float(height_),1));
            const auto candidate=[&](std::size_t i) {
                const auto& object=prepared[i];
                if(surface && (instances[i].avatar || instances[i].hud || std::binary_search(skip.begin(),skip.end(),instances[i].id)))return false;
                if(!camera_pick && !any_face && instances[i].click_ignore)return false; // games layer these over their boards
                return object.valid && object.main_visible && pixel_frustum.intersects(object.sphere);
            };
            bool has_touchable=camera_pick;
            for(std::size_t i=0;i<instances.size() && !has_touchable;++i)
                has_touchable=pickable(instances[i]) && candidate(i) && !out_of_sight(prepared[i].sphere);
            if(has_touchable) {
                prepare_world_pointer();
                pointer.sample_pixel=pixel;pointer.camera=camera;pointer.click=click;pointer.camera_pick=camera_pick;
                pointer.submitted_serial=pointer.camera_serial;pointer.surface=surface;
                pointer.faces.clear();pointer.focus_objects.clear();
                commands->clearTextureUInt(pointer.sample,nvrhi::AllSubresources,0);
                commands->clearTextureUInt(pointer.normal,nvrhi::AllSubresources,0);
                commands->clearDepthStencilTexture(pointer.depth,nvrhi::AllSubresources,true,1.f,false,0);
                for(std::size_t i=0;i<instances.size();++i) {
                    if(!candidate(i))continue;
                    const auto& instance=instances[i];
                    const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
                    std::uint32_t object_token=UINT32_MAX;
                    if(camera_pick) {
                        const CameraAnchor anchor=instance.avatar ? CameraAnchor{instance.avatar,0} :
                            CameraAnchor{instance.focus_lifetime ? instance.id : 0,instance.focus_lifetime};
                        pointer.focus_objects.push_back({{},instance.avatar ? instance.avatar_root : instance.position,anchor});
                        object_token=std::uint32_t(pointer.focus_objects.size());
                    }
                    for(std::size_t f=0;f<mesh.sections.size();++f) {
                        const auto& section=mesh.sections[f];
                        const auto& material=f<instance.faces.size() ? instance.faces[f] : default_material;
                        if(!section.index_count || material.hidden)continue;
                        auto token=object_token;
                        // As in the reference viewer, an object that answers a click (touch, buy, pay) takes it on a fully
                        // transparent face too: a vendor's unseen click target. One that answers none lets it through.
                        const bool unseen=!camera_pick && (instance.touchable || instance.commerce_click) &&
                            (material.surface ? material.surface->base_color[3] : material.color.w)<=0;
                        if(!camera_pick && pickable(instance) && f<=255) {
                            WorldTouchPick hit{instance.id,instance.render_identity,{},instance.commerce_click ? WorldHover::commerce : instance.sit_click ? WorldHover::sit : WorldHover::touch};
                            hit.surface.face=std::int32_t(f);
                            pointer.faces.push_back(hit);
                            token=std::uint32_t(pointer.faces.size());
                        }
                        const Draw draw{&instance,&mesh,&section,&material,0,0,0,std::uint32_t(i)};
                        draw_face(draw,false,nullptr,0,0,token,unseen ? 2u : 1u);
                    }
                }
                commands->copyTexture(pointer.readback,nvrhi::TextureSlice(),pointer.sample,nvrhi::TextureSlice());
                if(surface)commands->copyTexture(pointer.normal_readback,nvrhi::TextureSlice(),pointer.normal,nvrhi::TextureSlice());
                pointer_submitted=true;
            } else if(!click) {
                pointer.completed_pixel=pixel;pointer.hover_action=WorldHover::none;pointer.hover_completed=pointer_now;
            }
        }
    }
    // RLV's overlay: over the world and what is drawn on it, under the HUDs.
    if(vision.overlay_count)draw_vision_overlays(commands,resolved_target,vision);
    if(!hud_opaque.empty() || !hud_transparent.empty()) {
        hud_framebuffer=prepare_hud(resolved_framebuffer,hud_layouts());
        if(indirect_slot) {
            if(!indirect_->hud_pipeline) make_retained_hud(hud_framebuffer);
            retained_view({},XMLoadFloat4x4(&hud_projection)); // HUD placements are already in the HUD's own space
        }
        commands->clearDepthStencilTexture(attachment_hud.depth,nvrhi::AllSubresources,true,1.f,false,0);
        commands->clearTextureUInt(attachment_hud.picks,nvrhi::AllSubresources,0);
        const auto draw_hud=[&](const Draw& draw,bool blend) {
            attachment_hud.records.push_back({draw.instance->id,unsigned(draw.section-draw.mesh->sections.data())});
            draw_face(draw,blend,nullptr,std::uint32_t(attachment_hud.records.size()));
        };
        for(const auto& draw:hud_opaque)draw_hud(draw,false);
        std::stable_sort(hud_transparent.begin(),hud_transparent.end(),[](const auto& a,const auto& b){return a.depth>b.depth;});
        for(const auto& draw:hud_transparent)draw_hud(draw,true);
        attachment_hud.valid=true;
        // Selected HUD objects are outlined as those in the world are, against the HUD's own depth. (The world's outline is
        // done with the mask by now.) Not the arrival's light, which works in the world's space.
        nvrhi::Rect hud_bounds(int(width_),0,int(height_),0);
        if(!selection_pixel_ && !outline_hidden && (selection_.root || !more_selected_.empty()))for(std::size_t i=0;i<instances.size();++i) {
            const auto& instance=instances[i];const auto& object=prepared[i];
            if(!instance.hud || !object.valid || !object.hud_visible)continue;
            const auto outline=outlined(instance);
            if(!outline.drawn)continue;
            if(hud_bounds.minX>=hud_bounds.maxX) {
                prepare_selection();
                commands->clearTextureUInt(selection_mask_,nvrhi::AllSubresources,0);
                commands->clearDepthStencilTexture(selection_depth_,nvrhi::AllSubresources,true,1.f,false,0);
            }
            // Orthographic: the sphere's box on the screen, and as far out as the outline reaches.
            const auto& s=object.sphere;const auto clip=XMLoadFloat4x4(&hud_projection);
            const auto low=XMVector3TransformCoord(XMVectorSet(s.x,s.y-s.w,s.z-s.w,1),clip),high=XMVector3TransformCoord(XMVectorSet(s.x,s.y+s.w,s.z+s.w,1),clip);
            const auto across=[&](auto value){return std::clamp((XMVectorGetX(value)*.5f+.5f)*float(width_),-16.f,float(width_)+16.f);};
            const auto down=[&](auto value){return std::clamp((.5f-XMVectorGetY(value)*.5f)*float(height_),-16.f,float(height_)+16.f);};
            hud_bounds.minX=std::min(hud_bounds.minX,std::max(0,int(std::min(across(low),across(high)))-7));
            hud_bounds.maxX=std::max(hud_bounds.maxX,std::min(int(width_),int(std::max(across(low),across(high)))+8));
            hud_bounds.minY=std::min(hud_bounds.minY,std::max(0,int(std::min(down(low),down(high)))-7));
            hud_bounds.maxY=std::max(hud_bounds.maxY,std::min(int(height_),int(std::max(down(low),down(high)))+8));
            const auto& mesh=*meshes_[std::uint32_t(instance.mesh)].mesh;
            const auto local_id=instance.selection_object ? instance.selection_object : instance.id;
            const auto token=std::uint32_t(i+1) | (local_id==selection_.root ? 0x80000000u : 0u);
            for(std::size_t f=0;f<mesh.sections.size();++f) {
                const auto& section=mesh.sections[f];const auto& material=f<instance.faces.size() ? instance.faces[f] : default_material;
                if(!section.index_count || material.hidden)continue;
                if(outline.by_face && std::none_of(outline_faces_.begin(),outline_faces_.end(),[&](const auto& p){return p.first==instance.id && p.second==f;}))continue;
                draw_face(Draw{&instance,&mesh,&section,&material,0,0,0,std::uint32_t(i)},false,nullptr,0,0,token);
            }
        }
        if(hud_bounds.minX<hud_bounds.maxX && hud_bounds.minY<hud_bounds.maxY) {
            if(!hud_outline_binding_ || hud_outline_depth_!=attachment_hud.depth.Get()) {
                hud_outline_depth_=attachment_hud.depth.Get();
                hud_outline_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,selection_mask_))
                    .addItem(nvrhi::BindingSetItem::Texture_SRV(1,selection_depth_)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,attachment_hud.depth))
                    .addItem(nvrhi::BindingSetItem::PushConstants(0,128)),outline_layout_);
                check(bool(hud_outline_binding_),"HUD outline binding unavailable");
            }
            const auto target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(resolved_framebuffer->getDesc().colorAttachments[0]));
            check(bool(target),"HUD outline target unavailable");
            commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(outline_pipeline_).setFramebuffer(target)
                .setViewport(nvrhi::ViewportState().addViewport(nvrhi::Viewport(float(width_),float(height_))).addScissorRect(hud_bounds))
                .addBindingSet(hud_outline_binding_));
            struct {XMFLOAT4X4 unproject;XMFLOAT4 sphere,arrival,origin,sight;} constants{};
            constants.arrival.x=2; // done
            commands->setPushConstants(&constants,sizeof(constants));
            commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        }
        // A HUD object's build handles, over the HUD and dimmed where a HUD prim is in front of them. Zoomed out, the
        // screen's edges are outlined in front of everything, so a HUD object moved off the screen can be brought back.
        const auto* hud_lines=&hud_overlay_;std::vector<build::OverlayVertex> framed;
        if(const auto& screen=attachment_hud.view;screen.zoom<.98f) {
            framed=hud_overlay_;
            // HUD space is Y up, Z right; the screen spans Y -0.5..0.5. Bars one pixel wide, just outside it.
            const float x=screen.near_depth+.001f,t=1/(screen.zoom*height_),h=.5f,w=.5f*screen.aspect();
            const auto bar=[&](float y0,float z0,float y1,float z1) {
                const build::OverlayVertex a{{x,y0,z0},~0u},b{{x,y0,z1},~0u},c{{x,y1,z1},~0u},d{{x,y1,z0},~0u};
                framed.insert(framed.end(),{a,b,c,a,c,d});
            };
            bar(h,-w-t,h+t,w+t);bar(-h-t,-w-t,-h,w+t);bar(-h,-w-t,h,-w);bar(-h,w,h,w+t);
            hud_lines=&framed;
        }
        if(!hud_lines->empty()) {
            // The pipeline first: it makes the layout the binding below is built from, and nothing else has made it when
            // a HUD object is the first thing edited.
            const auto target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(resolved_framebuffer->getDesc().colorAttachments[0]));
            check(bool(target),"HUD overlay target unavailable");
            prepare_overlay(target);
            if(!hud_overlay_binding_ || hud_overlay_depth_!=attachment_hud.depth.Get()) {
                hud_overlay_depth_=attachment_hud.depth.Get();
                hud_overlay_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,attachment_hud.depth))
                    .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(XMFLOAT4X4))),overlay_layout_);
                check(bool(hud_overlay_binding_),"HUD overlay binding unavailable");
            }
            draw_overlay_vertices(commands,target,XMLoadFloat4x4(&hud_projection),{},*hud_lines,hud_overlay_binding_,hud_overlay_buffer_,hud_overlay_capacity_);
        }
    }
    if (timed) commands->endTimerQuery(frame.timer);
    // The application thread may be updating the interface's layout for this frame beside the draw
    // (Ui::update_layout); it holds this until it has.
    std::unique_lock<std::mutex> ui_lock;
    if (ui) {ui_lock=std::unique_lock(ui->frame_mutex());frame.metrics.ui_update_ms=ui->update_ms();}
    if (hud) ui->record_render_stats({
        .draws=frame.metrics.main_direct_draws+frame.metrics.indirect_candidates,
        .occluded_draws=frame.metrics.occlusion_culled_draws,.occluded_objects=frame.metrics.occlusion_culled_instances,
        .triangles=frame.metrics.candidate_triangles,.valid=true,.occlusion_enabled=occlusion_enabled_,.indirect=indexed_indirect_});
    if (ui) {
        pass_start=stamp();begin_stage(ui_copy);
        commands->copyTexture(backbuffers_[back],nvrhi::TextureSlice(),ui_scene_,nvrhi::TextureSlice());
        end_stage(ui_copy,pass_start);
        if (diagnostics) commands->beginMarker("ui");
        if (timed) commands->beginTimerQuery(frame.ui_timer);
        const auto ui_start=stamp();
        ui->set_depth_hit_test([this](int x,int y,float depth){return depth_visible(x,y,depth);});
        // Nameplates and hover text fade behind the blended faces in front of them, as particles do.
        if(oit) {
            const auto& lists=oit->heads->getDesc();
            ui->set_world_lists(oit->heads,oit->nodes,{XMVectorGetX(projection.r[0]),XMVectorGetY(projection.r[1]),XMVectorGetZ(projection.r[2]),XMVectorGetZ(projection.r[3])},
                {float(lists.width)/float(width_),float(lists.height)/float(height_)});
        }
        frame.blur_used = ui->render(commands,framebuffers_[back],ui_scene_,diagnostics ? frame.blur_timer.Get() : nullptr,width_,height_,detailed);
        if (detailed) {
            frame.metrics.ui_record_ms=milliseconds(ui_start,Clock::now());
            const auto& update=ui->update_timings();
            frame.metrics.ui_session_ms=update.session;frame.metrics.ui_controls_ms=update.controls;
            frame.metrics.ui_inventory_ms=update.inventory;frame.metrics.ui_watch_ms=update.watch;frame.metrics.ui_context_ms=update.context;
            frame.metrics.ui_geometry_upload_ms=ui->geometry_upload_ms();
            frame.metrics.ui_geometry_allocations=ui->geometry_allocations();
            frame.metrics.ui_geometry_reuses=ui->geometry_reuses();
            frame.metrics.ui_geometry_pool_bytes=ui->geometry_pool_bytes();
        }
        frame.metrics.ui_draws = ui->draws();
        frame.metrics.ui_scene_bytes = std::uint64_t(width_)*height_*4;
        frame.metrics.ui_blur_bytes = ui->blur_bytes();
        if (timed) commands->endTimerQuery(frame.ui_timer);
        if (diagnostics) commands->endMarker();
    }
    const std::uint64_t ui_upload_bytes=ui ? ui->geometry_upload_bytes() : 0;
    if (ui_lock.owns_lock()) ui_lock.unlock();
    if (timed) commands->endTimerQuery(frame.renderer_timer);
    nvrhi::StagingTextureHandle staging;
    if (capture) {
        auto desc = nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::RGBA8_UNORM);
        staging = device_->createStagingTexture(desc,nvrhi::CpuAccessMode::Read);
        check(bool(staging), "capture allocation failed");
        commands->copyTexture(staging,nvrhi::TextureSlice(),capture_scene_only ? resolved_target : backbuffers_[back].Get(),nvrhi::TextureSlice());
    }
    // HDR output: the swap chain's scRGB picture from the standard one, which captures keep.
    if(hdr_output_)draw_hdr_output(commands,hdr_output_->targets[back],hdr_output_->picture,hdr_output_->excess_written);
    if(frame_generation_on_) {
        if(generate) {
            // AMD's preparation is recorded into this frame's list, from the states it is told; NVRHI then binds afresh.
            auto& targets=*frame_generation_targets_;
            for(auto* texture:{targets.hudless.Get(),targets.motion.Get(),targets.depth.Get()})
                commands->setTextureState(texture,nvrhi::AllSubresources,nvrhi::ResourceStates::ShaderResource);
            commands->commitBarriers();
            const auto native=[](nvrhi::ITexture* texture) {return static_cast<ID3D12Resource*>(texture->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource).pointer);};
            const auto basis=camera_basis(camera);
            // Right-handed perspective: z = far/(near-far), w = near*far/(near-far).
            const float projection_z=XMVectorGetZ(projection.r[2]),projection_w=XMVectorGetZ(projection.r[3]);
            const FrameGeneration::Inputs inputs{
                static_cast<ID3D12GraphicsCommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::D3D12_GraphicsCommandList).pointer),
                native(targets.motion),native(targets.depth),native(targets.hudless),scene_width_,scene_height_,width_,height_,jitter,float(interval_ms),!taa_history,
                projection_w/projection_z,projection_w/(projection_z+1),2*std::atan(1/XMVectorGetY(projection.r[1])),camera.position,basis.up,basis.right,basis.forward};
            frame_generation_->frame(swapchain_.Get(),&inputs,frame_generation_debug_);
            commands->clearState();
        } else frame_generation_->frame(swapchain_.Get(),nullptr,false);
    }
    if(dlssg_frames_) {
        if(generate) {
            auto& targets=*frame_generation_targets_;
            for(auto* texture:{targets.hudless.Get(),targets.motion.Get(),targets.depth.Get()})
                commands->setTextureState(texture,nvrhi::AllSubresources,nvrhi::ResourceStates::ShaderResource);
            commands->commitBarriers();
            const auto native=[](nvrhi::ITexture* texture) {return static_cast<ID3D12Resource*>(texture->getNativeObject(nvrhi::ObjectTypes::D3D12_Resource).pointer);};
            const auto basis=camera_basis(camera);
            const float projection_z=XMVectorGetZ(projection.r[2]),projection_w=XMVectorGetZ(projection.r[3]);
            Streamline::Frame inputs{static_cast<ID3D12GraphicsCommandList*>(commands->getNativeObject(nvrhi::ObjectTypes::D3D12_GraphicsCommandList).pointer),
                native(targets.motion),native(targets.depth),native(targets.hudless),scene_width_,scene_height_,width_,height_};
            XMStoreFloat4x4(&inputs.view_to_clip,projection);
            // Both clips are relative to their own frame's eye (relative_view_projection): this one's, through the world, to the last one's.
            const auto& eye=camera.position,&last_eye=taa->previous_camera.position;
            XMStoreFloat4x4(&inputs.clip_to_previous_clip,taa_history ? XMMatrixInverse(nullptr,relative_view_projection)*
                XMMatrixTranslation(eye.x-last_eye.x,eye.y-last_eye.y,eye.z-last_eye.z)*XMLoadFloat4x4(&taa->previous_view_projection) : XMMatrixIdentity());
            inputs.jitter=jitter;inputs.position=camera.position;inputs.up=basis.up;inputs.right=basis.right;inputs.forward=basis.forward;
            inputs.near_plane=projection_w/projection_z;inputs.far_plane=projection_w/(projection_z+1);inputs.fov_y=2*std::atan(1/XMVectorGetY(projection.r[1]));
            inputs.reset=!taa_history;
            streamline_->generate(&inputs,dlssg_frames_);
            commands->clearState();
        } else streamline_->generate(nullptr,0);
    }
    segment(6);
    const auto close_start=stamp();
    commands->close();
    if (detailed) frame.metrics.command_close_ms=milliseconds(close_start,Clock::now());
    frame.upload_peak=std::max(frame.upload_peak,frame.upload_written+ui_upload_bytes);
    account_uploads();
    if (diagnostics) {
        frame.metrics.record_ms = milliseconds(record_start,Clock::now());
        frame.metrics.staging_bytes=upload_pool_bytes_;
        frame.metrics.upload_pool_peak_bytes=upload_pool_peak_bytes_;
        frame.metrics.upload_pool_recycles=upload_pool_recycles_;
        frame.metrics.material_binding_count=material_bindings_.size();frame.metrics.material_binding_limit=material_binding_limit_;
        frame.metrics.material_binding_bytes=material_bindings_.size()*material_binding_bytes;
        frame.metrics.material_binding_hits_total=material_binding_hits_;frame.metrics.material_binding_misses_total=material_binding_misses_;
        frame.metrics.material_binding_evictions_total=material_binding_evictions_;frame.metrics.material_binding_invalidations_total=material_binding_invalidations_;
    }
    const auto submit_start = aggregate_stamp();
    device_->executeCommandList(commands);
    device_->setEventQuery(frame.done,nvrhi::CommandQueue::Graphics);
    submit_pictures();
    if(pointer_submitted) {
        device_->resetEventQuery(pointer.done);
        device_->setEventQuery(pointer.done,nvrhi::CommandQueue::Graphics);
        pointer.pending=true;
    }
    frame.pending = true;
    ++submitted_;
    for (const auto& item : frames_) if (item.pending) ++frame.metrics.in_flight;
    if (diagnostics) {
        const auto submit_end = Clock::now();
        frame.metrics.submit_ms = milliseconds(submit_start,submit_end);
        frame.metrics.renderer_pre_present_ms = milliseconds(renderer_start,submit_end);
        if (frame.metrics.app_timing_valid) frame.metrics.pre_present_ms = milliseconds(*app_prepare_start,submit_end);
    }
    if (detailed) {frame.metrics.dropped_draws=dropped_draws_;frame.metrics.selected_lights=lighting_counts_.selected;frame.metrics.ready_probes=probes_->ready_count();}
    if (metrics_file_.is_open() || detailed) {
        frame.metrics.foreground = GetForegroundWindow() == window_;
        frame.metrics.visible = IsWindowVisible(window_) != FALSE;
    }
    frame.metrics.sync_interval = vsync ? 1 : 0;
    frame.metrics.tearing = !vsync && allow_tearing_;
    if(dlssg_frames_) {streamline_->marker(Streamline::Marker::render_end);streamline_->marker(Streamline::Marker::present_start);}
    const auto present_start = aggregate_stamp();
    const HRESULT present = swapchain_->Present(frame.metrics.sync_interval,frame.metrics.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if(dlssg_frames_)streamline_->marker(Streamline::Marker::present_end);
    if(dlssg_closing_>1)--dlssg_closing_;
    if (diagnostics) frame.metrics.present_ms = milliseconds(present_start,Clock::now());
    frame.metrics.present_status = static_cast<unsigned>(present);
    if(FAILED(present)) {if(SUCCEEDED(native_->GetDeviceRemovedReason()))validate();device_failed("Showing the frame failed",present);}
    depth_camera_=camera;
    depth_jitter_={jitter.x*float(width_)/float(scene_width_),jitter.y*float(height_)/float(scene_height_)}; // in the window's pixels
    if(taa) {
        XMStoreFloat4x4(&taa->previous_view_projection,relative_view_projection);
        taa->previous_camera=camera;
        taa->epoch=lighting->epoch;
        taa->previous_objects.swap(taa->current_objects);
        taa->output=1-taa->output;
        taa->valid=true;
    }
    if(pointer_wait_ && pointer_submitted && (pointer.click || pointer.camera_pick))poll_world_pointer(true);
    if(selection_pixel_) {
        const auto [x,y]=*selection_pixel_;auto token=read_selection(x,y);
        // Nothing is found where @camdraw... hides it.
        if(token && vision.sight!=std::numeric_limits<float>::infinity()) {
            const auto depth=sample_depth(x,y,selection_depth_);
            const auto at=depth ? camera_surface(camera,x,y,*depth,width_,height_) : std::nullopt;
            if(!at || vision.beyond_sight(*at))token=0;
        }
        selection_=token && token<=instances.size() ? instances[token-1].selection : SelectionKey{};
        selected_part_=selection_.root ? instances[token-1].id : 0;
        selection_pixel_.reset();selection_picked_=true;
    }
    check(SUCCEEDED(queue_->Signal(present_fence_.Get(),++present_value_)), "present fence signal failed");
    std::vector<std::uint8_t> pixels;
    if (capture) {
        device_->waitEventQuery(frame.done);
        size_t row_pitch = 0;
        const auto* source = static_cast<const std::uint8_t*>(device_->mapStagingTexture(staging,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&row_pitch));
        check(source != nullptr && row_pitch >= width_*4, "capture mapping failed");
        pixels.resize(std::size_t(width_)*height_*4);
        for (unsigned y = 0; y < height_; ++y)
            std::copy_n(source + y*row_pitch,width_*4,pixels.data() + std::size_t(y)*width_*4);
        device_->unmapStagingTexture(staging);
        complete(frame,true);
    }
    if(const HRESULT removed=native_->GetDeviceRemovedReason();FAILED(removed))device_failed("The graphics card stopped",removed);
    if(messages_.error)throw std::runtime_error(messages_.describe("NVRHI validation reported an error"));
    return pixels;
}

Renderer::WorldHover Renderer::hover_world_action(int x,int y)
{
    auto& pointer=world_pointer_;
    if(x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_)return WorldHover::none;
    pointer.hover_pixel=std::array{x,y};
    // Keep the previous hit during readback, then drop it on the first sampled miss.
    if (std::abs(pointer.completed_pixel[0]-x)<=64 && std::abs(pointer.completed_pixel[1]-y)<=64 &&
        Clock::now()-pointer.hover_completed<std::chrono::milliseconds(120)) return pointer.hover_action;
    return WorldHover::none;
}

std::optional<Renderer::WorldTouchPick> Renderer::take_world_touch()
{
    return std::exchange(world_pointer_.result,std::nullopt);
}
std::optional<Renderer::CameraPick> Renderer::take_camera_focus() {
    return std::exchange(world_pointer_.focus,std::nullopt);
}

void Renderer::cancel_world_touch()
{
    auto& pointer=world_pointer_;
    pointer.hover_pixel.reset();pointer.click_pixel.reset();pointer.result.reset();
    pointer.hover_action=WorldHover::none;pointer.faces.clear();
}

void Renderer::prepare_world_pointer()
{
    auto& pointer=world_pointer_;
    if(pointer.pipeline)return;
    const auto target=nvrhi::TextureDesc().setWidth(1).setHeight(1).setIsRenderTarget(true);
    pointer.sample=device_->createTexture(nvrhi::TextureDesc(target).setFormat(nvrhi::Format::RGBA32_UINT)
        .setDebugName("world pointer sample").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    pointer.depth=device_->createTexture(nvrhi::TextureDesc(target).setFormat(nvrhi::Format::D32)
        .setDebugName("world pointer depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
    pointer.normal=device_->createTexture(nvrhi::TextureDesc(target).setFormat(nvrhi::Format::RGBA32_UINT)
        .setDebugName("world pointer normal").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
    pointer.readback=device_->createStagingTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::RGBA32_UINT),nvrhi::CpuAccessMode::Read);
    pointer.normal_readback=device_->createStagingTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::RGBA32_UINT),nvrhi::CpuAccessMode::Read);
    pointer.done=device_->createEventQuery();
    check(pointer.sample && pointer.depth && pointer.normal && pointer.readback && pointer.normal_readback && pointer.done,"world pointer targets unavailable");
    pointer.framebuffer=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(pointer.sample).addColorAttachment(pointer.normal)
        .setDepthAttachment(pointer.depth));
    const auto code=read_binary(PRISM_WORLD_POINTER_PS_PATH);
    const auto pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),code.data(),code.size());
    check(pointer.framebuffer && pixel,"world pointer shader unavailable");
    nvrhi::RenderState state;
    state.rasterState.setCullNone().setFrontCounterClockwise(true).enableDepthClip().setScissorEnable(true);
    state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Less);
    pointer.pipeline=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
        .setVertexShader(vertex_shader_).setPixelShader(pixel).setRenderState(state).addBindingLayout(binding_layout_)
        .addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_)
        .addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),pointer.framebuffer->getFramebufferInfo());
    check(bool(pointer.pipeline),"world pointer pipeline unavailable");
}

void Renderer::poll_world_pointer(bool wait)
{
    auto& pointer=world_pointer_;
    if(!pointer.pending)return;
    if(wait)device_->waitEventQuery(pointer.done);
    else if(!device_->pollEventQuery(pointer.done))return;
    std::size_t pitch=0;
    const auto* mapped=device_->mapStagingTexture(pointer.readback,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch);
    std::array<std::uint32_t,4> sample{};
    check(mapped && pitch>=sizeof(sample),"world pointer mapping failed");
    std::memcpy(sample.data(),mapped,sizeof(sample));
    device_->unmapStagingTexture(pointer.readback);
    pointer.pending=false;
    const auto token=sample[0];
    const auto [x,y]=pointer.sample_pixel;
    const auto position=token ? camera_surface(pointer.camera,x,y,std::bit_cast<float>(sample[1]),width_,height_) : std::nullopt;
    const bool dark=position && vision_frame_.beyond_sight(*position); // RLV's @camdraw... hides it: nothing is found there
    if(pointer.camera_pick) {
        if(pointer.submitted_serial!=pointer.camera_serial)return; // called off, or asked again since
        if(token && token<=pointer.focus_objects.size())
            if(position && !dark) {
                auto focus=pointer.focus_objects[token-1];focus.point=*position;
                if(pointer.surface) {
                    std::size_t normal_pitch=0;std::array<std::uint32_t,4> normal{};
                    const auto* bits=device_->mapStagingTexture(pointer.normal_readback,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&normal_pitch);
                    check(bits && normal_pitch>=sizeof(normal),"world pointer normal mapping failed");
                    std::memcpy(normal.data(),bits,sizeof(normal));
                    device_->unmapStagingTexture(pointer.normal_readback);
                    const DirectX::XMFLOAT3 n{std::bit_cast<float>(normal[0]),std::bit_cast<float>(normal[1]),std::bit_cast<float>(normal[2])};
                    if(normal[3] && is_finite(n.x) && is_finite(n.y) && is_finite(n.z))focus.normal=n;
                }
                pointer.focus=focus;
            }
        return;
    }
    const bool hit=token && token<=pointer.faces.size() && !dark;
    if(!pointer.click) {
        pointer.completed_pixel=pointer.sample_pixel;pointer.hover_action=hit ? pointer.faces[token-1].action : WorldHover::none;pointer.hover_completed=Clock::now();
        pointer.hovered=hit ? pointer.faces[token-1] : WorldTouchPick{};
        if(hit && position)pointer.hovered.surface.position={position->x,-position->z,position->y};
        return;
    }
    if(!hit || !position)return;
    const auto unpack=[](std::uint32_t uv) -> session::Vec3 {
        using DirectX::PackedVector::XMConvertHalfToFloat;
        return {XMConvertHalfToFloat(std::uint16_t(uv)),XMConvertHalfToFloat(std::uint16_t(uv>>16)),0};
    };
    auto result=pointer.faces[token-1];
    result.surface.position={position->x,-position->z,position->y};
    result.surface.st=unpack(sample[2]);result.surface.uv=unpack(sample[3]);
    pointer.result=result;
}

void Renderer::prepare_overlay(nvrhi::IFramebuffer* target)
{
    if(!overlay_pipeline_) {
        const auto load=[&](const char* name,nvrhi::ShaderType type) {
            const auto bytes=read_binary((std::filesystem::path(PRISM_TAA_SHADER_DIR)/name).string().c_str());
            auto result=device_->createShader(nvrhi::ShaderDesc().setShaderType(type),bytes.data(),bytes.size());
            check(bool(result),"overlay shader creation failed");
            return result;
        };
        const auto vertex=load("overlay_vs.dxil",nvrhi::ShaderType::Vertex),pixel=load("overlay_ps.dxil",nvrhi::ShaderType::Pixel);
        const nvrhi::VertexAttributeDesc attributes[]{
            nvrhi::VertexAttributeDesc().setName("POSITION").setFormat(nvrhi::Format::RGB32_FLOAT).setOffset(0).setElementStride(sizeof(build::OverlayVertex)),
            nvrhi::VertexAttributeDesc().setName("COLOR").setFormat(nvrhi::Format::RGBA8_UNORM).setOffset(offsetof(build::OverlayVertex,color)).setElementStride(sizeof(build::OverlayVertex)),
            nvrhi::VertexAttributeDesc().setName("PATTERN").setFormat(nvrhi::Format::RG32_FLOAT).setOffset(offsetof(build::OverlayVertex,pattern)).setElementStride(sizeof(build::OverlayVertex)),
            nvrhi::VertexAttributeDesc().setName("STYLE").setFormat(nvrhi::Format::R32_UINT).setOffset(offsetof(build::OverlayVertex,style)).setElementStride(sizeof(build::OverlayVertex))};
        overlay_input_=device_->createInputLayout(attributes,4,vertex);
        overlay_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::All)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,sizeof(XMFLOAT4X4))));
        nvrhi::RenderState state;state.rasterState.setCullNone().enableDepthClip();
        state.depthStencilState.disableDepthTest().disableDepthWrite();
        state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
            .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
        overlay_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(overlay_input_).setVertexShader(vertex)
            .setPixelShader(pixel).setRenderState(state).addBindingLayout(overlay_layout_),target->getFramebufferInfo());
        check(overlay_input_ && overlay_layout_ && overlay_pipeline_,"overlay pipeline unavailable");
    }
}
void Renderer::draw_overlay(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* framebuffer,const XMMATRIX& relative_view_projection,const Camera& camera)
{
    const auto target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(framebuffer->getDesc().colorAttachments[0]));
    check(bool(target),"overlay target unavailable");
    prepare_overlay(target);
    if(!overlay_binding_) {
        overlay_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,display_depth()))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,sizeof(XMFLOAT4X4))),overlay_layout_);
        check(bool(overlay_binding_),"overlay binding unavailable");
    }
    // What RLV's @camdraw... hides has no lines or handles drawn over it (VisionFrame::sight).
    std::vector<build::OverlayVertex> seen;
    if(vision_frame_.sight!=std::numeric_limits<float>::infinity()) {
        for(std::size_t i=0;i+2<overlay_.size();i+=3)
            if(std::none_of(overlay_.begin()+std::ptrdiff_t(i),overlay_.begin()+std::ptrdiff_t(i)+3,[&](const auto& v) {return vision_frame_.beyond_sight(v.position);}))
                seen.insert(seen.end(),overlay_.begin()+std::ptrdiff_t(i),overlay_.begin()+std::ptrdiff_t(i)+3);
        if(seen.empty())return;
    }
    // Positions go relative to the eye before upload, like the scene's.
    draw_overlay_vertices(commands,target,relative_view_projection,camera.position,seen.empty() ? overlay_ : seen,overlay_binding_,overlay_buffer_,overlay_capacity_);
}
void Renderer::draw_overlay_vertices(nvrhi::ICommandList* commands,nvrhi::IFramebuffer* target,const XMMATRIX& matrix,const XMFLOAT3& origin,
                                     const std::vector<build::OverlayVertex>& source,nvrhi::IBindingSet* binding,nvrhi::BufferHandle& buffer,std::size_t& capacity)
{
    std::vector<build::OverlayVertex> vertices(source);
    for(auto& v:vertices){v.position.x-=origin.x;v.position.y-=origin.y;v.position.z-=origin.z;}
    const auto bytes=vertices.size()*sizeof(build::OverlayVertex);
    if(bytes>capacity) {
        capacity=std::max<std::size_t>(64*1024,std::bit_ceil(bytes));
        buffer=device_->createBuffer(nvrhi::BufferDesc().setByteSize(capacity).setIsVertexBuffer(true)
            .setInitialState(nvrhi::ResourceStates::VertexBuffer).setKeepInitialState(true).setDebugName("build overlay"));
        check(bool(buffer),"overlay buffer unavailable");
    }
    commands->writeBuffer(buffer,vertices.data(),bytes);
    XMFLOAT4X4 clip;XMStoreFloat4x4(&clip,matrix);
    commands->setGraphicsState(nvrhi::GraphicsState().setPipeline(overlay_pipeline_).setFramebuffer(target)
        .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(nvrhi::Viewport(float(width_),float(height_))))
        .addBindingSet(binding).addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(buffer).setSlot(0).setOffset(0)));
    commands->setPushConstants(&clip,sizeof(clip));
    commands->draw(nvrhi::DrawArguments().setVertexCount(std::uint32_t(vertices.size())));
}

void Renderer::prepare_selection()
{
    if(!selection_mask_) {
        selection_mask_=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::R32_UINT)
            .setIsRenderTarget(true).setDebugName("object selection mask").enableAutomaticStateTracking(nvrhi::ResourceStates::RenderTarget));
        selection_depth_=device_->createTexture(nvrhi::TextureDesc().setWidth(width_).setHeight(height_).setFormat(nvrhi::Format::D32)
            .setIsRenderTarget(true).setDebugName("object selection depth").enableAutomaticStateTracking(nvrhi::ResourceStates::DepthWrite));
        check(selection_mask_ && selection_depth_,"selection targets unavailable");
        selection_framebuffer_=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(selection_mask_).setDepthAttachment(selection_depth_));
        check(bool(selection_framebuffer_),"selection framebuffer unavailable");
    }
    if(!selection_pipeline_) {
        const auto code=read_binary(PRISM_SELECTION_PS_PATH);
        const auto pixel=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),code.data(),code.size());
        nvrhi::RenderState state;state.rasterState.setCullNone().setFrontCounterClockwise(true).enableDepthClip().setScissorEnable(true);
        state.depthStencilState.enableDepthTest().enableDepthWrite().setDepthFunc(nvrhi::ComparisonFunc::Less);
        selection_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setInputLayout(input_layout_)
            .setVertexShader(vertex_shader_).setPixelShader(pixel).setRenderState(state).addBindingLayout(binding_layout_)
            .addBindingLayout(lighting_layout_).addBindingLayout(skin_layout_).addBindingLayout(material_sampler_layout_)
            .addBindingLayout(terrain_layout_).addBindingLayout(shadows_->receive_layout),selection_framebuffer_->getFramebufferInfo());
        check(bool(selection_pipeline_),"selection pipeline unavailable");
        const auto shape_code=read_binary(PRISM_SELECTION_SHAPE_PS_PATH);
        const auto shape=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),shape_code.data(),shape_code.size());
        check(bool(shape),"selection shape shader unavailable");
        auto shape_desc=selection_pipeline_->getDesc();shape_desc.setPixelShader(shape);
        selection_shape_pipeline_=device_->createGraphicsPipeline(shape_desc,selection_framebuffer_->getFramebufferInfo());
        check(bool(selection_shape_pipeline_),"selection shape pipeline unavailable");
        const auto vs=read_binary(PRISM_OUTLINE_VS_PATH),ps=read_binary(PRISM_OUTLINE_PS_PATH);
        const auto vertex=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Vertex),vs.data(),vs.size());
        const auto fragment=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Pixel),ps.data(),ps.size());
        outline_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Pixel)
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(0)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(1))
            .addItem(nvrhi::BindingLayoutItem::Texture_SRV(2)).addItem(nvrhi::BindingLayoutItem::PushConstants(0,128)));
        state.depthStencilState.disableDepthTest().disableDepthWrite();
        // The outline is opaque; the selection's arrival is light laid over the object.
        state.blendState.targets[0].enableBlend().setSrcBlend(nvrhi::BlendFactor::SrcAlpha).setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
            .setSrcBlendAlpha(nvrhi::BlendFactor::One).setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
        const auto target=device_->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(framebuffers_[0]->getDesc().colorAttachments[0]));
        check(vertex && fragment && outline_layout_ && target,"outline shaders unavailable");
        outline_pipeline_=device_->createGraphicsPipeline(nvrhi::GraphicsPipelineDesc().setVertexShader(vertex).setPixelShader(fragment)
            .setRenderState(state).addBindingLayout(outline_layout_),target->getFramebufferInfo());
        check(bool(outline_pipeline_),"outline pipeline unavailable");
    }
    if(!outline_binding_) {
        outline_binding_=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::Texture_SRV(0,selection_mask_))
            .addItem(nvrhi::BindingSetItem::Texture_SRV(1,selection_depth_)).addItem(nvrhi::BindingSetItem::Texture_SRV(2,display_depth()))
            .addItem(nvrhi::BindingSetItem::PushConstants(0,128)),outline_layout_);
        check(bool(outline_binding_),"outline binding unavailable");
    }
}

std::uint32_t Renderer::read_selection(int x,int y)
{
    auto staging=device_->createStagingTexture(nvrhi::TextureDesc().setWidth(1).setHeight(1).setFormat(nvrhi::Format::R32_UINT),nvrhi::CpuAccessMode::Read);
    auto commands=device_->createCommandList();auto done=device_->createEventQuery();
    check(staging && commands && done,"object pick readback unavailable");
    commands->open();commands->copyTexture(staging,nvrhi::TextureSlice(),selection_mask_,nvrhi::TextureSlice().setOrigin(x,y).setSize(1,1,1));
    commands->close();device_->executeCommandList(commands);device_->setEventQuery(done,nvrhi::CommandQueue::Graphics);
    // shortcut: clicks wait for one ID sample; use asynchronous readback if click latency becomes noticeable.
    device_->waitEventQuery(done);
    std::size_t pitch=0;
    const auto* value=static_cast<const std::uint32_t*>(device_->mapStagingTexture(staging,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch));
    check(value && pitch>=sizeof(std::uint32_t),"object pick mapping failed");
    const auto token=*value;device_->unmapStagingTexture(staging);return token;
}

std::optional<DirectX::XMFLOAT3> Renderer::pick_surface(int x,int y) {
    const auto depth=sample_depth(x,y,display_depth());
    return depth ? camera_surface(*depth_camera_,x,y,*depth,width_,height_,depth_jitter_) : std::nullopt;
}
bool Renderer::depth_visible(int x,int y,float depth) {
    const auto surface=sample_depth(x,y,display_depth());return !surface || depth<=*surface;
}
std::optional<float> Renderer::sample_depth(int x,int y,nvrhi::ITexture* from)
{
    if(!depth_camera_ || x<0 || y<0 || unsigned(x)>=width_ || unsigned(y)>=height_) return {};
    if(!pick_pipeline_) {
        const auto code=read_binary(PRISM_CAMERA_PICK_PATH);
        auto shader=device_->createShader(nvrhi::ShaderDesc().setShaderType(nvrhi::ShaderType::Compute),code.data(),code.size());
        pick_layout_=device_->createBindingLayout(nvrhi::BindingLayoutDesc().setVisibility(nvrhi::ShaderType::Compute)
            .addItem(nvrhi::BindingLayoutItem::PushConstants(0,8)).addItem(nvrhi::BindingLayoutItem::Texture_SRV(0))
            .addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(0)));
        check(shader && pick_layout_,"camera pick shader creation failed");
        pick_pipeline_=device_->createComputePipeline(nvrhi::ComputePipelineDesc().setComputeShader(shader).addBindingLayout(pick_layout_));
        check(bool(pick_pipeline_),"camera pick pipeline creation failed");
    }
    auto result=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCanHaveUAVs(true).setCanHaveRawViews(true)
        .setDebugName("camera depth sample").enableAutomaticStateTracking(nvrhi::ResourceStates::UnorderedAccess));
    auto readback=device_->createBuffer(nvrhi::BufferDesc().setByteSize(4).setCpuAccess(nvrhi::CpuAccessMode::Read)
        .setDebugName("camera pick readback").enableAutomaticStateTracking(nvrhi::ResourceStates::CopyDest));
    check(result && readback,"camera pick buffer creation failed");
    auto binding=device_->createBindingSet(nvrhi::BindingSetDesc().addItem(nvrhi::BindingSetItem::PushConstants(0,8))
        .addItem(nvrhi::BindingSetItem::Texture_SRV(0,from)).addItem(nvrhi::BindingSetItem::RawBuffer_UAV(0,result)),pick_layout_);
    auto commands=device_->createCommandList();auto done=device_->createEventQuery();
    check(binding && commands && done,"camera pick command creation failed");
    commands->open();
    commands->setComputeState(nvrhi::ComputeState().setPipeline(pick_pipeline_).addBindingSet(binding));
    const std::uint32_t pixel[]{unsigned(x),unsigned(y)};
    commands->setPushConstants(pixel,sizeof(pixel));commands->dispatch(1);
    commands->copyBuffer(readback,0,result,0,4);
    commands->close();device_->executeCommandList(commands);device_->setEventQuery(done,nvrhi::CommandQueue::Graphics);
    // shortcut: a click waits for one depth sample; use asynchronous picking if click latency becomes noticeable.
    device_->waitEventQuery(done);
    const auto* mapped=static_cast<const float*>(device_->mapBuffer(readback,nvrhi::CpuAccessMode::Read));
    check(mapped!=nullptr,"camera pick mapping failed");
    const float depth=*mapped;device_->unmapBuffer(readback);
    if(messages_.error)throw std::runtime_error(messages_.describe("camera pick validation failed"));
    return depth;
}

void Renderer::validate()
{
#if PRISM_GRAPHICS_VALIDATION
    ComPtr<ID3D12InfoQueue> info;
    check(SUCCEEDED(native_.As(&info)), "D3D12 info queue unavailable");
    for (UINT64 i = 0; i < info->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0;
        info->GetMessage(i,nullptr,&size);
        std::vector<char> storage(size);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        check(SUCCEEDED(info->GetMessage(i,message,&size)), "D3D12 validation message retrieval failed");
        if (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR || message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) {
            std::cerr << "D3D12: " << message->pDescription << '\n';
            {const std::lock_guard guard(messages_.lock);messages_.last=message->pDescription;}
            messages_.error = true;
        }
    }
#endif
    if(messages_.error)throw std::runtime_error(messages_.describe("graphics validation reported an error"));
}

void Renderer::poll_completed()
{
    uploader_->set_profiling(performance_capture_.recording());
    for (auto& frame:frames_) complete(frame,false);
    collect_retired();
}

void Renderer::finish()
{
    if (finished_) return;
    performance_capture_.stop("shutdown");
    uploader_->set_profiling(false);
    uploader_->finish();
    for (auto& frame : frames_) complete(frame,true);
    if(preparation_) {preparation_->terrain_binding=nullptr;preparation_->terrain_textures.clear();}
    if(indirect_)for(auto& slot:indirect_->slots) {
        slot.vertex_refs.clear();slot.texture_refs.clear();slot.walk_pages.clear();slot.walk_index_buffers.clear();slot.walk_epoch=0;
    }
    check(device_->waitForIdle(), "GPU shutdown wait failed");
    wait_for_present();
    // DLSS and frame generation share NGX's one instance for the device, which whoever shuts it down frees whole. DLSS
    // lets go of its own while it runs; Streamline, which must outlive loaded frame generation, shuts it down after.
    // Shut down twice, DLSS's feature was read after Streamline had freed it (crash-20261207-134513).
    dlss_inputs_.reset();
    if(dlss_ && streamline_)dlss_->close(false);
    if(frame_generation_on_) {frame_generation_->destroy(swapchain_.Get());frame_generation_on_=false;}
    // Streamline shuts down after every reference to its swap chain has gone.
    if(streamline_) {
        framebuffers_={};backbuffers_={};swapchain_=nullptr;
        device_->runGarbageCollection();
        if(dlssg_frames_)streamline_->set_generation_loaded(false);
        dlssg_frames_=0;streamline_queues_[0]=nullptr;streamline_queues_[1]=nullptr;streamline_.reset();
    }
    dlss_inputs_.reset();dlss_.reset();
    device_->runGarbageCollection();
    collect_retired();
    deferred_release_.drain();
    if (metrics_file_.is_open()) {
        metrics_file_.flush();
        check(bool(metrics_file_), "metrics output write failed");
    }
    validate();
    finished_ = true;
}

}

namespace prism {
GraphicsSupport Renderer::graphics_support() const {
    DXGI_ADAPTER_DESC1 desc{}; adapter_->GetDesc1(&desc);
    nvrhi::VariableRateShadingFeatureInfo rates{};
    return {.dlss=desc.VendorId==0x10DE && !dlss_unavailable_,.dlss_frames_max=streamline_ ? streamline_->frames_max() : 0u,
        .variable_rate_shading=device_->queryFeatureSupport(nvrhi::Feature::VariableRateShading,&rates,sizeof(rates)) && rates.shadingRateImageTileSize};
}

Renderer::AdapterSummary Renderer::adapter_summary() const {
    DXGI_ADAPTER_DESC1 desc{}; adapter_->GetDesc1(&desc);
    LARGE_INTEGER version{}; const bool driver=SUCCEEDED(adapter_->CheckInterfaceSupport(__uuidof(IDXGIDevice),&version));
    AdapterSummary summary; for (const auto c:desc.Description) {if (!c) break;summary.name+=c<128 ? char(c) : '?';}
    summary.driver=driver ? std::to_string(HIWORD(version.HighPart))+"."+std::to_string(LOWORD(version.HighPart))+"."+
        std::to_string(HIWORD(version.LowPart))+"."+std::to_string(LOWORD(version.LowPart)) : "unavailable";
    summary.memory=memory::video_dedicated(desc.DedicatedVideoMemory);
    return summary;
}
nlohmann::json Renderer::performance_device() const {
    DXGI_ADAPTER_DESC1 desc{}; adapter_->GetDesc1(&desc);
    const auto adapter=adapter_summary();
    return {{"gpu",adapter.name},{"vendor_id",desc.VendorId},{"device_id",desc.DeviceId},
        {"driver_version",adapter.driver},
        {"sun_shadows",{{"mode",unsigned(shadow_mode_)},{"cascades",shadows::cascade_count},{"resolution",shadows::resolution},{"distance_m",shadow_settings_.distance},
            {"cache_middle",shadow_settings_.cache_middle},{"ring_interval",shadow_settings_.ring_interval},
            {"probe_maps",1},{"detail_range_m",shadow_settings_.detail_range>=1 ? shadow_settings_.detail_range : 0.f},{"detail_blur",shadow_settings_.detail_blur},{"sun_step_degrees",shadow_settings_.sun_step},
            {"distance_m",shadows::distance},{"caster_extension_m",shadows::caster_extension},{"pcf_comparison_samples",4},
            {"softness_degrees",shadow_settings_.softness},{"max_penumbra_m",shadow_settings_.penumbra},{"soft_search_gathers",shadow_settings_.search_samples},
            {"soft_filter_samples",shadow_settings_.filter_samples},{"soft_far_cascade",shadow_settings_.soft_far},{"projector_soft",shadow_settings_.projector_soft},{"avatar_lod",shadow_settings_.avatar_lod},{"projector_size",shadow_settings_.projector_size},{"avatar_blend_casters",hair_shadows_},
            {"contact_shadows",bool(contact_shadows_ && contact_shadows_->sun)},{"contact_reach_m",shadow_settings_.contact_length},{"contact_thickness_m",shadow_settings_.contact_thickness},{"contact_steps",shadow_settings_.contact_steps},
            {"normal_bias_texels",.35},{"depth_bias_texels",.05},{"slope_bias",1.5},{"raster_bias",1}}},
        {"projector_shadows",{{"count",unsigned(shadow_settings_.projectors)},{"quality",unsigned(shadow_settings_.projector_quality)},{"contact_shadows",shadow_settings_.projector_contact},
            {"atlas",{projector_shadows_->size.width,projector_shadows_->size.height}},{"tile_range",{projector_shadows::min_tile,projector_shadows::max_tile}},
            {"texels_per_pixel",projector_shadows::texels_per_pixel},{"pcf_comparison_samples",4},{"normal_offset_texels","0.5 + 1.5 (1 - n.l)"},
            {"depth_bias_texels",1.5},{"slope_bias",1.5},{"raster_bias",1}}},
        {"exposure",{{"automatic",exposure_automatic_},{"minimum",.5},{"maximum",2.0},{"meter_grid",256},{"time_to_90_percent_s",2.0}}},
        {"skin_diffusion",bool(skin_)},
        {"screen_space_gi",bool(screen_space_ && screen_space_->bounce)},{"screen_space_reflections",bool(screen_space_ && screen_space_->reflections)},
        {"graphics_validation",bool(PRISM_GRAPHICS_VALIDATION)},{"renderer",indirect_ ? "indexed_indirect" : "direct"},
        {"indirect_submission_mode",indirect_ ? (cross_page_indirect_ ? 2 : 1) : 0},{"gpu_visibility_enabled",gpu_visibility_},
        {"gpu_skin_palettes_enabled",gpu_skin_palettes_}};
}
}
