#define near
#include "llprojectorbenefit.h"
#undef near
#include <glm/gtc/matrix_transform.hpp>
#include <cassert>
#include <iostream>
#include <chrono>
using namespace LLAlphaLightSelection;
int main()
{
    Candidate light; light.position = {0,0,-5}; light.radius=10; light.falloff=0;
    auto view=glm::perspective(glm::radians(90.),1.,.1,100.);
    Bounds box{{-1,-1,-5},{1,1,-4}};
    auto estimate=[&](Bounds b, Vec3 color=Vec3{1,1,1}) {return LLProjectorBenefit::estimate(light,b,view,color);};
    auto white=estimate(box), red=estimate(box,{1,0,0}), blue=estimate(box,{0,0,1});
    assert(white.valid && !white.fallback && white.coverage>0 && white.coverage<1);
    assert(red.peak==blue.peak && red.luminance>blue.luminance);
    auto dim=estimate(box,{.01f,.01f,.01f});
    assert(white.peak*white.coverage>dim.peak*dim.coverage*10);
    auto fallback=estimate({}); assert(fallback.fallback && fallback.valid && fallback.nearPlane && fallback.coverage==1);
    assert(estimate({{30,30,-5},{31,31,-4}}).coverage==0);
    assert(estimate({{-1,-1,3},{1,1,4}}).coverage==0);
    light.position={0,0,-1}; light.radius=10;
    auto near=estimate({{-.2f,-.2f,-.2f},{.2f,.2f,.2f}});assert(near.nearPlane && near.coverage==1);
    auto partial=estimate({{.05f,-.01f,-.2f},{.06f,.01f,.2f}});
    assert(partial.nearPlane && partial.coverage>0 && partial.coverage<.1);
    auto ground=LLProjectorBenefit::groundBounds({0,0,1500},20,80,128,0);
    assert(!ground.valid());
    ground=LLProjectorBenefit::groundBounds({0,0,30},20,80,128,0);
    assert(ground.valid() && ground.min[2]==20 && ground.max[2]==80);
    assert(!LLProjectorBenefit::groundBounds({0,0,30},20,80,128,128).valid());
    LLProjectorBenefit::ReceiverUnion receivers;
    receivers.include({{100,100,100},{101,101,101}}, {0,0,0}, 5);
    assert(!receivers.bounds.valid() && !receivers.unknown);
    receivers.include({{-1,-1,-1},{1,1,1}}, {0,0,0}, 5);
    assert(receivers.bounds.valid());
    receivers.include({}, {0,0,0}, 5);assert(receivers.unknown);
    LLProjectorBenefit::ReceiverUnion invalidReceiver;
    invalidReceiver.include(box, {NAN,0,0}, 1);assert(invalidReceiver.unknown);
    light.position={10,0,-5}; light.radius=20;
    assert(estimate(box).coverage>0); // Offscreen emitter can illuminate an onscreen receiver.
    light.position={0,0,-5}; light.radius=10;
    auto farther=estimate({{-1,-1,-9},{1,1,-8}});
    assert(farther.attenuation<white.attenuation);
    assert(distanceAttenuation(0,10,0)==2 && distanceAttenuation(10,10,0)==0);
    // Agent-space translation must not change a skybox receiver estimate.
    auto before=estimate(box);
    light.position[2]+=1500;
    Bounds shifted=box;shifted.min[2]+=1500;shifted.max[2]+=1500;
    view=view*glm::translate(glm::dmat4(1.),glm::dvec3(0,0,-1500));
    auto translated=estimate(shifted);
    assert(std::abs(before.coverage-translated.coverage)<1.e-10);
    assert(before.attenuation==translated.attenuation);
    light.position[2]-=1500;
    view=glm::perspective(glm::radians(90.),1.,.1,100.);
    light.projector=true; for(auto& p:light.planes)p={1,0,0,-2};
    assert(estimate(box).coverage==0);
    // A narrow beam entirely inside the receiver needs newly generated cap faces.
    light.planes={{{1,0,0,.1f},{-1,0,0,.1f},{0,1,0,.1f},{0,-1,0,.1f},{0,0,-1,-1},{0,0,1,10}}};
    const auto narrow=estimate(box);
    light.projector=false;const auto broad=estimate(box);light.projector=true;
    assert(narrow.valid && narrow.coverage>0 && narrow.coverage < broad.coverage*.02);
    assert(std::abs(narrow.coverage-.000625)<1.e-7);
    std::reverse(light.planes.begin(),light.planes.end());
    assert(std::abs(estimate(box).coverage-narrow.coverage)<1.e-7);
    for (auto& plane:light.planes) for (auto& component:plane) component*=7;
    assert(std::abs(estimate(box).coverage-narrow.coverage)<1.e-7);
    const auto planar=estimate({{-1,-1,-4},{1,1,-4}});
    assert(planar.valid && std::abs(planar.coverage-.000625)<1.e-7);
    std::reverse(light.planes.begin(),light.planes.end());
    // Intersection outside the view must not count a visible part of the original box.
    light.planes[0]={1,0,0,-8};light.planes[1]={-1,0,0,9};
    assert(estimate({{-10,-1,-5},{10,1,-4}}).coverage==0);
    light.planes[0]={0,0,0,0};assert(!estimate(box).valid);
    light.projector=false;light.radius=0;assert(!estimate(box).valid);
    light.radius=10; light.falloff=-1;assert(!estimate(box).valid);
    light.falloff=0;assert(!estimate(box,{NAN,0,0}).valid);
    assert(!estimate(box,{-1,0,0}).valid);
    assert(estimate(box,{100,100,100}).peak==1);
    const auto matrix=glm::mat4(view);
    const auto planes=projectorPlanes(&matrix[0][0]);
    for (int i=0;i<6;++i) for (float v:planes[i]) assert(std::isfinite(v));
    const glm::mat4 zero(0.f);assert(std::isnan(projectorPlanes(&zero[0][0])[0][0]));
    light.projector=true;light.planes={{{1,0,0,.1f},{-1,0,0,.1f},{0,1,0,.1f},{0,-1,0,.1f},{0,0,-1,-1},{0,0,1,10}}};
    volatile double checksum=0.;const auto begin=std::chrono::steady_clock::now();
    for (int i=0;i<10000;++i) { light.position[0]=float(i%7)*.001f;checksum+=estimate(box).coverage; }
    const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
    std::cout << "Convex coverage microbenchmark us/query=" << elapsed/10000 << " checksum=" << checksum << " (CPU fixture, not viewer performance)\n";

    light.projector=false;light.position={0,0,-5};light.radius=10;
    LLProjectorBenefit::Frame frame(true,view,1000000);
    auto* source=frame.source(1);source->light=light;source->color={1,1,1};source->initialized=true;
    double exhaustive=0.;
    for (int i=0;i<300;++i)
    {
        const float x=float(i%20)*.1f-1.f,z=-float(i/20)*.2f-3.f;
        Bounds bounds{{x,-.2f,z-.1f},{x+.1f,.2f,z}};
        const auto e=estimate(bounds),u=LLProjectorBenefit::estimate(light,bounds,view,{1,1,1},true);
        assert(u.coverage*u.attenuation+1.e-5>=e.coverage*e.attenuation);
        exhaustive=std::max(exhaustive,e.coverage*e.attenuation);
        frame.add(*source,bounds,false);frame.add(*source,bounds,false);
    }
    frame.finish();assert(frame.usable() && frame.duplicates==300 && frame.exactQueries<300);
    assert(std::abs(source->best.coverage*source->best.attenuation-exhaustive)<1.e-10);
    LLProjectorBenefit::Frame exhausted(true,view,1000000);exhausted.exactBudget=0;
    auto* eSource=exhausted.source(1);eSource->light=light;eSource->color={1,1,1};
    exhausted.add(*eSource,box,false);exhausted.finish();assert(!exhausted.usable()&&!exhausted.complete);
    LLProjectorBenefit::Frame unknown(true,view,1000000);
    auto* uSource=unknown.source(1);uSource->light=light;uSource->color={1,1,1};
    unknown.add(*uSource,{},false);unknown.finish();assert(unknown.complete&&!unknown.usable()&&unknown.unknownRelevant);
    LLProjectorBenefit::Frame empty(true,view,1000000);
    auto* zSource=empty.source(1);zSource->light=light;zSource->color={1,1,1};
    empty.add(*zSource,{},true);empty.finish();assert(empty.usable()&&zSource->best.coverage==0.);
    std::cout << "Typed collector exact=" << frame.exactQueries << " upper=" << frame.upperQueries << " pruned=" << frame.pruned << " duplicates=" << frame.duplicates << "\n";
    LLProjectorBenefit::Frame limited(true,view,1000000);limited.pairBudget=1;
    auto* limitedSource=limited.source(1);limitedSource->light=light;limitedSource->color={1,1,1};
    limited.add(*limitedSource,box,false);limited.add(*limitedSource,{{0,0,-4},{1,1,-3}},false);
    limited.finish();assert(!limited.usable() && !limited.complete);
    LLProjectorBenefit::Frame sourceLimit(true,view,1000000);
    for (uintptr_t i=1;i<=128;++i) assert(sourceLimit.source(i));
    assert(!sourceLimit.source(129) && !sourceLimit.complete);
    // Randomized boxes cross the camera/near plane and narrow projector beam.
    unsigned seed=7;
    auto random=[&]() {seed=1664525u*seed+1013904223u;return float(seed%10000)/1000.f-5.f;};
    light.projector=true;
    light.planes={{{1,0,0,.1f},{-1,0,0,.1f},{0,1,0,.1f},{0,-1,0,.1f},{0,0,-1,-1},{0,0,1,10}}};
    for(int i=0;i<2000;++i) {
        Vec3 a{random(),random(),random()},b{random(),random(),random()};Bounds bounds;
        bounds.include(a);bounds.include(b);
        LLProjectorBenefit::Polyhedron clipped(bounds);
        glm::dvec4 plane(random(),random(),random(),random());
        if (glm::length(glm::dvec3(plane)) > 0.)
        {
            plane /= glm::length(glm::dvec3(plane));
            clipped.clip(plane); assert(clipped.valid);
            for (size_t f=0;f<clipped.size;++f) for (size_t v=0;v<clipped.faces[f].size;++v)
                assert(glm::dot(glm::dvec3(plane),clipped.faces[f].points[v])+plane.w >= -1.01e-7);
        }
        const auto exact=estimate(bounds),upper=LLProjectorBenefit::estimate(light,bounds,view,{1,1,1},true);
        assert(exact.valid && upper.valid);
        assert(upper.coverage*upper.attenuation+1.e-5>=exact.coverage*exact.attenuation);
    }
    view[0][0]=NAN;assert(!estimate(box).valid);
    std::cout << "PASS: benefit coverage, attenuation, saturation, clipping, fallback and invalid inputs\n";
}
