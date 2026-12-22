#include "rlv_vision.h"
#include "asset_streamer.h"
#include "inventory.h"
#include "renderer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace prism::rlv {
namespace {
using B=Behaviour;
// @setcam_textures without a texture of its own (rlva-reference.md, section 4).
constexpr Uuid plain_texture{0xd2,0x11,0x44,0x04,0xdd,0x59,0x4a,0x4d,0x8e,0x6c,0x49,0x35,0x9e,0x91,0xbb,0xf0};
constexpr double longest_tween=86400,largest=1e6; // what scripts give is finite; this keeps it so as a float and squared
constexpr unsigned most_spheres=6;                // the engine lets no more be held
constexpr std::uint8_t opaque_alpha=128;          // from here on an overlay stops a click
constexpr auto textures_stay=std::chrono::seconds(1); // see Vision::drawn_texture_
double bounded(double value) {return std::clamp(value,-largest,largest);}
// Exactly N numbers with `/` between them, each a number and nothing else.
template<std::size_t N> std::optional<std::array<double,N>> numbers(std::string_view text) {
    const auto fields=split(text,'/');
    if(fields.size()!=N)return {};
    std::array<double,N> out;
    for(std::size_t i=0;i<N;++i) {const auto value=whole_number(fields[i]);if(!value)return {};out[i]=bounded(*value);}
    return out;
}
// To a hundredth, so that a script's expected output does not depend on the milliseconds it took.
std::string text(double value) {char out[32];value=std::round(value*100)/100;std::snprintf(out,sizeof out,"%.9g",value==0 ? 0. : value);return out;}
template<std::size_t N> std::string text(const std::array<double,N>& values) {
    std::string out;for(const double value:values) {if(!out.empty())out+='/';out+=text(value);}return out;
}
}

// The textures scripts name, by the streamer every other goes through. One that is not there, or not yet, is no_texture.
struct Vision::Textures {
    struct Entry {streaming::Handle<texture::Asset> request;std::shared_ptr<const texture::Image> image;std::uint64_t handle=no_texture;bool failed=false,wanted=false,ready=false;};
    std::map<Uuid,Entry> entries;
    std::vector<std::uint64_t> retiring; // no longer named; removed once the renderer can let them go
    void want(const Uuid& id) {if(id!=Uuid{})entries[id].wanted=true;}
    void update(Renderer& renderer,const streaming::AssetClient& assets) {
        std::erase_if(retiring,[&](std::uint64_t handle) {return renderer.try_remove_texture(handle);});
        for(auto it=entries.begin();it!=entries.end();) {
            auto& entry=it->second;
            if(!entry.wanted) {if(entry.handle!=no_texture)retiring.push_back(entry.handle);it=entries.erase(it);continue;}
            entry.wanted=false;const auto& id=it->first;++it;
            if(entry.handle!=no_texture) {entry.ready=renderer.texture_ready(entry.handle);continue;}
            if(entry.failed || !assets)continue;
            if(!entry.request)entry.request=assets.request_texture(id,{50,2048,texture::Sampling::srgb_mips});
            const auto asset=entry.request.snapshot();
            if(asset.failure==streaming::Failure::context_reset) {entry.request={};continue;} // the request went, not the image
            if(!asset.status().usable() && !asset.status().needs_poll()) {entry.failed=true;continue;}
            if(asset.status().final() && asset.image)if(const auto handle=renderer.add_texture(asset.image)) {entry.handle=*handle;entry.image=asset.image;}
        }
    }
    const Entry* find(const Uuid& id) const {const auto it=entries.find(id);return it!=entries.end() && it->second.ready ? &it->second : nullptr;}
    std::uint64_t handle(const Uuid& id) const {const auto* entry=find(id);return entry ? entry->handle : no_texture;}
};

template<std::size_t N> std::array<double,N> Vision::Moving<N>::at(Clock::time_point now) const {
    const double passed=std::chrono::duration<double>(now-start).count();
    if(!(passed<seconds))return to;
    const double t=std::max(passed,0.)/seconds;std::array<double,N> out;
    for(std::size_t i=0;i<N;++i)out[i]=from[i]+(to[i]-from[i])*t;
    return out;
}

