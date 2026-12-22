// World Map (World menu, Ctrl+M): map.secondlife.com's tiles (world_map_tiles.h) with the regions' names, the agent,
// the people the simulators report (MapItemRequest) and a destination. Drag to move, the wheel or the slider to zoom,
// click to choose a destination and double-click to go there; a region found by name is shown and chosen.
// Positions are global metres with north up: a region's handle is its south-west corner.
#include "ui.h"
#include "rlv_names.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include "world_map_tiles.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <format>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr double min_ppr=2,max_ppr=512; // pixels per region
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::string tile_image(const map::TileKey& key) {return "map-tile-"+std::to_string(key.level)+"-"+std::to_string(key.x)+"-"+std::to_string(key.y)+".png";}
std::uint64_t region_of(double x,double y) {
    return (std::uint64_t(std::uint32_t(std::floor(x/256.))*256u)<<32)|std::uint64_t(std::uint32_t(std::floor(y/256.))*256u);
}
std::string px(double v) {return std::format("{:.1f}px",v);}
double zoom_slider(double ppr) {return std::log(ppr/min_ppr)/std::log(max_ppr/min_ppr)*100.;}
double slider_zoom(double value) {return min_ppr*std::pow(max_ppr/min_ppr,std::clamp(value,0.,100.)/100.);}
std::string map_slurl(const std::string& region,double x,double y,double z) {
    history::Place place;place.region=region;place.x=float(x);place.y=float(y);place.z=float(z);return history::slurl(place);
}
}

void Ui::bind_world_map(Rml::ElementDocument* document) {
    document->GetElementById("menu-world-map")->AddEventListener("click",this);
    document->GetElementById("world-map")->AddEventListener("windowclose",this);
    auto* canvas=document->GetElementById("map-canvas");
    for(const char* type:{"click","dblclick","dragstart","drag","dragend","mousescroll"})canvas->AddEventListener(type,this);
    document->GetElementById("map-search")->AddEventListener("keydown",this);
    document->GetElementById("map-zoom")->AddEventListener("change",this);
    document->GetElementById("map-people")->AddEventListener("change",this);
    for(const char* id:{"map-me","map-teleport","map-copy","map-side-toggle","map-friends-list"})document->GetElementById(id)->AddEventListener("click",this);
}

std::optional<std::array<double,2>> Ui::agent_global() const {
    if(!agent_region_handle_ || !region_position_)return std::nullopt;
    return std::array<double,2>{double(agent_region_handle_>>32)+(*region_position_)[0],double(agent_region_handle_&0xffffffffu)+(*region_position_)[1]};
}

void Ui::open_world_map() {
    auto& m=world_map_;
    if(rlv_held(rlv::Behaviour::showworldmap)){refuse_rlv("World Map");return;} // whoever asked: a button, a key, a link, a list
    if(!map_tiles_)map_tiles_=std::make_unique<map::Tiles>();
    m.open=true;m.status.clear();m.dirty=true;
    m.side=UserPrefs::Get("map.sidebar",true);m.friends_key.clear();
    kept_element("map-side")->SetClass("gone",!m.side);kept_element("map-side-toggle")->SetClass("selected",m.side);
    if(!m.centred)if(const auto self=agent_global()){m.cx=(*self)[0];m.cy=(*self)[1];m.centred=true;}
    auto* window=static_cast<UiWindow*>(kept_element("world-map"));
    window->SetOpen(true);window->Activate();
    static_cast<Rml::ElementFormControlInput*>(kept_element("map-zoom"))->SetValue(std::to_string(zoom_slider(m.ppr)));
    render_world_map_footer();
}

// A region by name: shown and chosen once the simulator names it (Teleport History's "Show on map" gives a spot in it).
void Ui::find_on_world_map(const std::string& region,std::optional<std::array<float,3>> spot) {
    auto& m=world_map_;
    if(!m.open)open_world_map();else restore_window("world-map");
    if(!m.open || region.empty() || !session_)return;
    m.search=region;m.search_spot=spot;m.search_deadline=Clock::now()+std::chrono::seconds(8);
    if(!session_->request_map_name(region)){m.search.clear();m.status="Not connected.";}
    else m.status="Looking for "+region+"...";
    static_cast<Rml::ElementFormControlInput*>(kept_element("map-search"))->SetValue(readable(region));
    render_world_map_footer();
}

