#include "hair_depth.h"
#include "camera.h"
#include <algorithm>
#include <cmath>

using namespace DirectX;
namespace prism::hair_depth {
namespace {
// How far a light with a tile stands from the focus's centre, in its radii.
constexpr float clear_of=1.25f;
// How well a light lights the focus: its strongest channel, less with the distance out to its reach. Projectors that
// do not take the focus in score nothing, and so does a light the focus does not stand well clear of (a face light): a
// frustum from it cannot hold the focus, and where its tile ended the hair changed at a straight edge (2026-12-04).
float light_score(const lighting::SelectedLight& item,XMVECTOR center,float radius) {
    const auto& light=item.light;
    const auto origin=item.projector ? XMLoadFloat3(&item.projector->origin) : XMLoadFloat3(&light.position);
    const float distance=XMVectorGetX(XMVector3Length(center-origin)),reach=light.radius*1.5f;
    if(!(distance>radius*clear_of) || !(reach>0) || distance-radius>reach)return 0;
    if(item.projector) {
        const auto& p=*item.projector;const auto v=center-origin;
        const float z=XMVectorGetX(XMVector3Dot(v,XMLoadFloat3(&p.forward)));
        if(z+radius<p.near_distance || z-radius>p.far_distance)return 0;
        const float wide=p.tangent*std::max(p.aspect,1e-3f);
        if(std::abs(XMVectorGetX(XMVector3Dot(v,XMLoadFloat3(&p.right))))>z*wide+radius*std::sqrt(1+wide*wide) ||
           std::abs(XMVectorGetX(XMVector3Dot(v,XMLoadFloat3(&p.up))))>z*p.tangent+radius*std::sqrt(1+p.tangent*p.tangent))return 0;
    }
    const float near=std::clamp(1-std::max(distance-radius,0.f)/reach,0.f,1.f);
    return std::max({light.color.x,light.color.y,light.color.z})*std::pow(near,std::max(light.falloff,.5f));
}
XMVECTOR up_for(XMVECTOR direction) {return std::abs(XMVectorGetY(direction))>.99f ? XMVectorSet(0,0,1,0) : XMVectorSet(0,1,0,0);}
}

unsigned Planner::plan(std::span<const lighting::SelectedLight> lights,XMFLOAT3 sun,unsigned count,float seconds,bool enabled) {
    if(!enabled) {reset();return 0;}
    step_=fade_rate*std::clamp(seconds,0.f,.1f);sun_=sun;
    count=std::min(count,max_lights);
    auto& sun_tile=tiles_[0];
    const bool sun_casts=sun.x!=0 || sun.y!=0 || sun.z!=0;
    sun_tile.id=0;sun_tile.light=UINT32_MAX;sun_tile.orthographic=true;
    sun_tile.used=sun_casts;sun_tile.fade=sun_casts ? std::min(1.f,sun_tile.fade+step_) : 0.f;
    // The local lights that light the focus best, a light holding a tile favoured, as the previous viewer's.
    const auto center=XMLoadFloat4(&focus_);const float radius=focus_.w;
    struct Ranked {float score=0;unsigned index=0;};
    std::array<Ranked,max_lights> best{};unsigned ranked=0;
    if(subject_)for(unsigned i=0;i<lights.size() && count;++i) {
        float score=light_score(lights[i],center,radius);
        if(!(score>0))continue;
        for(unsigned t=1;t<max_tiles;++t)if(tiles_[t].used && tiles_[t].id==lights[i].light.id) {score*=1.25f;break;}
        unsigned at=ranked;
        while(at>0 && best[at-1].score<score)--at;
        if(at>=count)continue;
        for(unsigned k=std::min(ranked,count-1);k>at;--k)best[k]=best[k-1];
        best[at]={score,i};ranked=std::min(ranked+1,count);
    }
    const auto wanted=[&](SceneId id) {for(unsigned k=0;k<ranked;++k)if(lights[best[k].index].light.id==id)return true;return false;};
    // Lights that are no longer wanted fade out, while they are still lit; then their tiles are free.
    for(unsigned t=1;t<max_tiles;++t) {
        auto& tile=tiles_[t];if(!tile.used)continue;
        unsigned index=UINT32_MAX;
        for(unsigned i=0;i<lights.size();++i)if(lights[i].light.id==tile.id) {index=i;break;}
        if(index==UINT32_MAX || t>count) {tile={};continue;}
        const bool keep=wanted(tile.id);
        tile.light=index;tile.fade=keep ? std::min(1.f,tile.fade+step_) : std::max(0.f,tile.fade-step_);
        if(!keep && tile.fade==0)tile={};
    }
    for(unsigned k=0;k<ranked;++k) {
        const auto& item=lights[best[k].index];
        bool held=false;
        for(unsigned t=1;t<max_tiles;++t)held|=tiles_[t].used && tiles_[t].id==item.light.id;
        if(held)continue;
        for(unsigned t=1;t<=count;++t)if(!tiles_[t].used) {tiles_[t]={item.light.id,best[k].index,step_};tiles_[t].used=true;break;}
    }
    // Where a light's tile is placed comes once the subject's head is known (finish); its light's place is needed there.
    lights_=lights;
    unsigned bits=0;
    if(subject_ && subject_fade_>0)for(unsigned t=0;t<max_tiles;++t)if(tiles_[t].used && tiles_[t].fade>0)bits|=1u<<t;
    return bits;
}

unsigned Planner::finish(std::vector<Head>& heads,float range,float near,unsigned planned) {
    // One entry an avatar, nearest first: its parts may lie in more than one range of the pass.
    std::sort(heads.begin(),heads.end(),[](const Head& a,const Head& b) {return a.avatar!=b.avatar ? a.avatar<b.avatar : a.distance<b.distance;});
    std::size_t kept=0;
    for(std::size_t i=0;i<heads.size();++i) {
        if(kept && heads[kept-1].avatar==heads[i].avatar) {heads[kept-1].hair|=heads[i].hair;continue;}
        heads[kept++]=heads[i];
    }
    heads.resize(kept);
    std::sort(heads.begin(),heads.end(),[](const Head& a,const Head& b) {return a.distance<b.distance;});
    head_count_=0;
    for(const auto& head:heads)if(head.distance<range && head_count_<max_heads)heads_[head_count_++]=head;
    // The subject: the nearest with hair, the present one taken as a fifth nearer. Another fades the present one out first.
    SceneId selected=0;float nearest=near;
    for(const auto& head:heads)if(head.hair) {
        const float score=head.distance*(head.avatar==subject_ ? .8f : 1.f);
        if(score<nearest) {nearest=score;selected=head.avatar;}
    }
    const bool retained=selected && selected==subject_;
    subject_fade_=std::clamp(subject_fade_+(retained ? step_ : -step_),0.f,1.f);
    if(subject_fade_==0)subject_=selected;
    subject_head_=-1;
    const Head* found=nullptr;
    for(const auto& head:heads)if(head.avatar==subject_) {found=&head;break;}
    for(unsigned i=0;i<head_count_;++i)if(heads_[i].avatar==subject_)subject_head_=int(i);
    if(!found) {subject_=0;subject_fade_=0;return 0;}
    const auto center=XMLoadFloat3(&found->position)+XMLoadFloat3(&found->down)*focus_drop;
    XMStoreFloat4(&focus_,XMVectorSetW(center,focus_radius));
    // A subject too far for the shader to find its head (beyond max_heads) is not drawn either.
    if(subject_head_<0 || subject_fade_<=0)return 0;
    const float radius=focus_radius;
    unsigned drawn=0;
    for(unsigned t=0;t<max_tiles;++t) {
        auto& tile=tiles_[t];
        if(!(planned&(1u<<t)) || !tile.used || !(tile.fade>0))continue;
        XMMATRIX view,projection;
        if(t==0) {
            const auto toward=XMVector3Normalize(XMLoadFloat3(&sun_));
            view=XMMatrixLookToRH(center+toward*(radius+1),-toward,up_for(toward));
            tile.near_distance=.5f;tile.far_distance=2*radius+1.5f;
            projection=XMMatrixOrthographicOffCenterRH(-radius,radius,-radius,radius,tile.near_distance,tile.far_distance);
        } else {
            if(tile.light>=lights_.size())continue;
            const auto& item=lights_[tile.light];
            const auto origin=item.projector ? XMLoadFloat3(&item.projector->origin) : XMLoadFloat3(&item.light.position);
            const float distance=XMVectorGetX(XMVector3Length(center-origin));
            if(!(distance>radius*1.05f))continue; // come near while its tile fades out
            const auto direction=(center-origin)/distance;
            view=XMMatrixLookToRH(origin,direction,up_for(direction));
            const float field=std::clamp(2*std::asin(std::min(radius/distance,.99f)),.05f,2.617994f);
            tile.near_distance=std::max(.02f,distance-radius);tile.far_distance=distance+radius;
            projection=XMMatrixPerspectiveFovRH(field,1,tile.near_distance,tile.far_distance);
        }
        tile.orthographic=t==0;
        XMStoreFloat4x4(&tile.view_projection,view*projection);
        drawn|=1u<<t;
    }
    return drawn;
}

void Planner::constants(Constants& out,XMFLOAT3 camera,float density_scale,float softness,float strength,unsigned drawn) const {
    out={};
    out.counts={float(head_count_),float(drawn ? subject_head_ : -1),softness,strength};
    for(unsigned i=0;i<head_count_;++i) {
        const auto& head=heads_[i];
        out.heads[2*i]={head.position.x,head.position.y,head.position.z,0};out.heads[2*i+1]={head.down.x,head.down.y,head.down.z,0};
    }
    for(unsigned t=0;t<max_tiles;++t) {
        (&out.lights[t/4].x)[t%4]=t==0 ? ~0u : ~1u;
        if(!(drawn&(1u<<t)))continue;
        const auto& tile=tiles_[t];
        out.clips[t]=eye_relative_clip(tile.view_projection,camera);
        const auto corner=tile_corner(t);
        out.rects[t]={float(corner.x)/atlas_size,float(corner.y)/atlas_size,float(corner.x+tile_size)/atlas_size,float(corner.y+tile_size)/atlas_size};
        out.depths[t]={tile.near_distance,tile.far_distance,tile.orthographic ? 1.f : 0.f,tile.fade*subject_fade_};
        if(t)(&out.lights[t/4].x)[t%4]=tile.light;
    }
    out.origin={camera.x,camera.y,camera.z,density_scale};
    out.focus=focus_;
}
}
