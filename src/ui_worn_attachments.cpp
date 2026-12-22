#include "avatar_frame.h"
#include "rlv_parts.h"
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <cctype>
// The worn attachments window: what an avatar wears (not on the HUD) with each one's attachment point, name and creator. The
// name and creator come from ObjectProperties, which the simulator sends for an object that is selected, so each is selected
// until its properties arrive (the reference viewer's transient selection) and then let go. Hovering a row outlines that
// attachment on the avatar with the selection highlight (hovered_attachment(), applied by the main loop).
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
std::string lower(std::string text) {for(auto& c:text)c=char(std::tolower(static_cast<unsigned char>(c)));return text;}
std::string encode(const std::string& text) {return Rml::StringUtilities::EncodeRml(text);}
}

void Ui::bind_worn_attachments(Rml::ElementDocument* document) {
    document->GetElementById("avatar-worn-attachments")->AddEventListener("click",this);
    document->GetElementById("worn-attachments")->AddEventListener("windowclose",this);
    document->GetElementById("worn-filter")->AddEventListener("change",this);
    document->GetElementById("worn-list")->AddEventListener("dblclick",this);
    if(worn_avatar_){worn_dirty_=true;render_worn_attachments();}
}

void Ui::open_worn_attachments(const session::Uuid& avatar,const std::string& name) {
    if(!document_)return;
    release_worn_selections();
    worn_avatar_=avatar;worn_rows_.clear();worn_dirty_=true;
    auto* window=static_cast<UiWindow*>(kept_element("worn-attachments"));
    window->SetAttribute("title","Worn attachments: "+person_name(avatar,name));
    if(!window->IsOpen())window->SetOpen(true);
    render_worn_attachments();
}

void Ui::close_worn_attachments() {
    release_worn_selections();
    worn_avatar_.reset();worn_rows_.clear();
}

// Lets go of the objects selected only to learn their properties, once for each.
void Ui::release_worn_selections() {
    for(auto& row:worn_rows_) {
        if(!row.selected)continue;
        row.selected=false;
        if(!session_)continue;
        session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::deselect;
        edit.object={row.attachment.region,row.attachment.local_id,row.attachment.object};edit.locals={row.attachment.local_id};
        session_->edit_object(std::move(edit));
    }
}

void Ui::set_avatar_attachments(std::span<const avatar::WornAttachment> list) {
    if(!worn_avatar_ || !session_)return;
    const auto now=Clock::now();
    // The same objects keep what was learnt of them.
    std::vector<WornRow> rows;rows.reserve(list.size());
    for(const auto& worn:list) {
        const WornAttach attachment{worn.local_id,worn.object,worn.region,worn.scene,worn.point};
        auto found=std::find_if(worn_rows_.begin(),worn_rows_.end(),[&](const WornRow& row){return row.attachment.object==attachment.object && row.attachment.object!=session::Uuid{};});
        if(found!=worn_rows_.end()){rows.push_back(*found);rows.back().attachment=attachment;}
        else rows.push_back({attachment});
    }
    for(auto& old:worn_rows_)if(old.selected && std::none_of(rows.begin(),rows.end(),[&](const WornRow& row){return row.attachment.object==old.attachment.object;})) {
        session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::deselect;
        edit.object={old.attachment.region,old.attachment.local_id,old.attachment.object};edit.locals={old.attachment.local_id};
        session_->edit_object(std::move(edit));
    }
    if(rows.size()!=worn_rows_.size() || !std::equal(rows.begin(),rows.end(),worn_rows_.begin(),[](const WornRow& a,const WornRow& b){return a.attachment==b.attachment;}))worn_dirty_=true;
    worn_rows_=std::move(rows);
    // Which of one's own can't be taken off.
    if(rlv_parts_)for(auto& row:worn_rows_)if(const bool locked=rlv_parts_->wardrobe.locked_on(row.attachment.object);locked!=row.locked) {row.locked=locked;worn_dirty_=true;}
    unsigned sent=0;
    for(auto& row:worn_rows_) {
        if(row.props || row.attachment.object==session::Uuid{} || !row.attachment.region || sent>=16)continue;
        if(row.asked!=Clock::time_point{} && now-row.asked<std::chrono::seconds(10))continue;
        session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::select;
        edit.object={row.attachment.region,row.attachment.local_id,row.attachment.object};edit.locals={row.attachment.local_id};
        // Asked again later if the simulator did not answer; a queue that is full is tried again next frame.
        if(session_->edit_object(std::move(edit))){row.asked=now;row.selected=true;++sent;}
    }
    // Names of creators arrive later; draw again until each has.
    bool unresolved=false;
    if(auto names=session_->avatar_names())for(const auto& row:worn_rows_)if(row.props && row.creator!=session::Uuid{} && !names->get(row.creator))unresolved=true;
    if(unresolved && now-worn_drawn_>std::chrono::seconds(1))worn_dirty_=true;
    if(worn_dirty_)render_worn_attachments();
}