// A friend who lets us see them on the map (the friends list's Show on Map): asked where they are, and again every half
// minute while the map is open. Their spot is the destination, so Teleport goes to them, until another is chosen.
void Ui::show_friend_on_map(const session::Uuid& peer,const std::string& name) {
    auto& m=world_map_;
    if(!m.open)open_world_map();else restore_window("world-map");
    if(!m.open)return;
    const auto shown=name.empty() ? std::string("your friend") : name;
    m.search.clear();m.tracked_at.reset();m.dirty=true;
    if(session_ && session_->find_friend(peer)) {
        m.tracked=peer;m.tracked_name=shown;m.tracked_since=m.tracked_asked=Clock::now();m.status="Finding "+listed_name(peer,shown)+"...";
    } else {m.tracked.reset();m.status="Can't find "+listed_name(peer,shown)+" right now.";}
    render_world_map_footer();
}

void Ui::choose_map_destination(double x,double y,double z) {
    auto& m=world_map_;
    m.destination=std::array<double,3>{x,y,z};m.status.clear();m.dirty=true;
    const auto handle=region_of(x,y);
    if(!m.regions.contains(handle) && session_) {
        const auto rx=std::uint16_t(handle>>32>>8),ry=std::uint16_t((handle&0xffffffffu)>>8);
        session_->request_map_blocks(rx,rx,ry,ry);
    }
    render_world_map_footer();
}

void Ui::render_world_map_footer() {
    auto& m=world_map_;
    if(!document_)return;
    std::string where;bool known=false;
    if(m.destination) {
        const auto& d=*m.destination;const auto handle=region_of(d[0],d[1]);
        const auto found=m.regions.find(handle);
        const auto lx=d[0]-double(handle>>32),ly=d[1]-double(handle&0xffffffffu);
        if(found!=m.regions.end() && found->second.access<254 && !found->second.name.empty()) {
            known=true;where=place_hidden() ? std::string(rlv::Names::hidden_region) : std::format("{} ({}, {}, {})",found->second.name,int(lx),int(ly),int(d[2]));
        } else where=found!=m.regions.end() ? "No region here" : "Looking up the region...";
    }
    text("map-destination",m.status.empty() ? where : readable(m.status));
    // The place there, asked for once its region is known, and may be.
    if(known && !place_hidden()) {
        const auto& d=*m.destination;const auto handle=region_of(d[0],d[1]);const auto& region=m.regions.at(handle).name;
        const session::Vec3 local{float(d[0]-double(handle>>32)),float(d[1]-double(handle&0xffffffffu)),float(d[2])};
        const auto key=session::Session::place_key(region,local);
        if(key!=m.place.key) {
            if(m.place.image_set)renderer_.remove_avatar_image(m.place.image);
            m.place=WorldMapState::Place{};m.place.key=key;
            m.place.failed=!session_ || !session_->request_place_info(region,local);
        }
    } else if(m.place.key!=session::Uuid{}) {
        if(m.place.image_set)renderer_.remove_avatar_image(m.place.image);
        m.place=WorldMapState::Place{};
    }
    render_map_place();
    for(const char* id:{"map-teleport","map-copy"}) {
        auto* button=kept_element(id);
        if(known && !(place_hidden() && button->GetId()=="map-copy"))button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");
    }
}

std::optional<std::string> Ui::map_destination_slurl() const {
    const auto& m=world_map_;
    if(!m.destination)return std::nullopt;
    const auto& d=*m.destination;const auto handle=region_of(d[0],d[1]);
    const auto found=m.regions.find(handle);
    if(found==m.regions.end() || found->second.access>=254 || found->second.name.empty())return std::nullopt;
    return map_slurl(found->second.name,d[0]-double(handle>>32),d[1]-double(handle&0xffffffffu),d[2]);
}

