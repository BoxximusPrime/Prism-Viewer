// The Build window's Land tool: its brush, the selected land and what can be done with it. The drags in the world are
// build::LandTool's (land_tool.h); parcels' rights and buying are About Land's (ui_parcel_info.cpp).
#include "ui.h"
#include "rlv_parts.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <format>
namespace prism {
namespace {
struct Slider {const char* id;const char* key;float fallback;};
constexpr Slider sliders[]{{"build-land-size","build.land_size",2},{"build-land-strength","build.land_strength",0}};
constexpr auto owners_key="build.land_owners";
constexpr const char* buttons[]{"build-land-apply","build-land-undo","build-land-about","build-land-subdivide","build-land-join","build-land-buy","build-land-abandon"};
void enable(Rml::Element* element,bool on) {
    if(element && on==element->HasAttribute("disabled")){if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");}
}
// The middle of the first 4 m square selected.
std::optional<session::Vec3> inside(const session::ParcelSelection& selection) {
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)if(selection.covers(x,y))return session::Vec3{x*4.f+2,y*4.f+2,0};
    return std::nullopt;
}
}
void Ui::bind_build_land(Rml::ElementDocument* document) {
    for(const auto& slider:sliders)if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById(slider.id))) {
        field->SetValue(std::format("{}",UserPrefs::Get(slider.key,slider.fallback)));
        for(const char* event:{"mouseup","blur"})field->AddEventListener(event,this); // saved once a drag is over, not all through it
    }
    if(auto* box=document->GetElementById("build-land-owners")) {
        if(UserPrefs::Get(owners_key,false))box->SetAttribute("checked","");else box->RemoveAttribute("checked");
        box->AddEventListener("change",this);
    }
    for(const char* id:buttons)document->GetElementById(id)->AddEventListener("click",this);
    land_tool_.status.clear();land_tool_.area.clear();land_tool_.refused=false;
}
bool Ui::build_land_owners() const {
    auto* box=document_ ? kept_element("build-land-owners") : nullptr;
    return box && box->HasAttribute("checked");
}
bool Ui::build_land_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(type=="change" || type=="mouseup" || type=="blur") {
        for(const auto& slider:sliders)if(id==slider.id) {
            float value=0;
            if(std::sscanf(static_cast<Rml::ElementFormControl*>(element)->GetValue().c_str(),"%f",&value)==1)UserPrefs::Save(slider.key,value);
            return true;
        }
        if(id=="build-land-owners" && type=="change"){UserPrefs::Save(owners_key,element->HasAttribute("checked"));return true;}
        return false;
    }
    if(type!="click" || std::find(std::begin(buttons),std::end(buttons),id)==std::end(buttons))return false;
    if(element->HasAttribute("disabled") || !session_)return true;
    if(id=="build-land-undo"){if(land_tool_.undo)land_tool_.undo();return true;}
    const auto selection=session_->selected_parcel();
    if(!selection || !selection->parcel)return true;
    const auto& parcel=*selection->parcel;const bool whole=selection->whole.value_or(true);
    if(id=="build-land-apply") {
        if((agent_region_.flags.value_or(0)&session::region_block_terraform) && !land_rights(parcel).terraform)set_build_message("This region doesn't allow terraforming");
        else if(!land_tool_.apply || !land_tool_.apply())set_build_message("That can't be done right now");
    }
    if(id=="build-land-about") {
        const auto point=inside(*selection);
        if(!whole)session_->select_land(selection->area,true); // About Land shows whole parcels
        open_parcel_info(true);
        if(!parcel_info_.point)parcel_info_.point=point;
    }
    if(id=="build-land-subdivide" || id=="build-land-join") {
        const bool divide=id=="build-land-subdivide";
        if(divide && (whole || selection->multiple)){set_build_message(whole ? "Select part of the parcel first" : "Select inside one parcel first");return true;}
        if(!divide && (whole || !selection->multiple)){set_build_message("Select across the parcels to join first");return true;}
        session::ParcelAction action;action.kind=divide ? session::ParcelAction::Kind::divide : session::ParcelAction::Kind::join;action.area_m=selection->area;
        if(divide)confirm_land("Subdivide Land","Split the selected land off as a parcel of its own? Some of its settings go back to their defaults.","Subdivide",std::move(action));
        else confirm_land("Join Land","Join every parcel the selection touches into one? You will need to set the new parcel's name and options again.","Join",std::move(action));
    }
    if(id=="build-land-buy")buy_land(parcel,false);
    if(id=="build-land-abandon")abandon_land(parcel);
    return true;
}
void Ui::land_changed() {
    if(!session_ || !build_land())return;
    const auto selection=session_->selected_parcel();if(!selection)return;
    auto& t=land_tool_;t.reselect=inside(*selection);t.reselect_revision=0;
    for(const auto& overlay:session_->parcel_overlays())if(overlay->region==agent_region_handle_)t.reselect_revision=overlay->revision;
    t.reselect_by=std::chrono::steady_clock::now()+std::chrono::seconds(3);
}
void Ui::land_stroke(const session::Vec3& point) {
    if(!session_)return;
    const bool estate=agent_region_.estate_manager || (agent_region_.owner!=session::Uuid{} && agent_region_.owner==session_->agent_id());
    if(!estate && (agent_region_.flags.value_or(0)&session::region_block_terraform)){set_build_message("This region doesn't allow terraforming");return;}
    for(const auto& overlay:session_->parcel_overlays())if(overlay->region==agent_region_handle_ &&
        (overlay->at(int(point[0]/4),int(point[1]/4))&session::overlay_ownership)==session::overlay_self)return;
    land_tool_.checking=!estate && session_->request_hovered_parcel(point);
}
void Ui::update_build_land() {
    if(!document_)return;
    auto& t=land_tool_;
    const bool active=build_land().has_value();
    if(active!=t.active){t.active=active;if(!active){t.reselect.reset();t.checking=false;land_menu_closed();}}
    if(!active || !session_)return;
    const auto now=std::chrono::steady_clock::now();
    if(t.checking)if(const auto parcel=session_->hovered_parcel()) {
        t.checking=false;
        if(!land_rights(*parcel).terraform)set_build_message("You can't change the land here");
    }
    if(t.reselect) {
        std::uint64_t revision=t.reselect_revision;
        for(const auto& overlay:session_->parcel_overlays())if(overlay->region==agent_region_handle_)revision=overlay->revision;
        if(revision!=t.reselect_revision || now>=t.reselect_by){session_->select_parcel(*t.reselect);t.reselect.reset();}
    }
    const auto selection=session_->selected_parcel();
    const auto* parcel=selection ? selection->parcel.get() : nullptr;
    const bool whole=selection && selection->whole.value_or(true);
    LandRights rights;if(parcel)rights=land_rights(*parcel);
    std::string status="No land selected",area;
    if(parcel) {
        const auto name=!land_readable(true) ? std::string("a parcel") : parcel->owner==session::Uuid{} ? std::string("public land") : parcel->name.empty() ? std::string("a parcel") : parcel->name;
        status=selection->multiple ? std::string("Several parcels") : whole ? name : "Part of "+name;
        if(whole && status!=parcel->name)status[0]=char(std::toupper(static_cast<unsigned char>(status[0])));
        const auto& a=selection->area;
        auto shown=*parcel;if(!whole)shown.area=std::int32_t((a.east-a.west)*(a.north-a.south));
        area=parcel_area(shown);
        if(whole && rights.buy)area="L$"+std::to_string(parcel->sale_price)+"   "+area;
    }
    const bool refused=now<build_message_until_;
    if(refused)status=build_message_;
    if(status!=t.status || refused!=t.refused) {
        t.status=status;t.refused=refused;
        auto* line=kept_element("build-land-status");line->SetInnerRML(Rml::StringUtilities::EncodeRml(status));line->SetClass("build-refused",refused);
    }
    if(area!=t.area){t.area=area;kept_element("build-land-area")->SetInnerRML(area);}
    enable(kept_element("build-land-apply"),parcel!=nullptr);
    enable(kept_element("build-land-about"),parcel!=nullptr);
    enable(kept_element("build-land-subdivide"),rights.divide);
    enable(kept_element("build-land-join"),parcel && (rights.divide || selection->multiple));
    enable(kept_element("build-land-buy"),whole && rights.buy);
    enable(kept_element("build-land-abandon"),whole && rights.release);
}
}
