// Minimap (World menu, Ctrl+Shift+M): a small window with the world map's tiles (world_map_tiles.h) centred on
// the camera, north up, with a dot for each avatar nearby (friends in yellow, drawn on top) and your view cone, as the
// previous viewer's mini-map shows them. The wheel zooms; a double-click opens the World Map at that spot; dragging the
// map moves the window unless Lock Position (right-click) is on.
// Avatar positions come from the radar's nameplate anchors (ui_radar.cpp), relative to the own avatar.
// Rebuilding RML lays out the whole HUD, so camera motion never does: the tiles and dots are laid out about an anchor
// camera in #minimap-world, which is shifted by transform every frame, as are the cone and your dot. The layer is rebuilt
// when the tiles in view, the scale or the canvas size change, and five times a second only if a dot or tile changed.
#include "ui.h"
#include "ui_elements.h"
#include "rlv.h"
#include "user_prefs.h"
#include "world_map_tiles.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <numbers>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr const char* open_key="MinimapOpen";
constexpr const char* scale_key="MinimapScale";
constexpr const char* locked_key="MinimapLocked";
constexpr double min_ppr=32,max_ppr=2048; // pixels per region
std::string tile_image(const map::TileKey& key) {return "minimap-tile-"+std::to_string(key.level)+"-"+std::to_string(key.x)+"-"+std::to_string(key.y)+".png";}
std::string px(double v) {return std::format("{:.0f}px",v);}
}

void Ui::bind_minimap(Rml::ElementDocument* document) {
    document->GetElementById("menu-minimap")->AddEventListener("click",this);
    document->GetElementById("minimap")->AddEventListener("windowclose",this);
    document->GetElementById("minimap-lock")->AddEventListener("click",this);
    auto* canvas=document->GetElementById("minimap-canvas");
    for(const char* type:{"dblclick","mousescroll","mousedown","dragstart","drag"})canvas->AddEventListener(type,this);
    auto& m=minimap_;
    m.wanted=UserPrefs::Get(open_key,false);
    m.locked=UserPrefs::Get(locked_key,false);
    m.ppr=std::clamp(UserPrefs::Get(scale_key,128.),min_ppr,max_ppr);
    // A reloaded document: update_minimap opens the new window.
    for(const auto& key:m.tiles_shown)renderer_.remove_avatar_image(tile_image(key));
    m.tiles_shown.clear();m.open=false;m.shown.clear();m.shift.clear();m.cone.clear();m.self.clear();m.layout={};m.has_self=true;
    document->GetElementById("menu-minimap")->SetClass("selected",m.wanted);
}

void Ui::show_minimap(bool wanted) {
    auto& m=minimap_;
    if(rlv_held(rlv::Behaviour::showminimap)){refuse_rlv("Minimap");return;} // what the person had open comes back afterwards
    m.wanted=wanted;UserPrefs::Save(open_key,wanted);
    kept_element("menu-minimap")->SetClass("selected",wanted);
    update_minimap();
    if(m.open)static_cast<UiWindow*>(kept_element("minimap"))->Activate();
}