void Ui::map_place_reply(const session::Session::LandmarkInfo& info) {
    auto& p=world_map_.place;
    if(!world_map_.open || info.asset!=p.key || p.key==session::Uuid{})return;
    p.ready=info.ok;p.failed=!info.ok;if(info.ok)p.parcel=info.parcel;
    render_map_place();
}

void Ui::render_map_place() {
    auto& m=world_map_;auto& p=m.place;
    if(!document_)return;
    kept_element("map-place")->SetClass("gone",!m.destination || p.key==session::Uuid{});
    if(!m.destination || p.key==session::Uuid{})return;
    const auto& d=*m.destination;const auto handle=region_of(d[0],d[1]);
    const auto found=m.regions.find(handle);
    if(place_hidden()){kept_element("map-place")->SetClass("gone",true);return;}
    const auto region=found!=m.regions.end() ? found->second.name : std::string();
    const auto access=found==m.regions.end() ? 0 : found->second.access;
    std::string line=region;
    if(access==13)line+=" \xC2\xB7 General";else if(access==21)line+=" \xC2\xB7 Moderate";else if(access==42)line+=" \xC2\xB7 Adult";
    // People: what the simulator last reported for the region, else the map block's count.
    int people=found!=m.regions.end() ? found->second.agents : 0;
    if(const auto items=m.people_items.find(handle);items!=m.people_items.end()){people=0;for(const auto& item:items->second)people+=std::max(1,item.extra);}
    if(people>0)line+=" \xC2\xB7 "+std::to_string(people)+(people==1 ? " person" : " people");
    text("map-place-region",line);
    std::string owner=listed_name(p.parcel.owner,p.owner);
    if(p.ready && p.parcel.area>0)owner+=(owner.empty() ? "" : " \xC2\xB7 ")+std::to_string(p.parcel.area)+" m\xC2\xB2";
    text("map-place-owner",owner);kept_element("map-place-owner")->SetClass("gone",owner.empty());
    text("map-place-name",p.ready && !p.parcel.name.empty() ? readable(p.parcel.name) : p.failed ? region : "Loading\xE2\x80\xA6");
    text("map-place-description",p.ready ? readable(p.parcel.description) : "");
    auto* image=kept_element("map-place-image");
    if(p.image_set)image->SetAttribute("src",p.image);
    image->SetClass("gone",!p.image_set);
}

// The sidebar's friends (those who let us see them on the map, online) and the place's snapshot as it arrives.
void Ui::update_map_side() {
    auto& m=world_map_;auto& p=m.place;
    if(p.ready && !p.image_set && p.parcel.snapshot!=session::Uuid{} && assets_) {
        if(!p.texture)p.texture=assets_.request_texture(p.parcel.snapshot,{25,512,texture::Sampling::srgb_mips});
        if(auto image=p.texture.snapshot();image.state==texture::State::ready && image.image) {
            p.image="map-place-"+session::inventory_uuid(p.parcel.snapshot)+".png";renderer_.set_avatar_image(p.image,image.image);p.image_set=true;render_map_place();
        }
    }
    // The owner's name comes later than the place.
    if(p.ready && p.owner.empty() && p.parcel.owner!=session::Uuid{} && session_) {
        if(auto names=session_->avatar_names())if(auto name=names->get(p.parcel.owner))p.owner=name->display.empty() ? name->username : name->display;
        if(p.owner.empty())if(auto group=session_->group_name(p.parcel.owner))p.owner=*group;
        if(!p.owner.empty())render_map_place();
    }
    struct Row {std::string name;session::Uuid id;};
    std::vector<Row> rows;
    for(const auto& b:friends_snapshot_.entries)if(b.online && (b.rights_has & 2u)) {
        const auto detail=friend_details_.find(b.id);
        rows.push_back({detail!=friend_details_.end() && !detail->second.name.empty() ? listed_name(b.id,detail->second.name) : listed_name(b.id,friend_username(b.id)),b.id});
    }
    std::ranges::sort(rows,[](const Row& a,const Row& b){return a.name<b.name;});
    std::string key=m.tracked ? session::inventory_uuid(*m.tracked) : std::string();
    for(const auto& row:rows){key+='|';key+=session::inventory_uuid(row.id);key+=row.name;}
    if(key==m.friends_key)return;
    m.friends_key=key;
    std::string rml;
    for(const auto& row:rows)rml+="<button class=\"flat map-friend-row"+std::string(m.tracked && *m.tracked==row.id ? " tracked" : "")+"\" data-id=\""+session::inventory_uuid(row.id)+
        "\" data-name=\""+encode(row.name)+"\"><span class=\"map-friend-dot\"></span>"+encode(row.name)+"</button>";
    kept_element("map-friends-list")->SetInnerRML(rml);
    kept_element("map-friends")->SetClass("gone",rows.empty());
}