void Ui::note_object_properties(const session::ObjectProperties& properties) {
    note_area_properties(properties);
    if(!worn_avatar_)return;
    for(auto& row:worn_rows_) {
        if(row.attachment.object!=properties.id)continue;
        row.name=properties.name;row.creator=properties.creator;row.props=true;worn_dirty_=true;
        if(row.selected && session_) {
            row.selected=false;
            session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::deselect;
            edit.object={row.attachment.region,row.attachment.local_id,row.attachment.object};edit.locals={row.attachment.local_id};
            session_->edit_object(std::move(edit));
        }
    }
}

std::optional<std::pair<session::Uuid,std::uint64_t>> Ui::hovered_attachment() const {
    if(!worn_avatar_ || !context_)return {};
    for(const auto* element=context_->GetHoverElement();element;element=element->GetParentNode())
        if(element->IsClassSet("worn-row")) {
            const auto scene=element->GetAttribute<Rml::String>("data-scene","");
            if(scene.empty())return {};
            return std::pair{*worn_avatar_,std::stoull(scene)};
        }
    return {};
}

void Ui::render_worn_attachments() {
    worn_dirty_=false;worn_drawn_=Clock::now();
    auto* list=document_ ? document_->GetElementById("worn-list") : nullptr;
    if(!list)return;
    std::string filter;
    if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(kept_element("worn-filter")))filter=lower(field->GetValue());
    const auto names=session_ ? session_->avatar_names() : nullptr;
    struct Line {std::string point,name,creator_name;session::Uuid creator{};std::uint64_t scene=0;bool locked=false;};
    std::vector<Line> lines;
    for(const auto& row:worn_rows_) {
        Line line;line.point=row.attachment.point;line.scene=row.attachment.scene;line.creator=row.creator;line.locked=row.locked;
        line.name=!row.props ? "Loading..." : row.name.empty() ? std::string("Unnamed attachment") : readable(row.name);
        if(row.props && row.creator!=session::Uuid{}) {
            const auto name=names ? names->get(row.creator) : std::nullopt;
            line.creator_name=name && !name->display.empty() ? listed_name(row.creator,name->display) : "Loading...";
        }
        if(!filter.empty() && lower(line.name+"\n"+line.point+"\n"+line.creator_name).find(filter)==std::string::npos)continue;
        lines.push_back(std::move(line));
    }
    std::stable_sort(lines.begin(),lines.end(),[](const Line& a,const Line& b){return a.point!=b.point ? a.point<b.point : a.name<b.name;});
    std::string rml;
    for(const auto& line:lines)
        rml+="<div class=\"worn-row\" data-scene=\""+std::to_string(line.scene)+"\" data-creator=\""+session::inventory_uuid(line.creator)+"\" data-creator-name=\""+encode(line.creator_name)+
             "\"><span class=\"worn-point\">"+encode(line.point)+"</span><span class=\"worn-name\">"+(line.locked ? "<span class=\"worn-lock\"><span class=\"worn-shackle\"></span><span class=\"worn-lock-body\"></span></span>" : "")+encode(line.name)+"</span><span class=\"worn-creator\">"+encode(line.creator_name)+"</span></div>";
    list->SetInnerRML(rml);
    const auto pending=std::count_if(worn_rows_.begin(),worn_rows_.end(),[](const WornRow& row){return !row.props;});
    text("worn-status",worn_rows_.empty() ? "No visible attachments were found." : pending ? "Loading attachment details..." : lines.empty() ? "No attachments match your search." : "");
}

bool Ui::worn_attachments_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();
    if(id=="avatar-worn-attachments") {
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        const auto target=menu->GetAttribute<Rml::String>("data-avatar","");
        if(const auto avatar=session::parse_uuid(target))open_worn_attachments(*avatar,menu->GetAttribute<Rml::String>("data-name",target));
        return true;
    }
    if(id=="worn-attachments") {if(event.GetType()=="windowclose")close_worn_attachments();return true;}
    if(id=="worn-filter") {render_worn_attachments();return true;}
    if(id=="worn-list") {
        // A double click opens the creator's profile.
        for(auto* at=event.GetTargetElement();at && at!=element;at=at->GetParentNode())
            if(at->IsClassSet("worn-row")) {
                if(const auto creator=session::parse_uuid(at->GetAttribute<Rml::String>("data-creator",""));creator && *creator!=session::Uuid{})
                    open_profile(*creator,at->GetAttribute<Rml::String>("data-creator-name",""));
                break;
            }
        return true;
    }
    return false;
}

}
