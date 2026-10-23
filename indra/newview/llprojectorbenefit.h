#pragma once

#include "llalphalightselection.h"
#include <glm/glm.hpp>
#include <map>

// Receiver-benefit proxy, not a visibility or shadow-occlusion test.
namespace LLProjectorBenefit
{
struct ReceiverUnion
{
    LLAlphaLightSelection::Bounds bounds;
    bool unknown = false;
    void include(const LLAlphaLightSelection::Bounds& receiver,
        const LLAlphaLightSelection::Vec3& position, float radius)
    {
        if (!receiver.valid() || !std::isfinite(radius) || radius <= 0.f) { unknown = true; return; }
        for (float value : position) if (!std::isfinite(value)) { unknown = true; return; }
        auto clipped = receiver;
        double distanceSquared = 0.;
        for (int axis = 0; axis < 3; ++axis)
        {
            const double d = std::max({double(receiver.min[axis])-position[axis],
                double(position[axis])-receiver.max[axis], 0.});
            distanceSquared += d*d;
            clipped.min[axis] = std::max(clipped.min[axis], position[axis]-radius);
            clipped.max[axis] = std::min(clipped.max[axis], position[axis]+radius);
        }
        if (distanceSquared < double(radius)*radius && clipped.valid()) bounds.include(clipped);
    }
};
inline LLAlphaLightSelection::Bounds groundBounds(const LLAlphaLightSelection::Vec3& camera,
    float bottom, float top, float distance, float start)
{
    LLAlphaLightSelection::Bounds bounds;
    if (!std::isfinite(bottom) || !std::isfinite(top) || !std::isfinite(distance) ||
        !std::isfinite(start) || distance <= 0.f || start >= distance || bottom >= top) return bounds;
    for (float x : camera) if (!std::isfinite(x)) return bounds;
    for (int axis = 0; axis < 3; ++axis)
    {
        bounds.min[axis] = camera[axis]-distance;
        bounds.max[axis] = camera[axis]+distance;
    }
    bounds.min[2] = std::max(bounds.min[2], bottom);
    bounds.max[2] = std::min(bounds.max[2], top);
    return bounds;
}
// Convex receiver/beam/view intersection. Fixed storage bounds clipping work.
struct Polyhedron
{
    struct Face { std::array<glm::dvec3, 32> points{}; size_t size = 0; };
    std::array<Face, 20> faces{};
    size_t size = 6;
    bool valid = true;
    explicit Polyhedron(const LLAlphaLightSelection::Bounds& box)
    {
        constexpr int indices[6][4] = {{0,2,3,1},{4,5,7,6},{0,1,5,4},
            {2,6,7,3},{0,4,6,2},{1,3,7,5}};
        for (size_t f = 0; f < size; ++f)
        {
            faces[f].size = 4;
            for (int i = 0; i < 4; ++i) for (int axis = 0; axis < 3; ++axis)
                faces[f].points[i][axis] = indices[f][i] & (1 << axis) ? box.max[axis] : box.min[axis];
        }
    }
    void clip(glm::dvec4 plane)
    {
        const double norm = glm::length(glm::dvec3(plane));
        if (!std::isfinite(norm) || norm <= 0.) { valid = false; return; }
        plane /= norm;
        for (int i = 0; i < 4; ++i) if (!std::isfinite(plane[i])) { valid = false; return; }
        if (!valid || !size) return;
        double minimum = std::numeric_limits<double>::infinity(), maximum = -minimum;
        for (size_t f = 0; f < size; ++f) for (size_t i = 0; i < faces[f].size; ++i)
        {
            const double distance = glm::dot(glm::dvec3(plane),faces[f].points[i])+plane.w+1.e-7;
            minimum = std::min(minimum,distance); maximum = std::max(maximum,distance);
        }
        if (minimum >= 0.) return;
        if (maximum < 0.) { size = 0; return; }
        Face cap;
        size_t kept = 0;
        const auto append = [&](Face& face, const glm::dvec3& point)
        {
            if (face.size == face.points.size()) { valid = false; return; }
            face.points[face.size++] = point;
        };
        for (size_t f = 0; f < size; ++f)
        {
            const auto input = faces[f];
            Face output;
            for (size_t i = 0; i < input.size; ++i)
            {
                const auto& a = input.points[i];
                const auto& b = input.points[(i+1)%input.size];
                // Expand half spaces slightly; roundoff must not remove real coverage.
                const double da = glm::dot(glm::dvec3(plane), a)+plane.w+1.e-7;
                const double db = glm::dot(glm::dvec3(plane), b)+plane.w+1.e-7;
                if (da >= 0.) append(output, a);
                if ((da < 0.) != (db < 0.))
                {
                    const auto point = a+(b-a)*(da/(da-db));
                    append(output, point);
                    bool duplicate = false;
                    for (size_t j = 0; j < cap.size; ++j)
                        duplicate |= glm::dot(cap.points[j]-point, cap.points[j]-point) < 1.e-16;
                    if (!duplicate) append(cap, point);
                }
            }
            if (output.size >= 3) faces[kept++] = output;
        }
        size = kept;
        if (cap.size >= 3)
        {
            if (size == faces.size()) { valid = false; return; }
            glm::dvec3 center(0.);
            for (size_t i = 0; i < cap.size; ++i) center += cap.points[i];
            center /= double(cap.size);
            const auto normal = glm::dvec3(plane);
            const auto u = glm::normalize(glm::cross(normal,
                std::abs(normal.x) < .8 ? glm::dvec3(1,0,0) : glm::dvec3(0,1,0)));
            const auto v = glm::cross(normal, u);
            std::array<std::pair<double, glm::dvec3>, 32> ordered;
            for (size_t i = 0; i < cap.size; ++i)
            {
                const auto offset = cap.points[i]-center;
                ordered[i] = {std::atan2(glm::dot(offset,v),glm::dot(offset,u)), cap.points[i]};
            }
            std::sort(ordered.begin(), ordered.begin()+cap.size, [](const auto& a, const auto& b)
            {
                return a.first < b.first;
            });
            for (size_t i = 0; i < cap.size; ++i) cap.points[i] = ordered[i].second;
            faces[size++] = cap;
        }
    }
};
struct Estimate
{
    double coverage = 0., attenuation = 0., peak = 0., luminance = 0.;
    bool fallback = false, nearPlane = false, valid = false;
};
inline Estimate estimate(const LLAlphaLightSelection::Candidate& light,
    const LLAlphaLightSelection::Bounds& receiver, const glm::dmat4& viewProjection,
    const std::array<float, 3>& linearColor, bool upperBound = false)
{
    Estimate result;
    if (!std::isfinite(light.radius) || light.radius <= 0.f ||
        !std::isfinite(light.falloff) || light.falloff <= -1.f) return result;
    for (float value : light.position) if (!std::isfinite(value)) return result;
    for (float value : linearColor) if (!std::isfinite(value) || value < 0.f) return result;
    for (int col = 0; col < 4; ++col) for (int row = 0; row < 4; ++row)
        if (!std::isfinite(viewProjection[col][row])) return result;
    result.peak = std::min(1., double(std::max({linearColor[0], linearColor[1], linearColor[2]})));
    result.luminance = std::min(1., .2126 * linearColor[0] + .7152 * linearColor[1] + .0722 * linearColor[2]);
    result.fallback = !receiver.valid();
    auto clipped = receiver;
    double distanceSquared = 0.;
    for (int axis = 0; axis < 3; ++axis)
    {
        const double lo = double(light.position[axis]) - light.radius;
        const double hi = double(light.position[axis]) + light.radius;
        if (!std::isfinite(float(lo)) || !std::isfinite(float(hi))) return result;
        if (result.fallback) { clipped.min[axis] = float(lo); clipped.max[axis] = float(hi); }
        else
        {
            const double d = std::max({double(receiver.min[axis]) - light.position[axis],
                double(light.position[axis]) - receiver.max[axis], 0.});
            distanceSquared += d * d;
            clipped.min[axis] = std::max(clipped.min[axis], float(lo));
            clipped.max[axis] = std::min(clipped.max[axis], float(hi));
        }
    }
    result.valid = true;
    if (!clipped.valid() || distanceSquared >= double(light.radius) * light.radius) return result;
    if (upperBound)
    {
        if (light.projector) for (const auto& plane : light.planes)
        {
            double maximum = plane[3], norm = 0.;
            for (float v : plane) if (!std::isfinite(v)) { result.valid=false; return result; }
            for (int axis=0; axis<3; ++axis)
            {
                norm += double(plane[axis])*plane[axis];
                maximum += double(plane[axis])*(plane[axis]>=0 ? clipped.max[axis] : clipped.min[axis]);
            }
            if (!(norm>0.)) { result.valid=false; return result; }
            if (maximum < -1.e-5) return result;
        }
        std::array<glm::dvec4,8> corners;
        double minX=1., minY=1., maxX=-1., maxY=-1.;
        bool touchesNear=false;
        for (int i=0;i<8;++i)
        {
            glm::dvec4 point(0.,0.,0.,1.);
            for (int axis=0;axis<3;++axis) point[axis]=(i&(1<<axis))?clipped.max[axis]:clipped.min[axis];
            const auto c=viewProjection*point; corners[i]=c;
            touchesNear |= c.w<=1.e-8 || c.z+c.w<=1.e-7;
            if (c.w>1.e-8)
            {
                minX=std::min(minX,c.x/c.w);maxX=std::max(maxX,c.x/c.w);
                minY=std::min(minY,c.y/c.w);maxY=std::max(maxY,c.y/c.w);
            }
        }
        for (int plane=0;plane<6;++plane)
        {
            bool outside=true;
            for (const auto& c:corners) outside &= c.w+(plane%2?-c[plane/2]:c[plane/2]) < -1.e-5;
            if (outside) return result;
        }
        result.coverage=touchesNear?1.:std::clamp((std::clamp(maxX,-1.,1.)-std::clamp(minX,-1.,1.))*
            (std::clamp(maxY,-1.,1.)-std::clamp(minY,-1.,1.))*.25,0.,1.);
        result.attenuation=LLAlphaLightSelection::distanceAttenuation(std::sqrt(distanceSquared),light.radius,light.falloff);
        return result;
    }
    Polyhedron geometry(clipped);
    if (light.projector) for (const auto& p : light.planes)
        geometry.clip(glm::dvec4(p[0],p[1],p[2],p[3]));
    const auto transposed = glm::transpose(viewProjection);
    for (size_t f = 0; f < geometry.size; ++f) for (size_t i = 0; i < geometry.faces[f].size; ++i)
    {
        const auto p = viewProjection*glm::dvec4(geometry.faces[f].points[i],1.);
        result.nearPlane |= p.z+p.w <= 0.;
    }
    for (int axis = 0; axis < 3; ++axis) for (double sign : {1., -1.})
        geometry.clip(transposed[3]+sign*transposed[axis]);
    if (!geometry.valid) { result.valid = false; return result; }
    double minX = 1., minY = 1., maxX = -1., maxY = -1.;
    glm::dvec3 minimum(std::numeric_limits<double>::infinity());
    glm::dvec3 maximum(-std::numeric_limits<double>::infinity());
    bool visible = false;
    for (size_t f = 0; f < geometry.size; ++f) for (size_t i = 0; i < geometry.faces[f].size; ++i)
    {
        const auto point = geometry.faces[f].points[i];
        const auto c = viewProjection*glm::dvec4(point,1.);
        if (c.w <= 1.e-8) continue;
        visible = true;
        minimum = glm::min(minimum,point); maximum = glm::max(maximum,point);
        minX = std::min(minX,c.x/c.w); maxX = std::max(maxX,c.x/c.w);
        minY = std::min(minY,c.y/c.w); maxY = std::max(maxY,c.y/c.w);
    }
    if (!visible) return result;
    distanceSquared = 0.;
    for (int axis = 0; axis < 3; ++axis)
    {
        const double d = std::max({minimum[axis]-light.position[axis],
            light.position[axis]-maximum[axis],0.});
        distanceSquared += d*d;
    }
    result.attenuation = LLAlphaLightSelection::distanceAttenuation(std::sqrt(distanceSquared), light.radius, light.falloff);
    result.coverage = std::clamp((std::clamp(maxX, -1., 1.) - std::clamp(minX, -1., 1.)) *
        (std::clamp(maxY, -1., 1.) - std::clamp(minY, -1., 1.)) * .25, 0., 1.);
    return result;
}
// Main-frame scratch; independent of viewer objects, automation and serialization.
// shortcut: max contribution undercounts disjoint receivers; replace when a bounded union shows measured scene benefit.
struct Frame
{
    struct BoundsLess
    {
        bool operator()(const LLAlphaLightSelection::Bounds& a,const LLAlphaLightSelection::Bounds& b) const
        { return a.min!=b.min ? a.min<b.min : a.max<b.max; }
    };
    struct Source
    {
        LLAlphaLightSelection::Candidate light;
        std::array<float,3> color{};
        std::map<LLAlphaLightSelection::Bounds,bool,BoundsLess> receivers;
        Estimate best, unknownEstimate;
        bool initialized=false, unknown=false;
    };
    bool enabled, complete=true, unknownRelevant=false;
    size_t pairs=0, duplicates=0, exactQueries=0, upperQueries=0, pruned=0;
    size_t exactBudget=256, pairBudget=4096;
    double pixels;
    glm::dmat4 viewProjection;
    std::map<uintptr_t,Source> sources;
    Frame(bool active,const glm::dmat4& view,double pixelCount):enabled(active),pixels(pixelCount),viewProjection(view) {}
    Source* source(uintptr_t id)
    {
        auto found=sources.find(id);
        if (found!=sources.end()) return &found->second;
        if (sources.size()>=128) { complete=false; return nullptr; }
        return &sources[id];
    }
    void add(Source& source,const LLAlphaLightSelection::Bounds& bounds,bool empty)
    {
        if (empty) return;
        if (!bounds.valid()) { source.unknown=true; return; }
        if (source.receivers.count(bounds)) { ++duplicates; return; }
        if (pairs>=pairBudget) { complete=false; return; }
        source.receivers.emplace(bounds,true);++pairs;
    }
    void finish()
    {
        if (!enabled) return;
        for (auto& entry:sources)
        {
            auto& source=entry.second;
            source.best=estimate(source.light,{},viewProjection,source.color,true);
            if (!source.best.valid) { complete=false; continue; }
            source.best.coverage=source.best.attenuation=0.;source.best.fallback=false;
            if (source.unknown)
            {
                if (exactQueries>=exactBudget) { complete=false; continue; }
                ++exactQueries;
                source.unknownEstimate=estimate(source.light,{},viewProjection,source.color);
                if (!source.unknownEstimate.valid) complete=false;
                unknownRelevant |= source.unknownEstimate.coverage*pixels>=1. &&
                    source.unknownEstimate.attenuation*source.unknownEstimate.peak>0.;
            }
            struct Work { const LLAlphaLightSelection::Bounds* bounds; double upper; };
            std::vector<Work> work;work.reserve(source.receivers.size());
            for (const auto& receiver:source.receivers)
            {
                ++upperQueries;
                const auto upper=estimate(source.light,receiver.first,viewProjection,source.color,true);
                if (!upper.valid) { complete=false; continue; }
                if (upper.coverage*pixels<1.) { ++pruned; continue; }
                work.push_back({&receiver.first,upper.coverage*upper.attenuation});
            }
            std::sort(work.begin(),work.end(),[](const Work& a,const Work& b)
            {
                return a.upper!=b.upper ? a.upper>b.upper : BoundsLess{}(*a.bounds,*b.bounds);
            });
            for (size_t i=0;i<work.size();++i)
            {
                if (work[i].upper+1.e-5 < source.best.coverage*source.best.attenuation)
                { pruned+=work.size()-i;break; }
                if (exactQueries>=exactBudget) { complete=false; break; }
                ++exactQueries;
                const auto candidate=estimate(source.light,*work[i].bounds,viewProjection,source.color);
                if (!candidate.valid) { complete=false; continue; }
                if (candidate.coverage*pixels>=1. && candidate.coverage*candidate.attenuation>
                    source.best.coverage*source.best.attenuation) source.best=candidate;
            }
        }
    }
    bool usable() const { return enabled && complete && !unknownRelevant; }
};

}
