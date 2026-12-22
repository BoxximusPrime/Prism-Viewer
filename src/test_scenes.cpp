#include "test_scenes.h"
#include "runtime_paths.h"
#include "world_replay.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <tuple>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace prism::test_scenes {
namespace {
using json=nlohmann::json;
std::optional<std::array<float,3>> vector3(const json& value) {
    if(!value.is_array() || value.size()!=3)return std::nullopt;
    std::array<float,3> out{};
    for(unsigned i=0;i<3;++i) {if(!value[i].is_number())return std::nullopt;out[i]=value[i].get<float>();if(!std::isfinite(out[i]))return std::nullopt;}
    return out;
}
std::optional<Scene> read(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);if(!file)return std::nullopt;
    const auto data=json::parse(file,nullptr,false);
    if(!data.is_object() || !data.value("events",json()).is_string())return std::nullopt;
    Scene scene;scene.name=path.stem().string();scene.title=data.value("title",scene.name);
    if(const auto& order=data.value("order",json());order.is_number_integer())scene.order=order.get<int>();
    scene.events=path.parent_path()/std::filesystem::path(data["events"].get<std::string>()).filename();
    if(const auto& at=data.value("day_position",json());at.is_number())scene.day_position=std::clamp(at.get<float>(),0.f,1.f);
    if(const auto& sun=data.value("sun",json());sun.is_array() && sun.size()==2 && sun[0].is_number() && sun[1].is_number())
        scene.sun=std::array{sun[0].get<float>(),std::clamp(sun[1].get<float>(),-10.f,90.f)};
    if(const auto& settings=data.value("settings",json());settings.is_object())scene.settings=settings;
    for(const auto& entry:data.value("views",json::array())) {
        if(!entry.is_object() || !entry.value("name",json()).is_string())continue;
        const auto position=vector3(entry.value("position",json())),look_at=vector3(entry.value("look_at",json()));
        if(!position || !look_at)continue;
        View view{entry["name"].get<std::string>(),entry.value("label",entry["name"].get<std::string>()),*position,*look_at};
        if(const auto& fov=entry.value("fov",json());fov.is_number())view.fov=std::clamp(fov.get<float>(),1.f,140.f);
        if(const auto& settings=entry.value("settings",json());settings.is_object())view.settings=settings;
        scene.views.push_back(std::move(view));
    }
    return scene;
}
}
const View* Scene::view(std::string_view name) const {
    const auto found=std::ranges::find_if(views,[&](const View& v){return v.name==name;});
    return found==views.end() ? nullptr : &*found;
}
std::filesystem::path folder() {return std::filesystem::path(PRISM_TEST_SCENES);}
std::vector<Scene> list() {
    std::vector<Scene> scenes;std::error_code error;
    for(const auto& entry:std::filesystem::directory_iterator(folder(),error)) {
        if(entry.path().extension()!=".json")continue;
        if(auto scene=read(entry.path());scene && std::filesystem::exists(scene->events,error))scenes.push_back(std::move(*scene));
    }
    std::ranges::sort(scenes,[](const Scene& a,const Scene& b){return std::tie(a.order,a.name)<std::tie(b.order,b.name);});
    return scenes;
}
std::optional<Scene> find(std::string_view name) {
    for(auto& scene:list())if(scene.name==name)return std::move(scene);
    return std::nullopt;
}
std::optional<std::vector<session::Event>> load(const Scene& scene,std::uint64_t generation,const View* view) {
    auto events=world::load_replay(scene.events);
    if(!events)return std::nullopt;
    for(auto& event:*events) {
        event.generation=generation;
        if(!view || !event.world)continue;
        if(auto* movement=std::get_if<session::Movement>(&*event.world)) {
            // The first view is the camera 2 m above the replay's agent (WorldScene's camera change), facing look_at.
            const auto& p=view->position;const auto& at=view->look_at;
            std::array<float,3> d{at[0]-p[0],at[1]-p[1],at[2]-p[2]};
            const float length=std::hypot(d[0],d[1],d[2]);
            if(!(length>1e-4f))continue;
            movement->position={p[0],p[1],p[2]-2.f};
            for(unsigned i=0;i<3;++i)movement->look_at[i]=d[i]/length;
        }
    }
    return events;
}
std::optional<std::array<std::uint8_t,3>> colour(const session::Uuid& id) {
    if(id[3]!=0xC0 || std::any_of(id.begin()+4,id.end(),[](auto b){return b!=0;}))return std::nullopt;
    return std::array{id[2],id[1],id[0]};
}
// A scene's own picture for a texture (the sky's sun, moon, stars and clouds): textures/<id>.tga beside the scenes,
// 32 bits a pixel, uncompressed, top row first.
std::shared_ptr<texture::Image> picture(const session::Uuid& id) {
    constexpr char digits[]="0123456789abcdef";std::string name;
    for(std::size_t i=0;i<id.size();++i) {if(i==4 || i==6 || i==8 || i==10)name+='-';name+=digits[id[i]>>4];name+=digits[id[i]&15];}
    std::ifstream file(folder()/"textures"/(name+".tga"),std::ios::binary);if(!file)return {};
    std::array<std::uint8_t,18> head{};file.read(reinterpret_cast<char*>(head.data()),head.size());
    const unsigned width=head[12]|head[13]<<8,height=head[14]|head[15]<<8;
    if(!file || head[0] || head[1] || head[2]!=2 || head[16]!=32 || !(head[17]&32) || !width || !height || width>1024 || height>1024 ||
       width%4 || height%4)return {};
    auto image=std::make_shared<texture::Image>();image->width=width;image->height=height;image->rgba.resize(std::size_t(width)*height*4);
    file.read(reinterpret_cast<char*>(image->rgba.data()),std::streamsize(image->rgba.size()));if(!file)return {};
    for(std::size_t i=0;i<image->rgba.size();i+=4) {std::swap(image->rgba[i],image->rgba[i+2]);if(image->rgba[i+3]!=255)image->opaque=false;}
    return image;
}
streaming::Sources sources() {
    streaming::Sources source;
    source.texture_lookup=[](const session::Uuid& id,std::stop_token) {
        const auto rgb=colour(id);
        if(!rgb) {
            if(auto stored=picture(id))return texture::Asset{texture::State::ready,std::move(stored)};
            return texture::Asset{texture::State::unavailable};
        }
        auto image=std::make_shared<texture::Image>();
        image->width=image->height=8;image->rgba.resize(8*8*4);
        for(std::size_t i=0;i<image->rgba.size();i+=4) {
            image->rgba[i]=(*rgb)[0];image->rgba[i+1]=(*rgb)[1];image->rgba[i+2]=(*rgb)[2];image->rgba[i+3]=255;
        }
        return texture::Asset{texture::State::ready,std::move(image)};
    };
    return source;
}
bool relaunch(const std::vector<std::wstring>& arguments) {
    wchar_t module[MAX_PATH*4];
    const auto length=GetModuleFileNameW(nullptr,module,DWORD(std::size(module)));
    if(!length || length>=std::size(module))return false;
    std::wstring command=L"\""+std::wstring(module,length)+L"\"";
    for(const auto& argument:arguments)command+=L" \""+argument+L"\"";
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    if(!CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&process))return false;
    CloseHandle(process.hThread);CloseHandle(process.hProcess);
    return true;
}
}