void Ui::render_world_map() {
    auto& m=world_map_;
    if(!document_ || !map_tiles_)return;
    auto* canvas=kept_element("map-canvas");
    const double width=canvas->GetClientWidth(),height=canvas->GetClientHeight();
    if(width<4 || height<4)return;
    const double ppm=m.ppr/256.;
    const auto sx=[&](double gx){return width*.5+(gx-m.cx)*ppm;};
    const auto sy=[&](double gy){return height*.5-(gy-m.cy)*ppm;};
    const double west=m.cx-width*.5/ppm,east=m.cx+width*.5/ppm,south=m.cy-height*.5/ppm,north=m.cy+height*.5/ppm;
    std::string rml;
    // Tiles: the level whose tiles draw 256 to 512 pixels wide; a tile still loading shows the coarser one above it.
    const auto span=std::clamp(std::bit_ceil(unsigned(std::ceil(256./m.ppr))),1u,128u);
    const unsigned level=unsigned(std::countr_zero(span))+1;
    const auto draw=[&](const map::TileKey& key,double left,double top,double size) -> bool {
        const auto tile=map_tiles_->get(key);
        if(tile.state==map::Tiles::State::missing)return true;
        if(tile.state!=map::Tiles::State::ready || !tile.image)return false;
        const auto name=tile_image(key);
        if(m.tiles_shown.insert(key).second)renderer_.set_avatar_image(name,tile.image);
        const double tile_size=256.*ppm*double(1u<<(key.level-1));
        const double tx=sx(double(key.x)*256.),ty=sy(double(key.y+(1u<<(key.level-1)))*256.);
        rml+="<div class=\"map-tile\" style=\"left:"+px(left)+";top:"+px(top)+";width:"+px(size)+";height:"+px(size)+";\"><img src=\""+name+"\" style=\"left:"+px(tx-left)+";top:"+px(ty-top)+";width:"+px(tile_size)+";height:"+px(tile_size)+";\"/></div>";
        return true;
    };
    const auto first_x=std::uint32_t(std::max(0.,std::floor(west/256./span)))*span,last_x=std::uint32_t(std::max(0.,std::floor(east/256./span)))*span;
    const auto first_y=std::uint32_t(std::max(0.,std::floor(south/256./span)))*span,last_y=std::uint32_t(std::max(0.,std::floor(north/256./span)))*span;
    bool waiting=false;
    for(auto y=first_y;y<=last_y;y+=span)for(auto x=first_x;x<=last_x;x+=span) {
        const double left=sx(double(x)*256.),top=sy(double(y+span)*256.),size=256.*ppm*span;
        if(draw({level,x,y},left,top,size))continue;
        waiting=true;
        if(level<8)draw({level+1,x/(span*2)*(span*2),y/(span*2)*(span*2)},left,top,size);
    }
    m.waiting_tiles=waiting;
    for(const auto& key:map_tiles_->frame())if(m.tiles_shown.erase(key)){const auto name=tile_image(key);Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    // Region names, once they fit.
    if(m.ppr>=40 && !place_hidden())for(const auto& [handle,region]:m.regions) {
        const double gx=double(handle>>32),gy=double(handle&0xffffffffu);
        if(gx+256<west || gx>east || gy+256<south || gy>north || region.access>=254 || region.name.empty())continue;
        rml+="<div class=\"map-label\" style=\"left:"+px(sx(gx)+4)+";top:"+px(sy(gy+256)+3)+";\">"+encode(region.name)+"</div>";
    }
    // People, as each region's simulator reports them.
    if(m.people && m.ppr>=24)for(const auto& [handle,items]:m.people_items)for(const auto& item:items) {
        if(item.x<west || item.x>east || item.y<south || item.y>north)continue;
        const bool group=item.extra>1;
        rml+="<div class=\"map-person"+std::string(group ? " group" : "")+"\" style=\"left:"+px(sx(item.x))+";top:"+px(sy(item.y))+";\" title=\""+
             (group ? std::to_string(item.extra)+" people" : std::string("1 person"))+"\"></div>";
    }
    if(m.tracked && m.tracked_at) {
        const double fx=sx((*m.tracked_at)[0]),fy=sy((*m.tracked_at)[1]);
        rml+="<div class=\"map-friend\" style=\"left:"+px(fx)+";top:"+px(fy)+";\"></div><div class=\"map-friend-name\" style=\"left:"+px(fx)+";top:"+px(fy)+";\">"+encode(listed_name(*m.tracked,m.tracked_name))+"</div>";
    }
    if(m.destination)rml+="<div class=\"map-destination\" style=\"left:"+px(sx((*m.destination)[0]))+";top:"+px(sy((*m.destination)[1]))+";\"></div>";
    if(const auto self=agent_global())rml+="<div class=\"map-self\" style=\"left:"+px(sx((*self)[0]))+";top:"+px(sy((*self)[1]))+";\" title=\"You\"></div>";
    canvas->SetInnerRML(rml);
    m.dirty=false;m.rendered=Clock::now();
}

void Ui::update_world_map() {
    auto& m=world_map_;
    if(!m.open || !document_ || !session_)return;
    const auto now=Clock::now();
    if(const auto revision=session_->map_revision();revision!=m.map_revision) {
        m.map_revision=revision;m.regions=session_->map_regions();m.people_items=session_->map_items(session::map_item_agents);m.dirty=true;
        if(m.tracked) {
            const auto locations=session_->friend_locations();
            if(const auto found=locations.find(*m.tracked);found!=locations.end() && found->second.when>=m.tracked_since) {
                const std::array<double,2> at{found->second.x,found->second.y};
                const bool first=!m.tracked_at,following=m.destination && m.tracked_at && (*m.destination)[0]==(*m.tracked_at)[0] && (*m.destination)[1]==(*m.tracked_at)[1];
                if(!m.tracked_at || *m.tracked_at!=at) {
                    m.tracked_at=at;
                    if(first) {
                        m.cx=at[0];m.cy=at[1];m.ppr=std::max(m.ppr,128.);m.status.clear();
                        static_cast<Rml::ElementFormControlInput*>(kept_element("map-zoom"))->SetValue(std::to_string(zoom_slider(m.ppr)));
                    }
                    if(first || following)choose_map_destination(at[0],at[1],0);
                }
            }
        }
        render_world_map_footer();
    }
    if(m.tracked) {
        if(!m.tracked_at && now-m.tracked_since>=std::chrono::seconds(10)) {
            m.status=listed_name(*m.tracked,m.tracked_name)+" can't be found on the map.";m.tracked.reset();m.dirty=true;render_world_map_footer();
        } else if(now-m.tracked_asked>=std::chrono::seconds(30)) {m.tracked_asked=now;session_->find_friend(*m.tracked);}
    }
    // A region asked for by name: the first one called that exactly.
    if(!m.search.empty()) {
        const auto found=std::find_if(m.regions.begin(),m.regions.end(),[&](const auto& entry){return session::same_region_name(entry.second.name,m.search);});
        if(found!=m.regions.end() && found->second.access<254) {
            const double gx=double(found->first>>32),gy=double(found->first&0xffffffffu);
            const auto spot=m.search_spot.value_or(std::array<float,3>{128,128,0});
            m.cx=gx+spot[0];m.cy=gy+spot[1];m.ppr=std::max(m.ppr,128.);m.search.clear();m.search_spot.reset();
            static_cast<Rml::ElementFormControlInput*>(kept_element("map-zoom"))->SetValue(std::to_string(zoom_slider(m.ppr)));
            choose_map_destination(gx+spot[0],gy+spot[1],spot[2]);
        } else if(now>=m.search_deadline) {m.status="No region called "+m.search+" was found.";m.search.clear();m.search_spot.reset();render_world_map_footer();}
    }
    auto* canvas=kept_element("map-canvas");
    const double width=canvas->GetClientWidth(),height=canvas->GetClientHeight(),ppm=m.ppr/256.;
    if(width>4 && height>4) {
        const auto rx0=int(std::floor((m.cx-width*.5/ppm)/256.)),rx1=int(std::floor((m.cx+width*.5/ppm)/256.));
        const auto ry0=int(std::floor((m.cy-height*.5/ppm)/256.)),ry1=int(std::floor((m.cy+height*.5/ppm)/256.));
        // Region names and ratings, a block of 8 by 8 regions at a time, once zoomed in enough to need them.
        if(m.ppr>=8) {
            unsigned asked=0;
            for(int cy=std::max(0,ry0)/8;cy<=std::max(0,ry1)/8 && asked<6;++cy)for(int cx=std::max(0,rx0)/8;cx<=std::max(0,rx1)/8 && asked<6;++cx) {
                auto& when=m.chunks_asked[{cx,cy}];
                if(when!=Clock::time_point{} && now-when<std::chrono::minutes(10))continue;
                if(session_->request_map_blocks(std::uint16_t(cx*8),std::uint16_t(cx*8+7),std::uint16_t(cy*8),std::uint16_t(cy*8+7))){when=now;++asked;}
            }
        }
        // People in the regions on screen, every half minute.
        if(m.people && m.ppr>=24) {
            unsigned asked=0;
            for(const auto& [handle,region]:m.regions) {
                const int rx=int(handle>>32>>8),ry=int((handle&0xffffffffu)>>8);
                if(rx<rx0 || rx>rx1 || ry<ry0 || ry>ry1 || region.access>=254 || asked>=8)continue;
                auto& when=m.people_asked[handle];
                if(when!=Clock::time_point{} && now-when<std::chrono::seconds(30))continue;
                if(session_->request_map_items(session::map_item_agents,handle)){when=now;++asked;}
            }
        }
    }
    // The agent moves; tiles arrive.
    if(const auto self=agent_global();self && (!m.self_shown || std::hypot((*self)[0]-(*m.self_shown)[0],(*self)[1]-(*m.self_shown)[1])*ppm>=1.)){m.self_shown=self;m.dirty=true;}
    update_map_side();
    if(m.dirty || (m.waiting_tiles && now-m.rendered>=std::chrono::milliseconds(150)))render_world_map();
}

void Ui::close_world_map() {
    auto& m=world_map_;m.open=false;m.dragging=false;m.tracked.reset();m.tracked_at.reset();
    if(m.place.image_set)renderer_.remove_avatar_image(m.place.image);
    m.place=WorldMapState::Place{};m.friends_key.clear();
    for(const auto& key:m.tiles_shown){const auto name=tile_image(key);Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    m.tiles_shown.clear();map_tiles_.reset();
    if(document_)kept_element("map-canvas")->SetInnerRML("");
}

bool Ui::world_map_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    auto& m=world_map_;
    if(id=="menu-world-map") {if(type=="click"){kept_element("menu-world-popup")->SetClass("gone",true);open_world_map();}return true;}
    if(id=="world-map") {if(type=="windowclose")close_world_map();return type=="windowclose";}
    if(id=="map-canvas") {
        auto* canvas=current;const auto origin=canvas->GetAbsoluteOffset(Rml::BoxArea::Padding);
        const double mx=event.GetParameter<float>("mouse_x",0.f)-origin.x,my=event.GetParameter<float>("mouse_y",0.f)-origin.y;
        const double width=canvas->GetClientWidth(),height=canvas->GetClientHeight(),ppm=m.ppr/256.;
        const double gx=m.cx+(mx-width*.5)/ppm,gy=m.cy-(my-height*.5)/ppm;
        if(type=="dragstart"){m.dragging=true;m.drag_x=mx;m.drag_y=my;m.drag_cx=m.cx;m.drag_cy=m.cy;m.dragged=false;}
        else if(type=="drag" && m.dragging) {
            if(std::abs(mx-m.drag_x)+std::abs(my-m.drag_y)>3)m.dragged=true;
            m.cx=m.drag_cx-(mx-m.drag_x)/ppm;m.cy=m.drag_cy+(my-m.drag_y)/ppm;m.dirty=true;
        } else if(type=="dragend")m.dragging=false;
        else if(type=="click" && event.GetParameter<int>("button",0)==0) {
            if(!m.dragged)choose_map_destination(gx,gy,0);
            m.dragged=false;
        } else if(type=="dblclick" && event.GetParameter<int>("button",0)==0) {
            choose_map_destination(gx,gy,0);
            if(const auto slurl=map_destination_slurl()){m.status=session_ ? session_->teleport(*slurl) : std::string("Not connected.");render_world_map_footer();}
        } else if(type=="mousescroll") {
            // Zoom about the point under the pointer.
            const double before=m.ppr;m.ppr=std::clamp(m.ppr*std::pow(1.25,-double(event.GetParameter<float>("wheel_delta_y",0.f))),min_ppr,max_ppr);
            const double after=m.ppr/256.;
            m.cx=gx-(mx-width*.5)/after;m.cy=gy+(my-height*.5)/after;
            if(before!=m.ppr){m.dirty=true;static_cast<Rml::ElementFormControlInput*>(kept_element("map-zoom"))->SetValue(std::to_string(zoom_slider(m.ppr)));}
            event.StopPropagation();
        }
        return true;
    }
    if(id=="map-zoom" && type=="change") {
        const auto value=std::strtod(static_cast<Rml::ElementFormControlInput*>(current)->GetValue().c_str(),nullptr);
        const auto ppr=slider_zoom(value);
        if(std::abs(ppr-m.ppr)>1e-3){m.ppr=ppr;m.dirty=true;}
        return true;
    }
    if(id=="map-people" && type=="change"){m.people=current->HasAttribute("checked");m.dirty=true;return true;}
    if(id=="map-search" && type=="keydown") {
        if(event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN) {
            std::string name=static_cast<Rml::ElementFormControlInput*>(current)->GetValue();
            while(!name.empty() && name.back()==' ')name.pop_back();
            while(!name.empty() && name.front()==' ')name.erase(name.begin());
            if(!name.empty())find_on_world_map(name);
            event.StopPropagation();
        }
        return true;
    }
    if(id=="map-side-toggle" && type=="click") {
        m.side=!m.side;UserPrefs::Save("map.sidebar",m.side);
        kept_element("map-side")->SetClass("gone",!m.side);current->SetClass("selected",m.side);m.dirty=true;
        return true;
    }
    if(id=="map-friends-list" && type=="click") {
        for(auto* row=event.GetTargetElement();row && row!=current;row=row->GetParentNode())
            if(row->IsClassSet("map-friend-row")) {
                if(const auto peer=session::parse_uuid(row->GetAttribute<Rml::String>("data-id","")))show_friend_on_map(*peer,real_name(*peer,row->GetAttribute<Rml::String>("data-name","")));
                m.friends_key.clear();break;
            }
        return true;
    }
    if(id=="map-me" && type=="click") {
        if(const auto self=agent_global()){m.cx=(*self)[0];m.cy=(*self)[1];m.dirty=true;}
        return true;
    }
    if(id=="map-teleport" && type=="click") {
        if(const auto slurl=map_destination_slurl()){m.status=session_ ? session_->teleport(*slurl) : std::string("Not connected.");render_world_map_footer();}
        return true;
    }
    if(id=="map-copy" && type=="click") {
        if(place_hidden())return true;
        if(const auto slurl=map_destination_slurl()){Rml::GetSystemInterface()->SetClipboardText(*slurl);m.status="SLurl copied.";render_world_map_footer();}
        return true;
    }
    return false;
}
}
