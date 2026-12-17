#pragma once
#include "avatar_definition.h"
#include "view_distance.h"
#include <optional>
#include <chrono>

namespace prism::avatar {
// Camera coordinates use Prism space; avatar roots use simulator-local SL space.
struct QualityView {
    DirectX::XMFLOAT3 position{};
    float yaw=0,pitch=0,aspect=1;
    unsigned height=720;
    float draw_distance=default_draw_distance,detail=1;
    // An avatar's size on screen from how far away it is (true), or from its depth along the view while it is
    // in view (false, as before 2026-11-23).
    bool by_distance=true;
    // An avatar drawn as an impostor, or out of view, keeps the level of detail it has when a lower one would
    // do (true), or follows its size down as well as up (false, as before 2026-11-23).
    bool hold_impostors=true;
};
struct ProjectedAvatar {float pixels=0;bool visible=false;};
ProjectedAvatar project_avatar(const QualityView&,const DirectX::XMFLOAT3& sl_root,float radius);
unsigned mesh_lod(float pixels,std::optional<unsigned> previous={});
struct MeshLodDemand {
    unsigned lod=3;
    bool initialized=false;
    std::optional<std::chrono::steady_clock::time_point> downgrade;
    unsigned select(float pixels,std::chrono::steady_clock::time_point now);
};
unsigned system_lod(const AvatarDefinition&,std::string_view type,float pixels,std::optional<unsigned> previous={});
}