Vision::Vision(Engine& engine,Access access):engine_(engine),access_(std::move(access)),textures_(std::make_unique<Textures>()) {
    for(const std::string_view what:{"mode","origin","color","param","params","distmin","distmax","distextend","valuemin","valuemax","tween"})
        engine_.on_force("setsphere_"+std::string(what),[this,what](const Call& call) {return sphere(call,what);},false);
    for(const std::string_view what:{"alpha","texture","tint","tween"})
        engine_.on_force("setoverlay_"+std::string(what),[this,what](const Call& call) {return overlay(call,what);},false);
    engine_.on_query("getcam_textures",[this](const Call&) -> std::optional<std::string> {
        return engine_.held(B::setcam_textures) ? session::inventory_uuid(world_texture()) : std::string();
    });
    engine_.on_change([this](const Change& change) {
        const auto& object=change.entry.object;
        if(change.entry.behaviour==B::setsphere) {
            if(change.added)spheres_.try_emplace(object);
            else if(!engine_.held_by(B::setsphere,object))spheres_.erase(object); // its values are forgotten with it
        } else if(change.entry.behaviour==B::setoverlay) {
            if(change.added)overlays_.try_emplace(object);
            else if(!engine_.held_by(B::setoverlay,object))overlays_.erase(object);
            choose_overlays();
        }
    });
}
Vision::~Vision()=default;

Result Vision::sphere(const Call& call,std::string_view what) {
    const auto it=spheres_.find(call.object);
    if(it==spheres_.end() || !engine_.held_by(B::setsphere,call.object))return Result::failed;
    auto& s=it->second;const auto time=now();
    const bool given=!call.option.empty(); // without a value it goes back to its default, like any other change
    const auto one=[&](Moving<1>& to,double standard) {
        const auto value=given ? whole_number(call.option) : std::optional(standard);
        if(!value)return Result::option;
        to.set({bounded(*value)},s.tween,time);return Result::ok;
    };
    // A whole number from 0 to `most`.
    const auto choice=[&](unsigned& to,unsigned standard,unsigned most) {
        const auto value=given ? whole_number(call.option) : std::optional(double(standard));
        if(!value || *value<0 || *value>most || *value!=std::floor(*value))return Result::option;
        to=unsigned(*value);return Result::ok;
    };
    if(what=="mode") {
        // One there is no effect for is kept, and nothing is drawn.
        const auto value=given ? whole_number(call.option) : std::optional(0.);
        if(!value || *value!=std::floor(*value))return Result::option;
        s.mode=bounded(*value);return Result::ok;
    }
    if(what=="origin")return choice(s.origin,0,1);
    if(what=="distextend")return choice(s.extend,1,3);
    if(what=="distmin")return one(s.distmin,0);
    if(what=="distmax")return one(s.distmax,0);
    if(what=="valuemin")return one(s.valuemin,1);
    if(what=="valuemax")return one(s.valuemax,1);
    if(what=="tween") {
        const auto value=given ? whole_number(call.option) : std::optional(0.);
        if(!value)return Result::option;
        s.tween=std::clamp(*value,0.,longest_tween);return Result::ok; // what is moving keeps the time it began with
    }
    if(what=="color") {
        const auto value=given ? numbers<3>(call.option) : std::optional(std::array<double,3>{});
        if(!value)return Result::option;
        s.param.set({(*value)[0],(*value)[1],(*value)[2],1},s.tween,time);return Result::ok;
    }
    const auto value=given ? numbers<4>(call.option) : std::optional(std::array<double,4>{});
    if(!value)return Result::option;
    s.param.set(*value,s.tween,time);return Result::ok;
}
Result Vision::overlay(const Call& call,std::string_view what) {
    const auto it=overlays_.find(call.object);
    if(it==overlays_.end() || !engine_.held_by(B::setoverlay,call.object))return Result::failed;
    auto& o=it->second;const auto time=now();const bool given=!call.option.empty();
    if(what=="texture") {
        const auto id=given ? session::parse_uuid(call.option) : std::optional(Uuid{});
        if(!id)return Result::option;
        o.texture=*id;return Result::ok;
    }
    if(what=="alpha") {
        const auto value=given ? whole_number(call.option) : std::optional(1.);
        if(!value)return Result::option;
        o.alpha.set({bounded(*value)},0,time);return Result::ok;
    }
    if(what=="tint") {
        const auto value=given ? numbers<3>(call.option) : std::optional(std::array<double,3>{1,1,1});
        if(!value)return Result::option;
        o.tint.set(*value,0,time);return Result::ok;
    }
    // "[alpha];[r/g/b];seconds": the first two may be left out, and one that can't be read is passed over.
    const auto fields=split(call.option,';');
    const auto seconds=fields.size()==3 ? whole_number(fields[2]) : std::nullopt;
    if(!seconds)return Result::option;
    const double tween=std::clamp(*seconds,0.,longest_tween);
    if(const auto alpha=whole_number(fields[0]))o.alpha.set({bounded(*alpha)},tween,time);
    if(const auto tint=numbers<3>(fields[1]))o.tint.set(*tint,tween,time);
    return Result::ok;
}

