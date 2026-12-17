#pragma once

#include "prim_geometry.h"
#include "scene.h"
#include <DirectXMath.h>
#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace prism::world {

// Flexible prims ("Flexible path" in the Build window's Features tab): a straight prim the viewer bends each
// frame as a chain of sections pulled by gravity, the script's force, its own stiffness and drag, simulated as
// the reference viewer's LLVolumeImplFlexible (llflexibleobject.cpp) does. Its mesh is built once, straight
// (make_geometry), with every vertex skinned to the ring it stands on (flexible_influences); each frame the
// simulation gives every ring a rigid transform (FlexibleBody::step), drawn as any skin is.

// The flexible parameter block, decoded (LLFlexibleObjectData::unpack). `softness` is the reference viewer's
// simulate LOD: 1<<softness sections are simulated, and the drawn rings are interpolated between them.
struct FlexibleSettings {
    unsigned softness=2;
    float tension=1,drag=2,gravity=.3f,wind=0;
    Vec3 force{};
    bool operator==(const FlexibleSettings&) const = default;
};
// Without a block, the reference viewer's defaults (FLEXIBLE_OBJECT_DEFAULT_*).
FlexibleSettings flexible_settings(const std::optional<FlexibleParams>&);

// What the scene needs to bend one flexible prim: its settings and the size its mesh was built at (metres,
// Second Life's x, y and z; z is the length).
struct FlexiblePrim {
    FlexibleSettings settings;
    Vec3 size{1,1,1};
    bool operator==(const FlexiblePrim&) const = default;
};

// Each vertex of a flexible prim's mesh (make_geometry, kind flexible) to the ring it stands on, by its height.
std::shared_ptr<const std::vector<mesh::Influence>> flexible_influences(const MeshData&,float length);
// The straight pose: every ring where the mesh was built. `faces`: the mesh's section count.
std::shared_ptr<const SkinPose> flexible_rest(const Vec3& size,std::size_t faces);

// One flexible prim's simulated sections, kept from frame to frame.
class FlexibleBody {
public:
    // Advances by `seconds` with the prim standing at `position` turned by `rotation` (its centre, in scene axes:
    // y up) and returns its skin. As in the reference viewer it moves at most 60 times a second; between steps,
    // and for a step of no time, the last skin is returned. A body that has not stepped, whose softness changed
    // or whose prim jumped far starts straight.
    std::shared_ptr<const SkinPose> step(float seconds,const DirectX::XMFLOAT3& position,const DirectX::XMFLOAT4& rotation,
                                         const FlexiblePrim&,std::size_t faces);
    void reset() {initialized_=false;skin_.reset();pending_=0;}
private:
    struct Section {
        DirectX::XMFLOAT3 position{},velocity{},direction{0,1,0},derivative{0,1,0};
        DirectX::XMFLOAT4 rotation{0,0,0,1};
    };
    void start(DirectX::FXMVECTOR position,DirectX::FXMVECTOR rotation,float length,unsigned count);
    std::array<Section,flexible_rings> sections_{};
    unsigned count_=0;
    float pending_=0;
    bool initialized_=false;
    std::shared_ptr<const SkinPose> skin_;
};

}
