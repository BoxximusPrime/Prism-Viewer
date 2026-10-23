#pragma once
#include "llprojectorbenefit.h"

namespace LLProjectorResolve
{
struct Rect
{
    int left = 0, bottom = 0, right = 0, top = 0;
    bool empty() const { return left >= right || bottom >= top; }
    bool full(int width, int height) const
    { return left == 0 && bottom == 0 && right == width && top == height; }
    void include(const Rect& other)
    {
        if (other.empty()) return;
        if (empty()) { *this = other; return; }
        left = std::min(left, other.left); bottom = std::min(bottom, other.bottom);
        right = std::max(right, other.right); top = std::max(top, other.top);
    }
    Rect expanded(int x, int y, int width, int height) const
    {
        if (empty()) return {};
        return {std::max(0, left-x), std::max(0, bottom-y),
            std::min(width, right+x), std::min(height, top+y)};
    }
};
// Match blurLightF's maximum ceil(2 * sigma), including close-up surface scaling.
constexpr int CLEANUP_RADIUS = 24;
inline Rect project(const glm::dmat4& clipFromTexture, int width, int height)
{
    const Rect full{0, 0, width, height};
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        if (!std::isfinite(clipFromTexture[c][r])) return full;
    LLProjectorBenefit::Polyhedron volume({{0,0,0},{1,1,1}});
    glm::dvec4 nearPlane;
    for (int c=0;c<4;++c) nearPlane[c] = clipFromTexture[c][2]+clipFromTexture[c][3];
    volume.clip(nearPlane);
    if (!volume.valid) return full;
    if (!volume.size) return {};
    glm::dvec2 lo(1.), hi(0.);
    for (size_t f=0;f<volume.size;++f) for (size_t i=0;i<volume.faces[f].size;++i)
    {
        const auto p = clipFromTexture * glm::dvec4(volume.faces[f].points[i], 1.);
        if (!std::isfinite(p.w) || p.w <= 1.e-7) return full;
        const glm::dvec2 uv = glm::dvec2(p)/p.w*.5+.5;
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return full;
        lo = glm::min(lo, uv); hi = glm::max(hi, uv);
    }
    if (hi.x < 0. || hi.y < 0. || lo.x > 1. || lo.y > 1.) return {};
    lo = glm::clamp(lo, glm::dvec2(0.), glm::dvec2(1.));
    hi = glm::clamp(hi, glm::dvec2(0.), glm::dvec2(1.));
    // Outward pixels cover raster/matrix roundoff without shrinking beam edges.
    return Rect{int(std::floor(lo.x*width)), int(std::floor(lo.y*height)),
        int(std::ceil(hi.x*width)), int(std::ceil(hi.y*height))}.expanded(2,2,width,height);
}
}
