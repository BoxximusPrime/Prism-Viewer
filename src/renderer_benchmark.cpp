#include "renderer_benchmark.h"
#include "runtime_paths.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace prism {
using namespace DirectX;
namespace {
void require(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
std::shared_ptr<MeshData> box() {
    auto mesh=std::make_shared<MeshData>();mesh->name="shadow cube";
    for(auto n:{XMFLOAT3{1,0,0},XMFLOAT3{-1,0,0},XMFLOAT3{0,1,0},XMFLOAT3{0,-1,0},XMFLOAT3{0,0,1},XMFLOAT3{0,0,-1}}) {
        const auto normal=XMLoadFloat3(&n);
        const auto t=XMVector3Normalize(XMVector3Cross(std::abs(n.y)>.5f ? XMVectorSet(0,0,1,0) : XMVectorSet(0,1,0,0),normal));
        const auto b=XMVector3Cross(normal,t);const auto first=unsigned(mesh->vertices.size());
        for(auto uv:{XMFLOAT2{0,0},XMFLOAT2{1,0},XMFLOAT2{1,1},XMFLOAT2{0,1}}) {
            XMFLOAT3 p;XMStoreFloat3(&p,(normal+t*(uv.x*2-1)+b*(uv.y*2-1))*.5f);mesh->vertices.push_back({p,n,uv});
        }
        const auto index=unsigned(mesh->indices.size());
        for(auto i:{0u,1u,2u,0u,2u,3u})mesh->indices.push_back(first+i);
        mesh->sections.push_back({first,4,index,6});
    }
    return mesh;
}
std::shared_ptr<MeshData> floor_mesh() {
    auto m=std::make_shared<MeshData>();m->name="shadow receiver";
    m->vertices={{{-1,0,-1},{0,1,0},{0,0}},{{-1,0,1},{0,1,0},{0,1}},{{1,0,1},{0,1,0},{1,1}},{{1,0,-1},{0,1,0},{1,0}}};
    m->indices={0,1,2,0,2,3};m->sections={{0,4,0,6}};return m;
}
FrameLighting test_lighting() {
    auto env=lighting::midday_environment();env.sun_direction={0,.37139067f,-.92847669f};
    env.sun_color={1,1,1};env.horizon=env.zenith=env.ground={.08f,.08f,.08f};return {env,{}};
}
}
void renderer_shadow_benchmark(HWND window,unsigned width,unsigned height,bool indirect,shadows::Mode mode,const std::filesystem::path& root,double seconds,unsigned probes,float probe_hold,const ShadingBenchmark* shading) {
    const auto without=[&](std::string_view name) {
        if(!shading)return false;
        for(std::size_t at=0;at<=shading->off.size();) {
            const auto end=std::min(shading->off.find(',',at),shading->off.size());
            if(std::string_view(shading->off).substr(at,end-at)==name)return true;
            at=end+1;
        }
        return false;
    };
    const auto asked=without; // the same list also names additions: far-first, walls, ssgi, ssr
    Renderer r(window,width,height,{}, {},true,64,indirect);r.set_shadow_mode(mode);r.set_occlusion_enabled(false);
    const auto cube=r.add_mesh(box()),ground=r.add_mesh(floor_mesh());require(cube && ground,"benchmark mesh admission failed");
    // The probe scenario stands in for a still, busy region: 9,000 retained objects around the
    // camera, most of them outside the main view and inside some probe's.
    const unsigned columns=probes ? 60 : 30,count=probes ? 9000 : 1200;
    std::vector<Instance> objects(count+1);
    objects[0].id=1;objects[0].mesh=*ground;objects[0].position={0,-.5f,36};objects[0].scale={50,1,60};objects[0].faces.resize(1);
    for(unsigned i=1;i<objects.size();++i) {
        const unsigned place=asked("far-first") ? count-i : i-1;
        auto& o=objects[i];o.id=i+1;o.mesh=*cube;o.position={(float(place%columns)-(columns-1)*.5f)*1.5f,0,float(place/columns)*1.5f-(probes ? 100.f : 0.f)};
        o.faces.resize(6);for(auto& face:o.faces)face.color={.6f,.6f,.6f,shading && i%8==0 && !without("blend") ? .5f : 1.f};
        if(probes) {o.render_identity=i+1;o.content_revision=1;}
    }
    if(probes) {objects[0].render_identity=1;objects[0].content_revision=1;}
    // Thirty walls one behind the other across the view, to see what hidden surfaces cost.
    if(asked("walls"))for(unsigned k=0;k<30;++k) {
        Instance wall;wall.id=20000+k;wall.mesh=*cube;wall.scale={400,400,.2f};
        wall.position={0,0,40+2.f*float(asked("far-first") ? 29-k : k)};
        wall.faces.resize(6);wall.render_identity=20000+k;wall.content_revision=1;objects.push_back(wall);
    }
    if(shading) {
        // Real content is textured legacy and PBR surfaces, which take the shader's full lit path
        // (probes, haze, environment reflections); a bare face colour takes the short fixture path.
        const auto image=[&](bool normal) {
            auto im=std::make_shared<texture::Image>();im->width=im->height=1024;im->rgba.resize(1024*1024*4);
            for(unsigned y=0;y<1024;++y)for(unsigned x=0;x<1024;++x) {
                auto* p=&im->rgba[(y*1024+x)*4];const bool check=((x>>6)^(y>>6))&1;const unsigned grain=(x*73u^y*151u)&31u;
                if(normal) {p[0]=std::uint8_t(120+(grain&15));p[1]=std::uint8_t(120+(grain>>1));p[2]=255;p[3]=check ? 200 : 120;}
                else {p[0]=std::uint8_t((check ? 190 : 120)+grain);p[1]=std::uint8_t((check ? 170 : 130)+grain);p[2]=std::uint8_t((check ? 150 : 140)+grain);p[3]=255;}
            }
            const auto handle=r.add_texture(im);require(bool(handle),"benchmark texture not admitted");return *handle;
        };
        const auto base=image(false),normal=image(true);
        const auto surface=[&](material::SurfaceModel model,float gloss,float environment,float alpha) {
            auto s=std::make_shared<material::BoundSurface>();s->model=model;
            s->alpha=alpha<1 ? material::SurfaceAlpha::blend : material::SurfaceAlpha::opaque;s->base_color={1,1,1,alpha};
            s->textures[unsigned(material::SurfaceSlot::base_color)]={base,{},material::SamplingClass::color,true};
            s->textures[unsigned(material::SurfaceSlot::normal)]={normal,{},material::SamplingClass::data,true};
            s->metallic=.2f;s->roughness=.5f;s->legacy_exponent=gloss;s->legacy_environment=environment;
            return std::shared_ptr<const material::BoundSurface>(std::move(s));
        };
        // Plain legacy, legacy with an environment reflection, PBR, and blended legacy.
        const std::array surfaces{surface(material::SurfaceModel::legacy,.4f,0,1),surface(material::SurfaceModel::legacy,.6f,.4f,1),
            surface(material::SurfaceModel::pbr,0,0,1),surface(material::SurfaceModel::legacy,.4f,0,.5f)};
        for(unsigned i=0;i<objects.size();++i)for(auto& face:objects[i].faces) {
            face.color={1,1,1,1};face.surface=surfaces[i && i%8==0 && !without("blend") ? 3 : i%3];
        }
    }
    Camera camera{{0,16,-28},0,-.24f};auto light=test_lighting();
    if(shading)camera={{0,12,-34},0,-.62f}; // looking down, so surfaces fill the view
    std::vector<SceneProbe> probe_list(probes);std::vector<SceneLight> lights(shading ? (without("lights") ? 0 : 128) : probes ? 12 : 0);
    std::optional<std::uint64_t> projector_image;
    if(shading && !lights.empty() && !without("projectors")) {
        auto white=std::make_shared<texture::Image>();white->width=white->height=1;white->rgba={255,255,255,255};
        projector_image=r.add_texture(white);require(bool(projector_image),"benchmark projector texture not admitted");
    }
    for(unsigned i=0;i<probes;++i) {
        auto& p=probe_list[i];p.id=50000+i;p.lifetime=1;p.position={(float(i%2)-.5f)*40,6,float(i/2)*40-60};p.scale={60,60,60};
    }
    for(unsigned i=0;i<lights.size();++i) {
        auto& l=lights[i];l.id=60000+i;l.position={(float(i%4)-1.5f)*12,5,float(i/4)*20-20};l.color={1,.8f,.6f};l.radius=10;l.falloff=.5f;
        if(!shading)continue;
        // Sixteen across and eight deep over the part of the field in view, every fourth a lamp shining down.
        l.position={(float(i%16)-7.5f)*5.5f,6,float(i/16)*18-30};
        if(i%4==1 && projector_image) {l.scale={1,.2f,1};l.projector=true;l.projector_params={1.2f,0,0};l.projector_texture=*projector_image;}
    }
    if(shading) {
        auto settings=r.shadow_settings();settings.projectors=without("projector-shadows") ? 0.f : 8.f;settings.projector_quality=2;
        if(without("soft"))settings.softness=0;
        settings.contact=!without("contact");settings.projector_contact=settings.contact && !without("projector-contact");r.set_shadow_settings(settings);
        if(shading->environment)light.environment=*shading->environment;
        light.temporal_aa=!without("taa");light.contact_shadows=settings.contact;
        light.ambient_occlusion={.enabled=!without("ao"),.strength=1.3f,.radius=2.3f,.falloff=.6f,.contrast=2.2f};
        light.volumetric_fog.enabled=shading->environment.has_value() && !without("fog");light.volumetric_fog.start=9;
        light.reflection_probes=!without("probes");
        light.screen_gi.enabled=asked("ssgi");light.screen_reflections.enabled=asked("ssr");
    }
    if(probes) {light.lights=lights;light.probes=probe_list;light.automatic_probes=true;light.static_scene_revision=1;light.epoch=1;light.probe_refresh_hold=probe_hold;}
    const auto sun=light.environment.sun_direction;unsigned ticks=0;
    // Probes are scheduled by the frame's time, so this scenario runs on the clock.
    const auto started=std::chrono::steady_clock::now();
    const auto time=[&] {return probes ? std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count() : 0.;};
    // What a region's day cycle and a turning lamp do to the frame's lighting: both differ on every frame.
    const auto animate=[&] {
        if(!probes || shading)return;
        const float angle=float(++ticks)*2e-6f;
        light.environment.sun_direction={sun.x*std::cos(angle)-sun.y*std::sin(angle),sun.x*std::sin(angle)+sun.y*std::cos(angle),sun.z};
        lights[0].position.x=-18+4*std::sin(float(ticks)*.05f);
    };
    const auto draw=[&]{animate();r.draw(objects,camera,time(),0,false,false,nullptr,false,&light,std::chrono::steady_clock::now());};
    for(unsigned i=0;i<(probes ? 1500u : 300u);++i)draw();
    require(r.mesh_ready(*cube)&&r.mesh_ready(*ground)&&(!indirect||(r.index_page_ready(*cube)&&r.index_page_ready(*ground))),"benchmark resources not settled");
    if(shading) {
        // What the scenario looks like, beside its captures.
        std::filesystem::create_directories(root);
        save_bmp(root/"shading-benchmark.bmp",width,height,r.draw(objects,camera,time(),0,true,false,nullptr,false,&light,std::chrono::steady_clock::now()));
    }
    auto meta=r.performance_device();meta["scenario"]=probes ? "9000 six-section cubes, static probes and the automatic one, drifting sun, one moving light, static camera, no occlusion, no UI" :
        "1200 six-section cubes, static camera, opaque, no occlusion, no UI";
    meta["probes"]=probes;meta["probe_refresh_hold"]=probe_hold;
    if(shading) {
        meta["scenario"]="9000 six-section cubes (one in eight blended), 128 lights of which 32 projectors, 8 projector shadows, 6 static probes and the automatic one, static camera, no occlusion, no UI";
        meta["shading_off"]=shading->off;meta["region_sky"]=shading->environment.has_value();
        meta["projector_lights"]=r.lighting_counts().projectors;meta["selected_lights"]=r.lighting_counts().selected;
    }
    meta["viewport"]={width,height};meta["vsync"]=false;meta["shadow_mode"]=unsigned(mode);meta["source"]="synthetic shadow submission fixture";
    std::array<wchar_t,32768> executable{};
    const auto length=GetModuleFileNameW(nullptr,executable.data(),DWORD(executable.size()));
    require(length>0 && length<executable.size(),"benchmark executable path unavailable");
    meta["build"]=performance_build_fingerprint({std::filesystem::path(executable.data()),PRISM_VS_PATH,PRISM_PS_PATH,PRISM_INDIRECT_VS_PATH,PRISM_INDIRECT_PS_PATH,
        PRISM_SHADOW_DIRECT_OPAQUE_VS_PATH,PRISM_SHADOW_DIRECT_MASK_VS_PATH,PRISM_SHADOW_DIRECT_MASK_PS_PATH,
        PRISM_SHADOW_INDIRECT_OPAQUE_VS_PATH,PRISM_SHADOW_INDIRECT_MASK_VS_PATH,PRISM_SHADOW_INDIRECT_MASK_PS_PATH});
    require(r.performance_capture().start(root,meta,seconds),"benchmark capture did not start");
    auto previous=std::chrono::steady_clock::now();
    while(r.performance_capture().recording()) {
        const auto now=std::chrono::steady_clock::now();animate();
        r.draw(objects,camera,time(),std::chrono::duration<double,std::milli>(now-previous).count(),false,false,nullptr,false,&light,now);previous=now;
    }
    r.finish();r.performance_capture().finish();
    require(r.performance_capture().state()==PerformanceCapture::State::saved,"benchmark capture did not save");
    std::cout<<"Shadow benchmark: "<<r.performance_capture().directory()<<'\n';
}
}
