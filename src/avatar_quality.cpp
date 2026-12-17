#include "avatar_quality.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace prism::avatar {
ProjectedAvatar project_avatar(const QualityView& view,const DirectX::XMFLOAT3& root,float radius) {
    for(const auto value:{view.position.x,view.position.y,view.position.z,view.yaw,view.pitch,view.aspect,root.x,root.y,root.z,radius})
        if(!std::isfinite(value))throw std::runtime_error("Nonfinite avatar view");
    if(!view.height || view.height>32768 || view.aspect<=0 || radius<=0)throw std::runtime_error("Invalid avatar view");
    const auto x=root.x-view.position.x,y=root.z-view.position.y,z=-root.y-view.position.z;
    const auto sy=std::sin(view.yaw),cy=std::cos(view.yaw),sp=std::sin(view.pitch),cp=std::cos(view.pitch);
    const auto depth=x*sy*cp+y*sp+z*cy*cp,right=-x*cy+z*sy,up=-x*sy*sp+y*cp-z*cy*sp;
    constexpr float tan_y=.577350269f;const auto tan_x=tan_y*view.aspect;
    ProjectedAvatar result;
    result.visible=depth>=-radius && sphere_in_draw_range(x,y,z,radius,bounded_draw_distance(view.draw_distance)) &&
        std::abs(right)<=depth*tan_x+radius*std::sqrt(1+tan_x*tan_x) &&
        std::abs(up)<=depth*tan_y+radius*std::sqrt(1+tan_y*tan_y);
    // Projection maps a diameter of two radii into half the viewport height, at the sphere's nearest point.
    // By its distance, not its depth along the view. Depth is up to 1.7 times shorter at the edge of a wide
    // view than at its centre, and out of view it is no measure at all and the distance was used: turning
    // the camera alone took avatars across levels of detail and back, each time meshes to fetch and an
    // avatar to rebuild that the frame waited for (the dips of a camera going round a crowd, 2026-11-23).
    const auto distance=std::max(.1f,(result.visible && !view.by_distance ? depth : std::sqrt(x*x+y*y+z*z))-radius);
    const float detail=std::isfinite(view.detail) ? std::clamp(view.detail,.5f,4.f) : 1.f;
    result.pixels=std::min(65536.f,detail*radius*view.height/(distance*tan_y));return result;
}
unsigned mesh_lod(float pixels,std::optional<unsigned> previous) {
    if(!std::isfinite(pixels) || pixels<0 || (previous && *previous>3))throw std::runtime_error("Invalid avatar mesh demand");
    constexpr std::array<float,3> boundaries{32,96,256};
    unsigned result=0;while(result<3 && pixels>=boundaries[result])++result;
    if(previous) {
        if(result>*previous && pixels<boundaries[*previous]*1.15f)result=*previous;
        if(result<*previous && pixels>boundaries[*previous-1]*.75f)result=*previous;
    }
    return result;
}
unsigned system_lod(const AvatarDefinition& definition,std::string_view type,float pixels,std::optional<unsigned> previous) {
    if(!std::isfinite(pixels) || pixels<0)throw std::runtime_error("Invalid system mesh demand");
    unsigned result=UINT_MAX,fallback=UINT_MAX;const auto area=double(pixels)*pixels;
    for(unsigned i=0;i<definition.meshes.size();++i) {
        const auto& mesh=definition.meshes[i];if(mesh.type!=type)continue;
        if(fallback==UINT_MAX || mesh.lod>definition.meshes[fallback].lod)fallback=i;
        if(area>=mesh.minimum_pixel_area && (result==UINT_MAX || mesh.lod<definition.meshes[result].lod))result=i;
    }
    if(result==UINT_MAX)result=fallback;
    if(result==UINT_MAX)throw std::runtime_error("Unknown system mesh type");
    if(previous) {
        if(*previous>=definition.meshes.size() || definition.meshes[*previous].type!=type)throw std::runtime_error("Invalid previous system mesh");
        const auto& old=definition.meshes[*previous];const auto& next=definition.meshes[result];
        if(next.lod<old.lod && area<double(next.minimum_pixel_area)*1.15*1.15)result=*previous;
        if(next.lod>old.lod && area>double(old.minimum_pixel_area)*.75*.75)result=*previous;
    }
    return result;
}
unsigned MeshLodDemand::select(float pixels,std::chrono::steady_clock::time_point now) {
    const auto desired=mesh_lod(pixels,initialized ? std::optional{lod} : std::nullopt);
    if(!initialized || desired>=lod) {lod=desired;initialized=true;downgrade.reset();}
    else {
        if(!downgrade)downgrade=now;
        if(now-*downgrade>=std::chrono::milliseconds(250)) {lod=desired;downgrade.reset();}
    }
    return lod;
}
}
