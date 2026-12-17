#pragma once
#include "scene.h"
#include <array>

namespace prism {
struct OccluderTriangle {
    DirectX::XMFLOAT3 a,b,c,d{};
    std::uint32_t section=0;
    float area=0;
    bool quad=false; // Exact pair a-b-c, a-c-d; nonconvex projections fall back to triangles.
};
// An exact subset of the mesh: omitted triangles only reduce culling effectiveness.
std::vector<OccluderTriangle> occluder_triangles(const MeshData&,std::span<const MeshSection>);
bool occluder_material(const FaceMaterial&);
bool occluder_double_sided(const FaceMaterial&);

class OcclusionBuffer {
public:
    static constexpr unsigned extent=128, levels=8, cell_budget=64*1024;
    struct Bounds {int x0=0,y0=0,x1=0,y1=0;float depth=0;bool valid=false;};
    void clear(DirectX::FXMMATRIX view_projection);
    Bounds project(DirectX::XMFLOAT4 sphere) const;
    bool rasterize(const OccluderTriangle&,DirectX::FXMMATRIX world_clip,bool double_sided);
    void build();
    bool occluded(const Bounds&) const;
    unsigned work() const {return work_;}
    bool budget_exhausted() const {return budget_exhausted_;}
private:
    static constexpr unsigned offsets[levels]={0,16384,20480,21504,21760,21824,21840,21844};
    std::array<float,21845> depth_{};
    DirectX::XMFLOAT4X4 view_projection_{};
    unsigned work_=0;
    bool budget_exhausted_=false;
};
}
