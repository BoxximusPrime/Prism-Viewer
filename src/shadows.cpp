#include "finite.h"
#include "shadows.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace prism::shadows {
using namespace DirectX;
namespace {
bool finite(XMFLOAT4 p) {return is_finite(p.x)&&is_finite(p.y)&&is_finite(p.z)&&is_finite(p.w)&&p.w>=0;}
XMFLOAT3 light_point(XMFLOAT4 p,const XMFLOAT4X4& view) {
    XMFLOAT3 result;XMStoreFloat3(&result,XMVector3TransformCoord(XMVectorSet(p.x,p.y,p.z,1),XMLoadFloat4x4(&view)));return result;
}
}
bool Cascade::intersects(XMFLOAT4 sphere) const {
    if(!valid)return false;
    if(!finite(sphere))return true;
    const auto p=light_point(sphere,view);const float r=sphere.w;
    return std::abs(p.x-center.x)<=extent*.5f+r && std::abs(p.y-center.y)<=extent*.5f+r && p.z+r>=min_z && p.z-r<=max_z;
}
bool Cascade::covers(XMFLOAT4 sphere,float margin) const {
    if(!valid || !finite(sphere) || !intersects(sphere))return false;
    const auto p=light_point(sphere,view);
    const float half=extent*.5f*(1-receiver_blend)-receiver_guard(extent)-margin-sphere.w;
    return std::abs(p.x-center.x)<=half && std::abs(p.y-center.y)<=half;
}
void Cascade::include(XMFLOAT4 sphere) {
    if(!finite(sphere)) {valid=false;return;}
    const auto p=light_point(sphere,view);
    fit_min_z=std::min(fit_min_z,p.z-sphere.w);fit_max_z=std::max(fit_max_z,p.z+sphere.w);
}
void Cascade::finish() {
    if(!valid)return;
    // RH light view has negative forward Z. Orthographic near/far may straddle its origin.
    fit_min_z-=.1f;fit_max_z+=.1f;
    XMStoreFloat4x4(&view_projection,XMLoadFloat4x4(&view)*XMMatrixOrthographicOffCenterRH(
        center.x-extent*.5f,center.x+extent*.5f,center.y-extent*.5f,center.y+extent*.5f,-fit_max_z,-fit_min_z));
}
XMFLOAT2 Grid::snap(const XMFLOAT4X4& next,XMFLOAT3 point,float texel) {
    // In doubles: a turn of the sun in one frame moves `point` a fraction of a millimetre in the light's plane, less
    // than a float holds of a coordinate hundreds of metres from the origin.
    const auto across=[&](const XMFLOAT4X4& m,unsigned axis) {return double(point.x)*m.m[0][axis]+double(point.y)*m.m[1][axis]+double(point.z)*m.m[2][axis]+m.m[3][axis];};
    const double cx=across(next,0),cy=across(next,1),size=texel;
    if(placed) {x+=cx-across(view,0);y+=cy-across(view,1);}
    x=std::remainder(x,size);y=std::remainder(y,size);
    if(!placed || !std::isfinite(x) || !std::isfinite(y))x=y=0;
    view=next;placed=true;
    return {float(std::round((cx-x)/size)*size+x),float(std::round((cy-y)/size)*size+y)};
}
std::array<Cascade,map_count> fit(const Camera& camera,float aspect,XMFLOAT3 sun,float detail_range,std::array<Grid,map_count>* grids) {
    std::array<Cascade,map_count> result{};
    const auto light=XMLoadFloat3(&sun);const float norm=XMVectorGetX(XMVector3LengthSq(light));
    if(!is_finite(norm)||norm<1e-8f||!is_finite(aspect)||aspect<=0 ||
       !finite({camera.position.x,camera.position.y,camera.position.z,0})||!is_finite(camera.yaw)||!is_finite(camera.pitch))return result;
    const auto direction=XMVector3Normalize(light);
    const auto light_view=XMMatrixLookToRH(XMVectorZero(),-direction,std::abs(XMVectorGetY(direction))>.99f ? XMVectorSet(0,0,1,0) : XMVectorSet(0,1,0,0));
    const auto camera_world=XMMatrixInverse(nullptr,camera_view(camera));
    // The slices are those of the lens in use. A longer one than the default (photo mode's) shows less of the
    // world, larger, so its slices are narrower and reach further: the detail map as far as the lens magnifies,
    // cascade 0 by the root of that. A subject framed alike then lies under texels about as large on screen as
    // through the default lens, where a fit to 60 degrees whatever the lens left it under texels that many times
    // larger. A wider lens keeps the default's fit: the maps are squares about a sphere, and the default's
    // already hold the near part of a wider view.
    const float lens=std::clamp(is_finite(camera.fov) ? camera.fov : default_camera_fov,.035f,default_camera_fov);
    const float tangent=std::tan(lens*.5f),zoom=std::tan(default_camera_fov*.5f)/tangent;
    const float near_end=std::min(16*std::sqrt(zoom),48.f);
    const float starts[]{.1f,near_end-2},ends[]{near_end,distance};
    const auto slice=[&](unsigned map,float start,float end) {
        auto& c=result[map];
        XMStoreFloat4x4(&c.view,light_view);
        const float middle=(start+end)*.5f;
        const float y=end*tangent,x=y*aspect;
        const float radius=std::ceil(std::sqrt(x*x+y*y+(end-middle)*(end-middle))*16)/16;
        // The widest soft filter, then two filter texels plus the half-texel snap, on each edge.
        c.extent=2*(radius+max_penumbra)/(1-6.f/resolution);
        const float texel=c.extent/resolution;
        // The middle of the slice: the map's centre before the snap, and the point its texels hold still about.
        XMFLOAT3 point,center;XMStoreFloat3(&point,XMVector3TransformCoord(XMVectorSet(0,0,-middle,1),camera_world));
        XMStoreFloat3(&center,XMVector3TransformCoord(XMLoadFloat3(&point),light_view));
        c.center=grids ? (*grids)[map].snap(c.view,point,texel) : XMFLOAT2{std::round(center.x/texel)*texel,std::round(center.y/texel)*texel};
        c.min_z=center.z-radius;c.max_z=center.z+radius+caster_extension;
        c.fit_min_z=center.z-radius;c.fit_max_z=center.z+radius;c.valid=true;
    };
    for(unsigned i=0;i<cascade_count;++i)slice(i,starts[i],ends[i]);
    if(is_finite(detail_range) && detail_range>=1) {
        const float range=std::min(detail_range,max_detail_range);
        slice(detail_map,starts[0],std::min(range*zoom,std::max(range,near_end*.5f)));
    }
    // A map serves every receiver inside it, including ones beyond its own depth slice, and is
    // the only map holding the casters it covers: give it the depth range of the maps around it.
    const auto deepen=[](Cascade& inner,const Cascade& outer) {
        if(!inner.valid || !outer.valid)return;
        inner.min_z=std::min(inner.min_z,outer.min_z);inner.max_z=std::max(inner.max_z,outer.max_z);
        inner.fit_min_z=std::min(inner.fit_min_z,outer.fit_min_z);inner.fit_max_z=std::max(inner.fit_max_z,outer.fit_max_z);
    };
    deepen(result[0],result[1]);deepen(result[detail_map],result[0]);
    return result;
}
Cascade fit_probe(XMFLOAT3 position,float far_clip,XMFLOAT3 sun) {
    Cascade c;
    const auto light=XMLoadFloat3(&sun);const float norm=XMVectorGetX(XMVector3LengthSq(light));
    if(!finite({position.x,position.y,position.z,0}) || !is_finite(far_clip) || far_clip<=0 ||
       !is_finite(norm) || norm<1e-8f)return c;
    const auto direction=XMVector3Normalize(light);
    XMStoreFloat4x4(&c.view,XMMatrixLookToRH(XMVectorZero(),-direction,
        std::abs(XMVectorGetY(direction))>.99f ? XMVectorSet(0,0,1,0) : XMVectorSet(0,1,0,0)));
    // Cover all six capture frusta, including their far-plane corners, independently of the main camera.
    const float radius=std::sqrt(3.f)*far_clip;
    c.extent=2*radius/(1-6.f/resolution);
    const float texel=c.extent/resolution;
    const auto center=light_point({position.x,position.y,position.z,0},c.view);
    c.center={std::round(center.x/texel)*texel,std::round(center.y/texel)*texel};
    c.min_z=c.fit_min_z=center.z-radius;c.fit_max_z=center.z+radius;
    c.max_z=c.fit_max_z+caster_extension;c.valid=true;
    return c;
}
Cascade fit_ring(XMFLOAT3 eye,unsigned ring,XMFLOAT3 sun,Grid* grid) {
    Cascade c;
    const auto light=XMLoadFloat3(&sun);const float norm=XMVectorGetX(XMVector3LengthSq(light));
    if(ring>=ring_count || !finite({eye.x,eye.y,eye.z,0}) || !is_finite(norm) || norm<1e-8f)return c;
    const auto direction=XMVector3Normalize(light);
    XMStoreFloat4x4(&c.view,XMMatrixLookToRH(XMVectorZero(),-direction,
        std::abs(XMVectorGetY(direction))>.99f ? XMVectorSet(0,0,1,0) : XMVectorSet(0,1,0,0)));
    const float reach=ring_radius[ring]+ring_slack(ring);
    c.extent=ring_extent(ring);
    const float texel=c.extent/resolution;
    const auto center=light_point({eye.x,eye.y,eye.z,0},c.view);
    c.center=grid ? grid->snap(c.view,eye,texel) : XMFLOAT2{std::round(center.x/texel)*texel,std::round(center.y/texel)*texel};
    c.min_z=center.z-reach;c.max_z=center.z+reach+caster_extension;
    c.fit_min_z=c.min_z-largest_caster;c.fit_max_z=c.max_z+largest_caster;c.valid=true;
    c.finish();
    return c;
}
void Receivers::add(FXMMATRIX clip,CXMMATRIX main,float depth,const XMFLOAT4* above) {
    if(count==outlines.size())return;
    // The receiving part of the view as planes whose value is zero or more inside. A near plane's value, with
    // its normal of length one, is the view depth beyond it.
    const auto columns=XMMatrixTranspose(clip),main_columns=XMMatrixTranspose(main);
    const auto near_plane=XMPlaneNormalize(columns.r[2]),main_near=XMPlaneNormalize(main_columns.r[2]);
    const auto within=[](FXMVECTOR plane,float limit) {return XMVectorSetW(XMVectorNegate(plane),limit-XMVectorGetW(plane));};
    std::array<XMVECTOR,9> planes{XMPlaneNormalize(columns.r[3]+columns.r[0]),XMPlaneNormalize(columns.r[3]-columns.r[0]),
        XMPlaneNormalize(columns.r[3]+columns.r[1]),XMPlaneNormalize(columns.r[3]-columns.r[1]),near_plane,within(near_plane,depth),
        main_near,within(main_near,distance),XMVectorZero()};
    unsigned plane_count=8;
    if(above)planes[plane_count++]=XMLoadFloat4(above);
    // Its corners: where three planes meet inside all the others. Then their outline from the sun.
    const auto light=XMLoadFloat4x4(&view);
    std::array<XMFLOAT2,84> points;unsigned point_count=0;float lowest=FLT_MAX;
    for(unsigned i=0;i<plane_count;++i)for(unsigned j=i+1;j<plane_count;++j)for(unsigned k=j+1;k<plane_count;++k) {
        const auto jk=XMVector3Cross(planes[j],planes[k]),ki=XMVector3Cross(planes[k],planes[i]),ij=XMVector3Cross(planes[i],planes[j]);
        const float det=XMVectorGetX(XMVector3Dot(planes[i],jk));
        if(!(std::abs(det)>=1e-5f))continue;
        const auto point=(jk*-XMVectorGetW(planes[i])+ki*-XMVectorGetW(planes[j])+ij*-XMVectorGetW(planes[k]))/det;
        bool inside=true;
        for(unsigned m=0;m<plane_count && inside;++m)inside=XMVectorGetX(XMPlaneDotCoord(planes[m],point))>=-.02f;
        if(!inside)continue;
        XMFLOAT3 p;XMStoreFloat3(&p,XMVector3TransformCoord(point,light));
        if(!is_finite(p.x) || !is_finite(p.y) || !is_finite(p.z))continue;
        points[point_count++]={p.x,p.y};lowest=std::min(lowest,p.z);
    }
    // Nothing of a second view receives: it adds no outline. Anything else that makes none leaves every caster in.
    if(point_count<3) {if(point_count || !count)open=true;return;}
    std::sort(points.begin(),points.begin()+point_count,[](const XMFLOAT2& a,const XMFLOAT2& b) {return a.x!=b.x ? a.x<b.x : a.y<b.y;});
    std::array<XMFLOAT2,168> hull;unsigned n=0;
    const auto turn=[](const XMFLOAT2& o,const XMFLOAT2& a,const XMFLOAT2& b) {return (a.x-o.x)*(b.y-o.y)-(a.y-o.y)*(b.x-o.x);};
    for(unsigned i=0;i<point_count;++i) {while(n>=2 && turn(hull[n-2],hull[n-1],points[i])<=1e-4f)--n;hull[n++]=points[i];}
    for(unsigned i=point_count-1,lower=n+1;i-->0;) {while(n>=lower && turn(hull[n-2],hull[n-1],points[i])<=1e-4f)--n;hull[n++]=points[i];}
    --n; // the first point again
    auto& outline=outlines[count];outline.count=0;outline.lowest=lowest;
    if(n<3 || n>outline.edges.size()) {open=true;return;}
    for(unsigned i=0;i<n;++i) {
        const auto& a=hull[i];const auto& b=hull[(i+1)%n];
        const float x=b.x-a.x,y=b.y-a.y,length=std::sqrt(x*x+y*y);
        if(length<1e-3f)continue;
        outline.edges[outline.count++]={y/length,-x/length,(y*a.x-x*a.y)/length}; // the outline runs anticlockwise
    }
    if(outline.count<3) {open=true;return;}
    ++count;
}
bool Receivers::reach(XMFLOAT4 sphere,float margin) const {
    if(!count || open || !finite(sphere))return true;
    const auto p=light_point(sphere,view);const float r=sphere.w+margin;
    for(unsigned k=0;k<count;++k) {
        const auto& outline=outlines[k];
        bool inside=p.z+r>=outline.lowest; // larger is nearer the sun
        for(unsigned i=0;i<outline.count && inside;++i)inside=outline.edges[i].x*p.x+outline.edges[i].y*p.y-outline.edges[i].z<=r;
        if(inside)return true;
    }
    return false;
}
void Constants::place(unsigned layer,const Cascade& c,const XMFLOAT3& eye) {
    flags.x|=1u<<layer;matrices[layer]=eye_relative_clip(c.view_projection,eye);
    depth_extent[layer]={-c.fit_max_z,c.fit_max_z-c.fit_min_z,c.extent,c.extent/resolution};
}
Constants constants(const std::array<Cascade,map_count>& cascades,const Camera& camera,XMFLOAT3 sun,bool receive,const Soft& soft) {
    Constants out{};out.camera={camera.position.x,camera.position.y,camera.position.z,0};
    out.forward={std::sin(camera.yaw)*std::cos(camera.pitch),std::sin(camera.pitch),std::cos(camera.yaw)*std::cos(camera.pitch),0};
    const float length=std::sqrt(sun.x*sun.x+sun.y*sun.y+sun.z*sun.z);
    if(length>0 && is_finite(length))out.sun={sun.x/length,sun.y/length,sun.z/length,0};
    out.flags={0,unsigned(receive),resolution,0};
    out.soft={is_finite(soft.softness) ? std::tan(XMConvertToRadians(std::clamp(soft.softness,0.f,max_softness))) : 0,max_penumbra,0,
        is_finite(soft.penumbra) ? std::clamp(soft.penumbra,.05f,max_penumbra) : max_penumbra};
    out.samples={is_finite(soft.search_samples) ? std::clamp(std::round(soft.search_samples),1.f,32.f) : 4,
        is_finite(soft.filter_samples) ? std::clamp(std::round(soft.filter_samples),4.f,64.f) : 16,soft.distant ? 1.f : 0.f,0};
    // The detail map's narrowest edge (shadows.hlsli cascade_soft): cascade 0's near filter spreads about a texel and
    // a half of cascade 0 across, as a radius.
    if(cascades[detail_map].valid && cascades[0].valid && is_finite(soft.detail_blur))
        out.samples.w=std::clamp(soft.detail_blur,0.f,4.f)*1.5f*cascades[0].extent/resolution;
    // The maps drawn for this frame's view, which are their own layers. The rings' drawings in use are placed by
    // the renderer, which keeps them.
    for(unsigned i=0;i<ring_map;++i)if(cascades[i].valid)out.place(i,cascades[i],camera.position);
    return out;
}
}
