#include "ui_look_targets.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#include <cmath>

namespace prism {
void UiLookTargets::Set(std::span<const avatar::LookTarget> targets,const Camera& camera,const session::Uuid& self,
                        unsigned width,unsigned height,bool enabled) {
    using namespace DirectX;
    std::vector<Point> points;
    if(enabled && width && height) {
        // Work near the camera to retain precision in high-altitude regions.
        auto relative=camera;relative.position={};
        const auto projection=camera_view(relative)*camera_projection(relative,width,height);
        const auto range=bounded_draw_distance(camera.draw_distance);
        for(const auto& target:targets) {
            if(target.source==self)continue;
            const auto& p=target.position;XMFLOAT4 clip;
            const float x=p.x-camera.position.x,y=p.z-camera.position.y,z=-p.y-camera.position.z;
            if(!sphere_in_draw_range(x,y,z,0,range))continue;
            XMStoreFloat4(&clip,XMVector4Transform(XMVectorSet(x,y,z,1),projection));
            if(!std::isfinite(clip.x) || !std::isfinite(clip.y) || !std::isfinite(clip.z) || !std::isfinite(clip.w) ||
               clip.w<=0 || clip.z<0 || clip.z>clip.w || std::abs(clip.x)>clip.w || std::abs(clip.y)>clip.w)continue;
            std::uint32_t hash=2166136261u;for(const auto b:target.source)hash=(hash^b)*16777619u;
            const auto color=Rml::Colourb(128+(hash&127),128+((hash>>8)&127),128+((hash>>16)&127),255);
            points.push_back({{(clip.x/clip.w*.5f+.5f)*width,(.5f-clip.y/clip.w*.5f)*height},color});
            if(points.size()==256)break;
        }
    }
    if(points!=points_) {points_=std::move(points);dirty_=true;}
}
void UiLookTargets::OnRender() {
    if(dirty_) {
        auto mesh=geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const auto dp=Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        for(const auto& point:points_) {
            for(const auto outline:{true,false}) {
                const auto color=(outline ? Rml::Colourb(0,0,0,220) : point.color).ToPremultiplied();
                const float half=(outline ? 1.5f : .5f)*dp,arm=(outline ? 8.f : 7.f)*dp;
                Rml::MeshUtilities::GenerateQuad(mesh,point.position-Rml::Vector2f(arm,half),{arm*2,half*2},color);
                Rml::MeshUtilities::GenerateQuad(mesh,point.position-Rml::Vector2f(half,arm),{half*2,arm*2},color);
            }
        }
        geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));dirty_=false;
    }
    if(!points_.empty())geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Border));
}
}