// One linkset's overlays are shown: the one's that were, or the first in the list's. The root's is on top.
void Vision::choose_overlays() {
    if(overlays_.empty()) {shown_.clear();return;}
    const auto root=[&](const Uuid& id) {return engine_.host().root ? engine_.host().root(id) : id;};
    const auto listed=engine_.of(B::setoverlay); // oldest first
    std::vector<Uuid> all;
    for(const auto* entry:listed)if(overlays_.contains(entry->object) && std::ranges::find(all,entry->object)==all.end())all.push_back(entry->object);
    if(all.empty()) {shown_.clear();return;}
    const auto stays=std::ranges::find_if(shown_,[&](const Uuid& id) {return overlays_.contains(id);});
    const auto active=root(stays!=shown_.end() ? *stays : all.front());
    std::erase_if(all,[&](const Uuid& id) {return root(id)!=active;});
    if(all.size()>1) {
        std::vector<std::pair<unsigned,Uuid>> links;
        for(const auto& id:all)links.emplace_back(id==active ? 0 : access_.link ? access_.link(id) : 1,id);
        std::ranges::stable_sort(links,std::greater<>{},&std::pair<unsigned,Uuid>::first);
        for(std::size_t i=0;i<all.size();++i)all[i]=links[i].second;
    }
    shown_=std::move(all);
}

void Vision::update(Clock::time_point now) {
    // Prims arrive after they spoke, and a linkset can be linked anew.
    if(!overlays_.empty() && now>=next_choice_) {next_choice_=now+std::chrono::milliseconds(500);choose_overlays();}
}
void Vision::reset() {spheres_.clear();overlays_.clear();shown_.clear();drawn_texture_={};}

Uuid Vision::world_texture() const {
    for(const auto* entry:engine_.of(B::setcam_textures))if(entry->restricts())return entry->has_option && entry->target!=Uuid{} ? entry->target : plain_texture;
    return {};
}
// On at once; off once it has not been held for a while; and another texture when the one before has been there as long.
void Vision::follow_textures(Clock::time_point now) {
    const auto wanted=engine_.held(B::setcam_textures) ? world_texture() : Uuid{};
    if(wanted!=Uuid{})wanted_last_=now;
    if(wanted==drawn_texture_)return;
    if(drawn_texture_==Uuid{} || now-(wanted==Uuid{} ? wanted_last_ : drawn_since_)>=textures_stay) {drawn_texture_=wanted;drawn_since_=now;}
}
// @camdraw...: from the largest of the minimums to the smallest of the maximums, as one more sphere round the head.
std::optional<VisionSphere> Vision::camdraw() const {
    if(!engine_.present(B::camdrawmin) && !engine_.present(B::camdrawmax))return {};
    auto low=engine_.highest(B::camdrawmin),high=engine_.lowest(B::camdrawmax);
    if(!low && !high)return {};
    if(low)low=std::max(*low,.4);
    if(high)high=std::max(*high,low.value_or(.4));
    const auto alpha_low=engine_.highest(B::camdrawalphamin),alpha_high=engine_.lowest(B::camdrawalphamax);
    const double from=std::clamp(alpha_low.value_or(0),0.,1.),to=std::clamp(alpha_high.value_or(1),0.,1.);
    VisionSphere out;out.extend=1;
    // It rises between the two only when both strengths are given and differ. Otherwise there is one shell, at the larger
    // distance; two equal strengths are that strength from the nearer one on.
    const bool gradient=low && high && alpha_low && alpha_high && from!=to,flat=low && alpha_low && alpha_high && from==to;
    const double at=flat ? *low : high.value_or(low.value_or(0));
    out.nearest=float(gradient ? *low : at);out.farthest=float(gradient ? *high : at);
    out.value_near=float(gradient ? from : to);out.value_far=float(to);out.shells=gradient;
    std::array<double,3> colour{1,1,1};bool coloured=false;
    for(const auto* entry:engine_.of(B::camdrawcolor)) {
        if(!entry->restricts())continue;
        const auto value=vector(entry->option,entry->option.find(';')!=std::string::npos ? ';' : '/');
        if(!value)continue;
        coloured=true;for(unsigned i=0;i<3;++i)colour[i]*=std::clamp(double((*value)[i]),0.,1.);
    }
    if(!coloured)colour={};
    out.param={float(colour[0]),float(colour[1]),float(colour[2]),1};
    return out;
}
// Names, hover text and the pointer end at the minimum, also where the one dark shell is at the maximum.
float Vision::sight() const {
    const auto dark=camdraw();
    if(!dark || dark->value_far<=0)return std::numeric_limits<float>::infinity();
    const auto low=engine_.highest(B::camdrawmin);
    return low ? float(std::max(*low,.4)) : dark->nearest;
}

