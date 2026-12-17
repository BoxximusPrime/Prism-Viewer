#include "finite.h"
#include "projector_shadows.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>

namespace prism::projector_shadows {
using namespace DirectX;
namespace {
bool finite(const XMFLOAT3& v) {return is_finite(v.x) && is_finite(v.y) && is_finite(v.z);}
float distance(const XMFLOAT3& a,const XMFLOAT3& b) {
    const float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;return std::sqrt(x*x+y*y+z*z);
}
}
Quality quality(float setting) {
    if(!is_finite(setting))return Quality::medium;
    return Quality(unsigned(std::clamp(std::round(setting),0.f,2.f)));
}
std::optional<XMFLOAT4X4> view_projection(const lighting::ProjectorFrame& frame,float near) {
    if(!finite(frame.origin) || !finite(frame.forward) || !finite(frame.up) || !is_finite(frame.tangent) || !is_finite(frame.aspect) ||
       !is_finite(frame.near_distance) || !is_finite(frame.far_distance) || !(frame.tangent>0) || !(frame.aspect>0) ||
       !(frame.near_distance>0) || !(frame.far_distance>frame.near_distance))return std::nullopt;
    // A right-handed look along `forward` puts the frame's `right` on +x, as lighting::project does.
    const auto view=XMMatrixLookToRH(XMLoadFloat3(&frame.origin),XMLoadFloat3(&frame.forward),XMLoadFloat3(&frame.up));
    if(!(near>0) || !(near<frame.far_distance))near=frame.near_distance;
    const auto projection=XMMatrixPerspectiveFovRH(2*std::atan(frame.tangent),frame.aspect,near,frame.far_distance);
    XMFLOAT4X4 result;XMStoreFloat4x4(&result,view*projection);
    for(const auto& row:result.m)for(float x:row)if(!is_finite(x))return std::nullopt;
    return result;
}
float shadow_near(const Light& light) {
    const auto& f=light.frame;
    const float near=f.near_distance+.01f;
    return near<f.far_distance ? near : f.near_distance;
}
XMFLOAT4 lit_volume(const Light& light) {
    const auto& f=light.frame;
    // The cone from the near to the far plane, in a sphere about its middle.
    const float half_depth=(f.far_distance-f.near_distance)*.5f,middle=(f.far_distance+f.near_distance)*.5f;
    const float wide=f.far_distance*f.tangent*std::sqrt(1+f.aspect*f.aspect);
    const float cone=std::sqrt(half_depth*half_depth+wide*wide);
    if(is_finite(cone) && cone<light.range)
        return {f.origin.x+f.forward.x*middle,f.origin.y+f.forward.y*middle,f.origin.z+f.forward.z*middle,cone};
    return {light.position.x,light.position.y,light.position.z,light.range};
}
View view(const Camera& camera,float aspect) {
    // The camera's vertical field of view is 60 degrees (camera_projection); the axes are lighting::sphere_visible's.
    constexpr float tan_v=.57735026919f;
    const auto axes=camera_basis(camera);
    View v;v.eye=camera.position;v.forward=axes.forward;v.right=axes.right;v.up=axes.up;
    v.tan_v=tan_v;v.tan_h=tan_v*(is_finite(aspect) && aspect>0 ? aspect : 1.f);
    v.cos_h=1/std::sqrt(1+v.tan_h*v.tan_h);v.cos_v=1/std::sqrt(1+v.tan_v*v.tan_v);
    // A rectangular view of half-angles a and b subtends 4 asin(sin a sin b).
    v.solid_angle=4*std::asin(v.tan_h*v.cos_h*v.tan_v*v.cos_v);
    return v;
}
namespace {
// The light's strength at a share of its range (local_light in scene.hlsl).
float attenuation(float relative,float falloff) {
    const float a=(1-relative)/(1+.5f*falloff);return 2*a*a;
}
// The share of the picture a sphere covers, times the chance that the surface seen there lies inside it.
// `certain`: something is known to be there.
float seen(const View& v,const XMFLOAT3& centre,float radius,bool certain=false) {
    const float x=centre.x-v.eye.x,y=centre.y-v.eye.y,z=centre.z-v.eye.z;
    const float depth=x*v.forward.x+y*v.forward.y+z*v.forward.z,side=x*v.right.x+y*v.right.y+z*v.right.z;
    const float rise=x*v.up.x+y*v.up.y+z*v.up.z;
    if(!(depth>-radius))return 0;
    // How much of the sphere's width is on the inner side of a plane `distance` inside it: none to all of it.
    const float half=.5f/radius;
    const auto inside=[&](float distance) {return std::clamp(.5f+distance*half,0.f,1.f);};
    const float part=inside(depth)*inside((depth*v.tan_h-side)*v.cos_h)*inside((depth*v.tan_h+side)*v.cos_h)*
        inside((depth*v.tan_v-rise)*v.cos_v)*inside((depth*v.tan_v+rise)*v.cos_v);
    if(!(part>0))return 0;
    const float distance=std::sqrt(x*x+y*y+z*z),near=std::max(distance,radius);
    const float share=std::min(1.f,XM_PI*radius*radius/(near*near*v.solid_angle));
    if(certain)return part*share;
    const auto chance=[](float d) {return d/(d+typical_depth);};
    return part*share*(chance(distance+radius)-chance(std::max(distance-radius,0.f)));
}
}
float coverage(const Light& light,const View& v) {
    const auto& f=light.frame;
    if(!(light.range>0) || !(light.strength>0) || !(f.tangent>0) || !(f.aspect>0))return 0;
    constexpr unsigned shells=4;
    constexpr float directions[][2]{{0,0},{.6f,.6f},{-.6f,.6f},{.6f,-.6f},{-.6f,-.6f}};
    const float tx=f.tangent*f.aspect,ty=f.tangent;
    // Each direction stands for a fifth of the beam's solid angle.
    const float beam=4*std::asin(tx/std::sqrt(1+tx*tx)*ty/std::sqrt(1+ty*ty))/float(std::size(directions));
    XMFLOAT3 rays[std::size(directions)];
    for(std::size_t i=0;i<std::size(directions);++i) {
        const float a=directions[i][0]*tx,b=directions[i][1]*ty,scale=1/std::sqrt(1+a*a+b*b);
        rays[i]={(f.forward.x+a*f.right.x+b*f.up.x)*scale,(f.forward.y+a*f.right.y+b*f.up.y)*scale,(f.forward.z+a*f.right.z+b*f.up.z)*scale};
    }
    // A cell is taken as the sphere of its own volume, beam x (outer^3 - inner^3) / 3: its radius is this times
    // the cube root of (k+1)^3 - k^3, for step k of the range.
    constexpr float steps[shells]{1,1.9129312f,2.6684016f,3.3322218f};
    const float cell=std::cbrt(beam/(4*XM_PI))*light.range/shells;
    float sum=0;
    for(unsigned k=0;k<shells;++k) {
        const float distance=light.range*(k+.5f)/shells,radius=cell*steps[k];
        const float strength=attenuation((k+.5f)/shells,light.falloff);
        for(const auto& ray:rays)
            sum+=strength*seen(v,{light.position.x+ray.x*distance,light.position.y+ray.y*distance,light.position.z+ray.z*distance},radius);
    }
    // The wearer of a worn light is within about a metre of it, whatever else the beam reaches.
    if(light.worn)sum+=attenuation(std::min(.5f*wearer_radius/light.range,1.f),light.falloff)*seen(v,light.position,wearer_radius,true);
    const float result=light.strength*sum;
    return is_finite(result) ? result : 0;
}
float screen_size(XMFLOAT4 volume,const Camera& camera,unsigned viewport_height) {
    const float d=distance({volume.x,volume.y,volume.z},camera.position);
    if(!is_finite(d) || !is_finite(volume.w))return 0;
    if(d<=volume.w)return std::numeric_limits<float>::infinity();
    // The camera's vertical field of view is 60 degrees (camera_projection).
    return float(viewport_height)*2*std::asin(volume.w/d)/(XM_PI/3);
}
unsigned requested_tile(float pixels) {
    if(!(pixels>0))return min_tile;
    const float texels=pixels*texels_per_pixel;
    if(!(texels<float(max_tile)))return max_tile;
    return std::clamp(std::bit_ceil(unsigned(std::ceil(texels))),min_tile,max_tile);
}
std::vector<unsigned> fit(std::span<const unsigned> requests,AtlasSize atlas) {
    std::vector<unsigned> sizes(requests.size());
    for(std::size_t i=0;i<requests.size();++i)sizes[i]=std::clamp(std::bit_floor(std::max(requests[i],1u)),min_tile,max_tile);
    const auto capacity=std::uint64_t(atlas.width)*atlas.height;
    const auto area=[&] {std::uint64_t sum=0;for(auto s:sizes)sum+=std::uint64_t(s)*s;return sum;};
    while(area()>capacity) {
        auto shrink=std::find_if(sizes.rbegin(),sizes.rend(),[](unsigned s){return s>min_tile;});
        if(shrink!=sizes.rend()) {*shrink/=2;continue;}
        auto drop=std::find_if(sizes.rbegin(),sizes.rend(),[](unsigned s){return s>0;});
        if(drop==sizes.rend())break;
        *drop=0;
    }
    return sizes;
}
std::vector<Tile> pack(std::span<const unsigned> sizes,AtlasSize atlas) {
    std::vector<Tile> tiles(sizes.size());
    std::vector<std::size_t> order(sizes.size());std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return sizes[a]>sizes[b];});
    // The atlas is one or more squares side by side, each filled in Morton order of min_tile
    // cells. Largest first, every tile's first cell is a multiple of its own cell count, so it
    // covers an aligned square block.
    const unsigned side=atlas.height/min_tile,per_square=side*side;
    const std::uint64_t cells=std::uint64_t(atlas.width/min_tile)*side;
    std::uint64_t cursor=0;
    for(auto i:order) {
        const unsigned size=sizes[i];if(!size)continue;
        const unsigned span=size/min_tile;const std::uint64_t count=std::uint64_t(span)*span;
        if(cursor+count>cells)break;
        const auto square=unsigned(cursor/per_square);unsigned morton=unsigned(cursor%per_square),x=0,y=0;
        for(unsigned bit=0;morton;++bit,morton>>=2) {x|=(morton&1)<<bit;y|=((morton>>1)&1)<<bit;}
        tiles[i]={square*atlas.height+x*min_tile,y*min_tile,size};
        cursor+=count;
    }
    return tiles;
}
std::vector<Shadow> Selector::update(std::span<const Light> lights,const Camera& camera,float aspect,unsigned viewport_height,
                                     unsigned count,Quality quality,float seconds,bool fade) {
    counts_={};
    count=std::min(count,max_slots);
    if(!is_finite(seconds) || seconds<0)seconds=0;
    float speed=0;
    if(camera_ && seconds>0)speed=distance(*camera_,camera.position)/seconds;
    camera_=camera.position;
    const float step=fade ? std::min(seconds,max_fade_step)*std::max(is_finite(speed) ? speed : 1.f,1.f) : 1.f;
    struct Candidate {const Light* light;XMFLOAT4X4 matrix;float pixels,score;};
    std::vector<Candidate> candidates;candidates.reserve(lights.size());
    const auto eye=view(camera,aspect);
    auto& previous=previous_ranks_;previous.swap(ranks_);ranks_.clear();
    if(count && finite(camera.position) && viewport_height)for(const auto& light:lights) {
        const auto matrix=view_projection(light.frame,shadow_near(light));if(!matrix || !(light.range>0))continue;
        const auto volume=lit_volume(light);
        if(!lighting::sphere_visible({volume.x,volume.y,volume.z},volume.w,camera.position,camera.yaw,camera.pitch,aspect,
                                     bounded_draw_distance(camera.draw_distance)))continue;
        const float pixels=screen_size(volume,camera,viewport_height);
        float score=pixels*pixels;
        if(coverage_) {
            score=coverage(light,eye);
            const auto last=std::lower_bound(previous.begin(),previous.end(),light.id,[](const Rank& r,SceneId id){return r.id<id;});
            if(last!=previous.end() && last->id==light.id)score=last->score+(score-last->score)*std::min(2*step,1.f);
            ranks_.push_back({light.id,score});
        }
        if(std::any_of(slots_.begin(),slots_.begin()+count,[&](const Slot& s){return s.id==light.id;}))score*=retention;
        candidates.push_back({&light,*matrix,pixels,score});
    }
    std::sort(ranks_.begin(),ranks_.end(),[](const Rank& a,const Rank& b){return a.id<b.id;});
    counts_.candidates=unsigned(candidates.size());
    // Lights no cell of which is in view rank among themselves by the size of what they light.
    const auto before=[](const Candidate& a,const Candidate& b) {
        return a.score!=b.score ? a.score>b.score : a.pixels!=b.pixels ? a.pixels>b.pixels : a.light->id<b.light->id;
    };
    std::sort(candidates.begin(),candidates.end(),before);
    const auto find=[&](SceneId id)->const Candidate* {
        for(const auto& c:candidates)if(c.light->id==id)return &c;
        return nullptr;
    };
    const std::size_t targets=std::min<std::size_t>(count,candidates.size());
    const auto targeted=[&](SceneId id) {
        for(std::size_t i=0;i<targets;++i)if(candidates[i].light->id==id)return true;
        return false;
    };
    // Slots past the limit and lights that are gone or out of view free their slots at once.
    for(unsigned i=0;i<max_slots;++i)if(slots_[i].id && (i>=count || !find(slots_[i].id))) {slots_[i]={};++counts_.changes;}
    // Without fading, a light that is no longer a target leaves straight away.
    if(!fade)for(unsigned i=0;i<count;++i)if(slots_[i].id && !targeted(slots_[i].id)) {slots_[i]={};++counts_.changes;}
    // Empty slots take the best targets that do not hold one, starting unshadowed.
    for(std::size_t t=0;t<targets;++t) {
        const auto id=candidates[t].light->id;
        if(std::any_of(slots_.begin(),slots_.begin()+count,[&](const Slot& s){return s.id==id;}))continue;
        const auto empty=std::find_if(slots_.begin(),slots_.begin()+count,[](const Slot& s){return !s.id;});
        if(empty==slots_.begin()+count)break;
        *empty={id,0,0,0,0};++counts_.changes;
    }
    // Targets fade in; a light outranked while it holds a slot fades out, then frees it.
    for(unsigned i=0;i<count;++i)if(auto& slot=slots_[i];slot.id) {
        slot.fade=targeted(slot.id) ? std::min(1.f,slot.fade+step) : slot.fade-step;
        if(slot.fade<=0 && !targeted(slot.id)) {slot={};++counts_.changes;}
    }
    // Tile sizes: a new request is taken once it has held for size_hold_seconds.
    struct Held {unsigned slot;const Candidate* candidate;};
    std::vector<Held> held;
    for(unsigned i=0;i<count;++i)if(auto& slot=slots_[i];slot.id) {
        const auto* candidate=find(slot.id);
        const unsigned request=requested_tile(candidate->pixels);
        if(!slot.size || !fade)slot.size=request,slot.pending=0;
        else if(request==slot.size)slot.pending=0,slot.pending_time=0;
        else {
            if(slot.pending!=request)slot.pending=request,slot.pending_time=0;
            slot.pending_time+=seconds;
            if(slot.pending_time>=size_hold_seconds)slot.size=request,slot.pending=0,slot.pending_time=0;
        }
        held.push_back({i,candidate});
    }
    std::sort(held.begin(),held.end(),[&](const Held& a,const Held& b) {return before(*a.candidate,*b.candidate);});
    std::vector<unsigned> requests;requests.reserve(held.size());
    for(const auto& h:held)requests.push_back(slots_[h.slot].size);
    const auto atlas=atlas_size(quality);
    const auto sizes=fit(requests,atlas);
    const auto tiles=pack(sizes,atlas);
    std::vector<Shadow> result;result.reserve(held.size());
    for(std::size_t i=0;i<held.size();++i) {
        if(sizes[i]<requests[i])++counts_.shrunk;
        if(!sizes[i]) {++counts_.dropped;continue;}
        const auto& slot=slots_[held[i].slot];const auto& c=*held[i].candidate;const auto& f=c.light->frame;
        Shadow shadow;shadow.id=slot.id;shadow.light=c.light->index;shadow.fade=slot.fade;shadow.tile=tiles[i];
        shadow.requested=requested_tile(c.pixels);shadow.view_projection=c.matrix;
        shadow.near_distance=shadow_near(*c.light);shadow.far_distance=f.far_distance;shadow.tangent=f.tangent;
        shadow.frustum=ViewFrustum(XMLoadFloat4x4(&c.matrix));
        result.push_back(shadow);
    }
    counts_.shadowed=unsigned(result.size());
    return result;
}
}