void Ui::close_minimap() {
    auto& m=minimap_;
    for(const auto& key:m.tiles_shown){const auto name=tile_image(key);Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    m.tiles_shown.clear();minimap_tiles_.reset();m.open=false;m.shown.clear();m.layout={};
    if(document_)kept_element("minimap-world")->SetInnerRML("");
}

void Ui::render_minimap() {
    auto& m=minimap_;
    if(!document_ || !minimap_tiles_)return;
    auto* canvas=kept_element("minimap-canvas");
    const double width=canvas->GetClientWidth(),height=canvas->GetClientHeight();
    const auto self=agent_global();
    const bool has_self=self && width>=4 && height>=4;
    if(has_self!=m.has_self){m.has_self=has_self;for(const char* id:{"minimap-cone","minimap-self"})kept_element(id)->SetClass("gone",!has_self);}
    if(!has_self)return;
    // Centred on the camera; the own avatar is wherever it stands from there.
    const double ax=(*self)[0],ay=(*self)[1],cx=ax+radar_camera_[0]-radar_origin_[0],cy=ay+radar_camera_[1]-radar_origin_[1],ppm=m.ppr/256.;
    const double west=cx-width*.5/ppm,east=cx+width*.5/ppm,south=cy-height*.5/ppm,north=cy+height*.5/ppm;
    // Tiles as the World Map picks them: the level drawn 256 to 512 pixels wide, the coarser one while it loads.
    const auto span=std::clamp(std::bit_ceil(unsigned(std::ceil(256./m.ppr))),1u,128u);
    const unsigned level=unsigned(std::countr_zero(span))+1;
    const auto first_x=std::uint32_t(std::max(0.,std::floor(west/256./span)))*span,last_x=std::uint32_t(std::max(0.,std::floor(east/256./span)))*span;
    const auto first_y=std::uint32_t(std::max(0.,std::floor(south/256./span)))*span,last_y=std::uint32_t(std::max(0.,std::floor(north/256./span)))*span;
    const std::array<double,8> layout{double(level),double(first_x),double(last_x),double(first_y),double(last_y),width,height,m.ppr};
    if(layout!=m.layout){m.layout=layout;m.anchor={cx,cy};m.rendered={};}
    const auto place=[&](const char* id,std::string& shown,std::string value){if(value!=shown){kept_element(id)->SetProperty("transform",value);shown=std::move(value);}};
    place("minimap-world",m.shift,std::format("translate({:.1f}px,{:.1f}px)",(m.anchor[0]-cx)*ppm,(cy-m.anchor[1])*ppm));
    // The view cone opens the way the camera looks: yaw pi looks north.
    place("minimap-cone",m.cone,std::format("rotate({:.0f}deg)",std::remainder(180.-double(radar_yaw_)*180./std::numbers::pi,360.)));
    place("minimap-self",m.self,std::format("translate({:.1f}px,{:.1f}px)",(ax-cx)*ppm,(cy-ay)*ppm));
    const auto now=Clock::now();
    if(now-m.rendered<std::chrono::milliseconds(200))return;
    m.rendered=now;
    // The world layer, laid out about the anchor camera.
    const auto sx=[&](double gx){return width*.5+(gx-m.anchor[0])*ppm;};
    const auto sy=[&](double gy){return height*.5-(gy-m.anchor[1])*ppm;};
    std::string rml;
    const auto draw=[&](const map::TileKey& key,double left,double top,double size) -> bool {
        const auto tile=minimap_tiles_->get(key);
        if(tile.state==map::Tiles::State::missing)return true;
        if(tile.state!=map::Tiles::State::ready || !tile.image)return false;
        const auto name=tile_image(key);
        if(m.tiles_shown.insert(key).second)renderer_.set_avatar_image(name,tile.image);
        const double tile_size=256.*ppm*double(1u<<(key.level-1));
        const double tx=sx(double(key.x)*256.),ty=sy(double(key.y+(1u<<(key.level-1)))*256.);
        rml+="<div class=\"map-tile\" style=\"left:"+px(left)+";top:"+px(top)+";width:"+px(size)+";height:"+px(size)+";\"><img src=\""+name+"\" style=\"left:"+px(tx-left)+";top:"+px(ty-top)+";width:"+px(tile_size)+";height:"+px(tile_size)+";\"/></div>";
        return true;
    };
    bool waiting=false;
    for(auto y=first_y;y<=last_y;y+=span)for(auto x=first_x;x<=last_x;x+=span) {
        const double left=sx(double(x)*256.),top=sy(double(y+span)*256.),size=256.*ppm*span;
        if(draw({level,x,y},left,top,size))continue;
        waiting=true;
        if(level<8)draw({level+1,x/(span*2)*(span*2),y/(span*2)*(span*2)},left,top,size);
    }
    m.waiting_tiles=waiting;
    for(const auto& key:minimap_tiles_->frame())if(m.tiles_shown.erase(key)){const auto name=tile_image(key);Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    // Avatars; friends last so their dots sit on top.
    for(const bool friends:{false,true})for(const auto& avatar:radar_avatars_) {
        if((is_friend(avatar.id) && !person_hidden(avatar.id,false))!=friends)continue;
        const double x=sx(ax+avatar.x-radar_origin_[0]),y=sy(ay+avatar.y-radar_origin_[1]),dx=(cx-m.anchor[0])*ppm,dy=(m.anchor[1]-cy)*ppm;
        const double margin=6+std::max(width,height)*.5; // dots the camera may bring into view before the next rebuild
        if(x-dx<-margin || y-dy<-margin || x-dx>width+margin || y-dy>height+margin)continue;
        rml+="<div class=\"minimap-avatar"+std::string(friends?" friend":"")+"\" style=\"left:"+px(x)+";top:"+px(y)+";\" title=\""+
             Rml::StringUtilities::EncodeRml(radar_name(avatar))+"\"></div>";
    }
    if(rml!=m.shown){kept_element("minimap-world")->SetInnerRML(rml);m.shown=std::move(rml);}
}

void Ui::update_minimap() {
    auto& m=minimap_;
    if(!document_)return;
    const bool show=m.wanted && hud_visible() && !rlv_held(rlv::Behaviour::showminimap);
    if(show!=m.open) {
        auto* window=static_cast<UiWindow*>(kept_element("minimap"));
        if(show){if(!minimap_tiles_)minimap_tiles_=std::make_unique<map::Tiles>();m.open=true;m.shown.clear();m.rendered={};window->SetOpen(true);}
        else{close_minimap();window->SetOpen(false);}
    }
    if(m.open)render_minimap();
}

bool Ui::minimap_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    auto& m=minimap_;
    if(id=="menu-minimap") {if(type=="click"){kept_element("menu-world-popup")->SetClass("gone",true);show_minimap(!m.wanted);}return true;}
    if(id=="minimap") {
        if(type!="windowclose")return false;
        m.wanted=false;UserPrefs::Save(open_key,false);kept_element("menu-minimap")->SetClass("selected",false);close_minimap();
        return true;
    }
    if(id=="minimap-lock") {
        if(type=="click"){m.locked=!m.locked;UserPrefs::Save(locked_key,m.locked);kept_element("minimap-menu")->SetClass("gone",true);}
        return true;
    }
    if(id!="minimap-canvas")return false;
    // Dragging the map moves the window, as its hidden title bar would, unless locked. Moved here rather than by an RmlUi
    // handle: a handle's move cannot be stopped (drag events are not interruptible).
    if(type=="dragstart" || type=="drag") {
        if(m.locked)return true;
        auto* window=static_cast<UiWindow*>(kept_element("minimap"));
        const float ratio=context_->GetDensityIndependentPixelRatio();
        const float mx=event.GetParameter<float>("mouse_x",0.f)/ratio,my=event.GetParameter<float>("mouse_y",0.f)/ratio;
        const auto place=window->Geometry();
        if(type=="dragstart"){m.drag={mx,my,place[0],place[1]};return true;}
        const auto screen=Rml::Vector2f(context_->GetDimensions())/ratio;
        const float left=std::clamp(m.drag[2]+mx-m.drag[0],0.f,std::max(0.f,screen.x-place[2])),top=std::clamp(m.drag[3]+my-m.drag[1],0.f,std::max(0.f,screen.y-place[3]));
        window->SetProperty("left",std::format("{:.0f}dp",left));window->SetProperty("top",std::format("{:.0f}dp",top));
        window->SetProperty("right","auto");window->SetProperty("bottom","auto");
        window->DispatchEvent("handledrag",{}); // marks it placed and saves its geometry, as a title bar drag does
        return true;
    }
    if(type=="mousedown") {
        if(event.GetParameter<int>("button",0)!=1)return true;
        auto* menu=kept_element("minimap-menu");
        text("minimap-lock",m.locked?"Unlock Position":"Lock Position");
        menu->SetClass("gone",false);context_->Update();
        const auto screen=context_->GetDimensions();const auto size=menu->GetBox().GetSize(Rml::BoxArea::Border);
        menu->SetProperty("left",std::format("{:.0f}px",std::clamp(event.GetParameter<float>("mouse_x",0.f),0.f,std::max(0.f,screen.x-size.x))));
        menu->SetProperty("top",std::format("{:.0f}px",std::clamp(event.GetParameter<float>("mouse_y",0.f),0.f,std::max(0.f,screen.y-size.y))));
        return true;
    }
    if(type=="mousescroll") {
        m.ppr=std::clamp(m.ppr*std::pow(1.25,-double(event.GetParameter<float>("wheel_delta_y",0.f))),min_ppr,max_ppr);
        UserPrefs::Save(scale_key,m.ppr);m.rendered={};event.StopPropagation();
    } else if(type=="dblclick" && event.GetParameter<int>("button",0)==0) {
        const auto self=agent_global();
        if(!self)return true;
        if(rlv_held(rlv::Behaviour::showworldmap)){refuse_rlv("World Map");return true;}
        const auto origin=current->GetAbsoluteOffset(Rml::BoxArea::Padding);
        const double mx=event.GetParameter<float>("mouse_x",0.f)-origin.x,my=event.GetParameter<float>("mouse_y",0.f)-origin.y,ppm=m.ppr/256.;
        const double cx=(*self)[0]+radar_camera_[0]-radar_origin_[0],cy=(*self)[1]+radar_camera_[1]-radar_origin_[1];
        const double gx=cx+(mx-current->GetClientWidth()*.5)/ppm,gy=cy-(my-current->GetClientHeight()*.5)/ppm;
        world_map_.cx=gx;world_map_.cy=gy;world_map_.centred=true;world_map_.ppr=std::max(world_map_.ppr,128.);
        open_world_map();choose_map_destination(gx,gy,0);
    }
    return true;
}
}