bool Vision::beyond_sight(const DirectX::XMFLOAT3& point) const {
    VisionFrame frame;if(!places_)return false;
    frame.sight=sight();frame.head=places_->head;return frame.beyond_sight(point);
}

VisionFrame Vision::frame(const DirectX::XMFLOAT3& camera,Renderer& renderer,const streaming::AssetClient& assets) {
    VisionFrame out;
    auto& textures=*textures_;
    const bool any=engine_.any(),plain=drawn_texture_!=Uuid{} || (any && engine_.present(B::setcam_textures));
    if(plain) {
        follow_textures(now());out.blank=drawn_texture_!=Uuid{};
        // The one that follows is fetched meanwhile, so that it comes without a white one between.
        textures.want(drawn_texture_);if(engine_.held(B::setcam_textures))textures.want(world_texture());
    }
    if(any) {
        const auto time=now();const auto places=places_.value_or(Places{camera,camera});
        out.self=places.avatar;out.head=places.head;
        if(!spheres_.empty())for(const auto* entry:engine_.of(B::setsphere)) {
            const auto it=spheres_.find(entry->object);
            if(it==spheres_.end() || out.sphere_count>=most_spheres)continue;
            const auto& s=it->second;
            if(s.mode<0 || s.mode>=double(VisionSphere::Mode::count))continue;
            auto& sphere=out.spheres[out.sphere_count++];
            sphere.mode=VisionSphere::Mode(unsigned(s.mode));sphere.camera=s.origin==1;sphere.extend=s.extend;sphere.centre=places.avatar;
            sphere.nearest=float(s.distmin.at(time)[0]);sphere.farthest=std::max(float(s.distmax.at(time)[0]),sphere.nearest);
            sphere.value_near=float(s.valuemin.at(time)[0]);sphere.value_far=float(s.valuemax.at(time)[0]);
            const auto param=s.param.at(time);for(unsigned i=0;i<4;++i)sphere.param[i]=float(param[i]);
        }
        if(auto dark=camdraw()) {dark->centre=places.head;out.spheres[out.sphere_count++]=*dark;out.sight=sight();}
        for(const auto& id:shown_)if(const auto it=overlays_.find(id);it!=overlays_.end())textures.want(it->second.texture);
        textures.update(renderer,assets);
        // More prims of one linkset than are drawn: those on top are.
        const auto skip=shown_.size()>VisionFrame::max_overlays ? shown_.size()-VisionFrame::max_overlays : 0;
        for(std::size_t i=skip;i<shown_.size();++i) {
            const auto it=overlays_.find(shown_[i]);if(it==overlays_.end())continue;
            VisionOverlay layer;layer.texture=textures.handle(it->second.texture);
            layer.alpha=float(std::clamp(it->second.alpha.at(time)[0],0.,1.));
            if(layer.texture==no_texture || layer.alpha<=0)continue;
            const auto tint=it->second.tint.at(time);for(unsigned c=0;c<3;++c)layer.tint[c]=float(std::clamp(tint[c],0.,1.));
            out.overlays[out.overlay_count++]=layer;
        }
        // The least strict of them counts.
        if(const auto distance=engine_.highest(B::setcam_avdist))out.avatar_detail=float(std::clamp(*distance,0.,largest));
        out.self_hidden=engine_.held(B::showself) ? 2 : engine_.held(B::showselfhead) ? 1 : 0;
    } else if(!textures.entries.empty() || !textures.retiring.empty())textures.update(renderer,assets);
    if(out.blank)out.blank_texture=textures.handle(drawn_texture_);
    // A debug setting a script forced (rlv_view.h): kept without a restriction, so asked also when nothing is held. The
    // scene is squares before anything is drawn over it.
    if(const auto squares=engine_.enabled() && access_.squares ? access_.squares() : 1;squares>1) {
        std::move_backward(out.spheres.begin(),out.spheres.begin()+out.sphere_count,out.spheres.begin()+out.sphere_count+1);++out.sphere_count;
        auto& sphere=out.spheres[0];sphere={};sphere.mode=VisionSphere::Mode::pixelate;sphere.camera=true;sphere.extend=3;
        sphere.param={float(squares),float(squares),0,0};
    }
    return out;
}

bool Vision::blocks_touch(float u,float v) const {
    if(shown_.empty() || !engine_.present(B::setoverlay_touch) || !(u>=0 && u<1 && v>=0 && v<1))return false;
    for(const auto& id:shown_) {
        if(!engine_.held_by(B::setoverlay_touch,id))continue;
        const auto it=overlays_.find(id);if(it==overlays_.end())continue;
        const auto* entry=textures_->find(it->second.texture);if(!entry || !entry->image)continue;
        const auto& image=*entry->image;
        if(image.opaque)return true;
        const auto x=std::min(std::uint32_t(u*float(image.width)),image.width-1),y=std::min(std::uint32_t(v*float(image.height)),image.height-1);
        const auto at=(std::size_t(y)*image.width+x)*4+3;
        if(at>=image.rgba.size() || image.rgba[at]>=opaque_alpha)return true;
    }
    return false;
}
bool Vision::forbids_transparent() const {
    return engine_.held(B::viewtransparent) || limits_sight();
}

std::string Vision::describe() const {
    std::string out;const auto time=now();
    for(const auto* entry:engine_.of(B::setsphere))if(const auto it=spheres_.find(entry->object);it!=spheres_.end()) {
        const auto& s=it->second;
        out+="sphere "+session::inventory_uuid(entry->object)+" mode "+text(s.mode)+" origin "+text(s.origin)+" param "+text(s.param.at(time))+
            " from "+text(s.distmin.at(time))+" to "+text(s.distmax.at(time))+" extend "+text(s.extend)+
            " value "+text(s.valuemin.at(time))+" to "+text(s.valuemax.at(time))+" tween "+text(s.tween)+"\n";
    }
    if(const auto dark=camdraw())
        out+="camdraw color "+text(dark->param[0])+"/"+text(dark->param[1])+"/"+text(dark->param[2])+" from "+text(dark->nearest)+" to "+text(dark->farthest)+
            " value "+text(dark->value_near)+" to "+text(dark->value_far)+(dark->shells ? " shells" : "")+"\n";
    for(const auto* entry:engine_.of(B::setoverlay))if(const auto it=overlays_.find(entry->object);it!=overlays_.end()) {
        const auto& o=it->second;const auto place=std::ranges::find(shown_,entry->object);
        out+="overlay "+session::inventory_uuid(entry->object)+" texture "+(o.texture==Uuid{} ? "none" : session::inventory_uuid(o.texture))+
            " alpha "+text(o.alpha.at(time))+" tint "+text(o.tint.at(time))+
            (place==shown_.end() ? " waiting" : " layer "+std::to_string(place-shown_.begin()+1)+" of "+std::to_string(shown_.size()))+"\n";
    }
    // What is asked for, and what the world is drawn with while that is still another.
    const auto wanted=engine_.held(B::setcam_textures) ? world_texture() : Uuid{},drawn=drawn_texture_;
    if(wanted!=Uuid{})out+="textures "+session::inventory_uuid(wanted)+(drawn!=Uuid{} && drawn!=wanted ? " after "+session::inventory_uuid(drawn) : "")+"\n";
    else if(drawn!=Uuid{})out+="textures "+session::inventory_uuid(drawn)+" ending\n";
    if(const auto distance=engine_.highest(B::setcam_avdist))out+="silhouettes beyond "+text(*distance)+"\n";
    if(engine_.held(B::showself))out+="no self\n";else if(engine_.held(B::showselfhead))out+="no own head\n";
    if(forbids_transparent())out+="no transparent highlight\n";
    return out;
}
}
