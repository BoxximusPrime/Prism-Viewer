#include "ui.h"
#include "ui_elements.h"
#include "inventory.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <stdexcept>

// The texture picker window. What may be offered is picker:: (texture_picker.h); this file shows it and asks the
// handler (main.cpp) to apply what is chosen.
namespace prism {
namespace {
using picker::Entry;using picker::Source;using picker::Target;
constexpr std::size_t shown_limit=160;
struct SourceInfo {Source source;const char* id;const char* name;};
constexpr SourceInfo sources[]{{Source::recent,"recent","Recent"},{Source::inventory,"inventory","Inventory"},{Source::library,"library","Library"},
                               {Source::local,"local","Local files"},{Source::scene,"scene","In the scene"}};
const char* target_name(Target target) {
    switch(target) {
    case Target::diffuse: return "Diffuse texture";
    case Target::sculpt: return "Sculpt map";
    case Target::projector: return "Projector image";
    case Target::profile: return "Picture";
    case Target::outfit_photo: return "Photo";
    case Target::wearable: case Target::wearable_alpha: return "Texture";
    case Target::normal: return "Normal map";
    case Target::specular: return "Specular map";
    case Target::material: return "PBR material";
    case Target::parcel_snapshot: return "Snapshot";
    case Target::parcel_media: return "Media texture";
    case Target::environment: return "Texture";
    }
    return "";
}
const char* source_name(Source source) {for(const auto& s:sources)if(s.source==source)return s.name;return "";}
std::string thumb_image(const session::Uuid& id) {return "picker-thumb-"+session::inventory_uuid(id)+".png";}
std::string local_image(const local::Texture& t,bool thumbnail) {return std::string("picker-local-")+(thumbnail ? "thumb-" : "")+t.key+"-"+std::to_string(t.revision)+".png";}
std::string with_commas(std::size_t n) {
    auto text=std::to_string(n);
    for(std::ptrdiff_t at=std::ptrdiff_t(text.size())-3;at>0;at-=3)text.insert(std::size_t(at),",");
    return text;
}
// The same texture, whichever source lists it; a local file is the same file.
bool same(const Entry& a,const Entry& b) {
    if(a.source==Source::local || b.source==Source::local)return a.key==b.key;
    return a.asset==b.asset && (a.asset!=session::Uuid{} || a.key==b.key);
}
Entry none_entry() {Entry e;e.source=Source::recent;e.key="none";e.name="None";e.detail="No texture";e.full=false;return e;}
}

void Ui::bind_texture_picker(Rml::ElementDocument* document) {
    auto* window=document->GetElementById("texture-picker");
    window->AddEventListener("windowclose",this);
    for(const auto& s:sources)document->GetElementById((std::string("picker-source-")+s.id).c_str())->AddEventListener("click",this);
    for(const char* id:{"picker-view-grid","picker-view-list","picker-add-files","picker-pipette","picker-copy-uuid","picker-remove-file",
                        "picker-revert","picker-cancel","picker-use","picker-quick","picker-grid"})
        document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("picker-grid")->AddEventListener("dblclick",this);
    document->GetElementById("picker-search")->AddEventListener("change",this);
    document->GetElementById("picker-live")->AddEventListener("change",this);
    // A reloaded document starts with nothing drawn: everything is shown again from the state.
    texture_picker_.thumbnails_ready.clear();texture_picker_.preview_image.clear();texture_picker_.preview_key.clear();
    texture_picker_.dirty=true;
}

void Ui::set_texture_picker_handler(std::function<picker::Reply(const picker::Request&)> handler) {texture_picker_handler_=std::move(handler);}
void Ui::set_texture_picker_scene(std::function<std::vector<picker::SceneFace>()> scene) {texture_picker_scene_=std::move(scene);}

const picker::Holdings& Ui::texture_holdings() {
    auto& tp=texture_picker_;
    if(tp.holdings_test || !inventory_model_)return tp.holdings;
    const auto now=std::chrono::steady_clock::now();
    const auto revision=inventory_model_->revision();
    if(revision==tp.holdings_revision || now<tp.holdings_refresh)return tp.holdings;
    // While the inventory loads it changes often: the list is rebuilt at most once a second.
    tp.holdings_revision=revision;tp.holdings_refresh=now+std::chrono::seconds(1);
    const auto agent=session::parse_uuid(inventory_model_->account_id()).value_or(session::Uuid{});
    auto listed=inventory_model_->texture_items();
    std::vector<picker::Held> held;held.reserve(listed.items.size());
    for(auto& t:listed.items)if(auto h=picker::held_item(t.item,std::move(t.folder),t.library,t.trash,agent))held.push_back(std::move(*h));
    // Most inventory changes are not to textures: the list is redrawn only when the textures held changed.
    const auto before=tp.holdings.items();
    const bool changed=!std::equal(before.begin(),before.end(),held.begin(),held.end()) || tp.holdings_complete!=listed.complete;
    if(changed){tp.holdings=picker::Holdings(std::move(held));tp.holdings_complete=listed.complete;tp.dirty=true;}
    return tp.holdings;
}

const picker::Holdings& Ui::material_holdings() {
    auto& tp=texture_picker_;
    if(tp.holdings_test || !inventory_model_)return tp.materials;
    const auto now=std::chrono::steady_clock::now();
    const auto revision=inventory_model_->revision();
    if(revision==tp.materials_revision || now<tp.materials_refresh)return tp.materials;
    tp.materials_revision=revision;tp.materials_refresh=now+std::chrono::seconds(1);
    const auto agent=session::parse_uuid(inventory_model_->account_id()).value_or(session::Uuid{});
    auto listed=inventory_model_->texture_items(true);
    std::vector<picker::Held> held;held.reserve(listed.items.size());
    for(auto& t:listed.items)if(auto h=picker::held_item(t.item,std::move(t.folder),t.library,t.trash,agent,true))held.push_back(std::move(*h));
    const auto before=tp.materials.items();
    if(!std::equal(before.begin(),before.end(),held.begin(),held.end()) || tp.materials_complete!=listed.complete) {
        tp.materials=picker::Holdings(std::move(held));tp.materials_complete=listed.complete;if(tp.material())tp.dirty=true;
    }
    return tp.materials;
}

bool Ui::matball(const session::Uuid& id) {
    if(id==session::Uuid{} || !assets_)return false;
    auto [found,fresh]=matballs_.try_emplace(id);
    auto& ball=found->second;ball.used=++matball_clock_;
    if(fresh)ball.material=assets_.request_material(id,10);
    return ball.ready;
}

void Ui::update_matballs() {
    std::size_t drawing=0;bool drawn=false;
    for(const auto& [id,ball]:matballs_)if(ball.drawing.valid())++drawing;
    for(auto& [id,ball]:matballs_) {
        if(ball.ready || ball.failed)continue;
        if(ball.drawing.valid()) {
            if(ball.drawing.wait_for(std::chrono::seconds(0))!=std::future_status::ready)continue;
            auto image=ball.drawing.get();--drawing;
            if(!image){ball.failed=true;continue;}
            renderer_.set_avatar_image(matball_image(id),std::move(image));
            // What it was drawn from is let go: the picture is all that is kept.
            ball.ready=drawn=true;ball.material={};for(auto& t:ball.textures)t={};
            continue;
        }
        const auto loaded=ball.material.snapshot();
        const auto status=loaded.status();
        if(!status.final() || !loaded.value){if(!status.needs_poll())ball.failed=true;continue;}
        if(!ball.asked) {
            ball.asked=true;
            for(unsigned slot=0;slot<material::slot_count;++slot)
                if(const auto& image=loaded.value->textures[slot].image;image && *image!=session::Uuid{})
                    ball.textures[slot]=assets_.request_texture(*image,{10,256,texture::Sampling::srgb_mips});
        }
        // A texture that can't be had is drawn without; one still coming is waited for.
        bool waiting=false;material::BallTextures images{};
        for(unsigned slot=0;slot<material::slot_count;++slot) {
            if(!ball.textures[slot])continue;
            const auto asset=ball.textures[slot].snapshot();
            if(asset.status().final())images[slot]=asset.image;else if(asset.status().needs_poll())waiting=true;
        }
        if(waiting || drawing>=2)continue;
        ball.drawing=std::async(std::launch::async,[pbr=loaded.value,images]{return material::draw_ball(*pbr,images);});
        ++drawing;
    }
    // The least recently asked for go first, past 192 (not while being drawn).
    while(matballs_.size()>192) {
        auto oldest=matballs_.end();
        for(auto it=matballs_.begin();it!=matballs_.end();++it)
            if(!it->second.drawing.valid() && (oldest==matballs_.end() || it->second.used<oldest->second.used))oldest=it;
        if(oldest==matballs_.end())break;
        if(oldest->second.ready){const auto name=matball_image(oldest->first);Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
        matballs_.erase(oldest);
    }
    if(!drawn)return;
    // A ball just drawn shows where it is wanted.
    show_build_pbr_ball();
    auto& tp=texture_picker_;
    if(tp.open && tp.material() && document_) {
        for(std::size_t i=0;i<tp.shown.size();++i) {
            const auto& e=tp.shown[i];
            if(e.asset==session::Uuid{} || !matballs_.contains(e.asset) || !matballs_.at(e.asset).ready)continue;
            if(auto* image=kept_element(("picker-thumb-"+std::to_string(i)).c_str());image && image->GetAttribute<Rml::String>("src","").empty()) {
                image->SetAttribute("src","/"+matball_image(e.asset));image->SetClass("gone",false);
            }
        }
        if(tp.selected)render_texture_picker_preview();
    }
}

picker::Reply Ui::texture_picker_request(picker::Request::Action action,const session::Uuid& texture,bool local) {
    if(texture_picker_.target==Target::profile)return profile_edit_picker(action,texture);
    if(texture_picker_.target==Target::outfit_photo)return outfit_photo_picker(action,texture);
    if(texture_picker_.target==Target::parcel_snapshot || texture_picker_.target==Target::parcel_media)return parcel_texture_picker(action,texture);
    if(texture_picker_.target==Target::environment)return environment_texture_picker(action,texture);
    if(texture_picker_.target==Target::wearable || texture_picker_.target==Target::wearable_alpha)return wearable_editor_picker(action,texture);
    if(!texture_picker_handler_)return {"Textures can't be changed right now."};
    picker::Request request;request.action=action;request.target=texture_picker_.target;request.texture=texture;request.local=local;
    return texture_picker_handler_(request);
}

void Ui::open_texture_picker(Target target) {
    if(!document_)return;
    auto& tp=texture_picker_;
    auto* window=static_cast<UiWindow*>(kept_element("texture-picker"));
    if(tp.open && tp.target==target){window->Focus();return;}
    if(tp.open)close_texture_picker(false);
    tp.target=target;tp.selected.reset();tp.applied=false;tp.applied_key.clear();tp.pipette=false;tp.note.clear();tp.note_ok=false;
    tp.query.clear();tp.was.reset();tp.was_known=false;tp.subject.clear();
    // Materials come from the inventory and the library only.
    if(tp.material() && tp.source!=Source::inventory && tp.source!=Source::library && tp.source!=Source::recent)tp.source=Source::inventory;
    static_cast<Rml::ElementFormControlInput*>(kept_element("picker-search"))->SetValue("");
    tp.open=true;
    const auto reply=texture_picker_request(picker::Request::Action::open);
    if(!reply.error.empty())tp.note=reply.error;
    else {tp.was=reply.current;tp.was_known=true;tp.subject=reply.subject;}
    texture_holdings();material_holdings();
    tp.scene_refresh={};tp.dirty=true;
    window->SetOpen(true);window->Focus();
    update_texture_picker();
}

void Ui::close_texture_picker(bool keep) {
    auto& tp=texture_picker_;
    if(!tp.open)return;
    if(!keep && tp.applied)texture_picker_request(picker::Request::Action::revert);
    texture_picker_request(picker::Request::Action::close);
    tp.open=false;tp.pipette=false;tp.applied=false;tp.applied_key.clear();tp.selected.reset();tp.preview={};
    release_texture_picker_images(true);
    if(document_)static_cast<UiWindow*>(kept_element("texture-picker"))->SetOpen(false);
}

void Ui::release_texture_picker_images(bool all) {
    auto& tp=texture_picker_;
    std::set<session::Uuid> keep;
    if(!all)for(const auto& e:tp.shown)if(e.source!=Source::local)keep.insert(e.asset);
    for(auto it=tp.thumbnails.begin();it!=tp.thumbnails.end();) {
        if(keep.contains(it->first)){++it;continue;}
        if(tp.thumbnails_ready.erase(it->first)) {
            const auto name=thumb_image(it->first);
            Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);
        }
        it=tp.thumbnails.erase(it);
    }
    if(all && !tp.preview_image.empty()) {
        Rml::ReleaseTexture(tp.preview_image,&renderer_);renderer_.remove_avatar_image(tp.preview_image);
        tp.preview_image.clear();tp.preview_key.clear();
    }
}

std::vector<Entry> Ui::local_texture_entries() const {
    std::vector<Entry> out;
    for(const auto& t:local_textures_->textures()) {
        Entry e;e.source=Source::local;e.asset=t.id;e.key=t.key;e.name=t.path.filename().string();e.detail=t.path.string();
        e.usable=bool(t.image);e.alpha=t.image && !t.image->opaque;
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<Entry> Ui::texture_source_entries(Source source) const {
    const auto& tp=texture_picker_;
    std::vector<Entry> out;
    // A material target lists material items; Recent keeps only the ones held (textures in it drop out by the rule).
    const bool material=tp.material();
    switch(source) {
    case Source::recent: out=picker::recent_entries(tp.held(),tp.recent,material ? std::vector<Entry>{} : local_texture_entries());break;
    case Source::inventory: out=picker::inventory_entries(tp.held(),false);break;
    case Source::library: out=picker::inventory_entries(tp.held(),true);break;
    case Source::local: if(!material)out=local_texture_entries();break;
    case Source::scene: if(!material)out=tp.scene;break;
    }
    // Local files go only where this viewer can show them.
    if(!picker::allows_local(tp.target))for(auto& e:out)if(e.source==Source::local)e.usable=false;
    return out;
}

void Ui::add_local_texture_files() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) {texture_picker_.note="Files can't be chosen on this computer.";return;}
    const COMDLG_FILTERSPEC types[]{{L"Images",L"*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.gif;*.tif;*.tiff;*.webp"},{L"All files",L"*.*"}};
    dialog->SetFileTypes(2,types);dialog->SetTitle(L"Use image files as textures");
    DWORD options=0;dialog->GetOptions(&options);dialog->SetOptions(options|FOS_ALLOWMULTISELECT|FOS_FILEMUSTEXIST|FOS_FORCEFILESYSTEM);
    if(FAILED(dialog->Show(window_)))return;
    ComPtr<IShellItemArray> items;if(FAILED(dialog->GetResults(&items)))return;
    DWORD count=0;items->GetCount(&count);
    std::string last,error;
    for(DWORD i=0;i<count;++i) {
        ComPtr<IShellItem> item;PWSTR path=nullptr;
        if(FAILED(items->GetItemAt(i,&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path)))continue;
        auto key=local_textures_->add(std::filesystem::path(path),error);CoTaskMemFree(path);
        if(!key.empty())last=std::move(key);
    }
    auto& tp=texture_picker_;
    tp.source=Source::local;tp.note=error;tp.note_ok=false;tp.dirty=true;
}

void Ui::select_texture_entry(const Entry& entry) {
    auto& tp=texture_picker_;
    tp.selected=entry;tp.note.clear();tp.note_ok=false;
    if(!entry.usable) {
        tp.note=entry.source==Source::local ? (local_textures_->find(entry.key) && !local_textures_->find(entry.key)->image ? "This file couldn't be loaded." :
            "Local files can be used as face textures only, for now.") : "You can't copy this texture, so it can't be used here.";
    } else if(tp.live) {
        const auto reply=texture_picker_request(picker::Request::Action::apply,entry.asset,entry.source==Source::local);
        if(!reply.error.empty())tp.note=reply.error;
        else {tp.applied=true;tp.applied_key=entry.key;}
    }
    render_texture_picker(false);
}

void Ui::finish_texture_pipette(std::optional<session::Uuid> texture) {
    auto& tp=texture_picker_;
    if(!tp.open || !tp.pipette)return;
    tp.pipette=false;tp.dirty=true;
    if(!texture || *texture==session::Uuid{}){tp.note="There's no texture there to pick.";tp.note_ok=false;return;}
    // Only a texture the agent already holds is taken; nothing else about it is shown.
    auto entry=picker::held_entry(texture_holdings(),*texture,Source::scene);
    if(!entry){tp.note="That texture isn't in your inventory or the library, so it can't be used.";tp.note_ok=false;return;}
    entry->detail="Picked from the world";
    select_texture_entry(*entry);
    if(tp.note.empty()){tp.note="Picked from the world.";tp.note_ok=true;}
}

bool Ui::texture_picker_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(!document_)return false;
    auto& tp=texture_picker_;
    if(id=="texture-picker" && type=="windowclose"){close_texture_picker(false);return true;}
    if(!element->Closest("#texture-picker"))return false;
    if(type=="click" && id.starts_with("picker-source-")) {
        for(const auto& s:sources)if(id=="picker-source-"+std::string(s.id))tp.source=s.source;
        tp.scene_refresh={};tp.dirty=true;update_texture_picker();return true;
    }
    if(type=="click" && (id=="picker-view-grid" || id=="picker-view-list")){tp.list=id=="picker-view-list";tp.dirty=true;render_texture_picker();return true;}
    if(type=="change" && id=="picker-search") {
        const auto value=static_cast<Rml::ElementFormControlInput*>(element)->GetValue();
        if(value!=tp.query){tp.query=value;tp.dirty=true;render_texture_picker();}
        return true;
    }
    if(type=="change" && id=="picker-live"){tp.live=element->HasAttribute("checked");return true;}
    if(id=="picker-grid" && (type=="click" || type=="dblclick")) {
        auto* tile=event.GetTargetElement();
        while(tile && tile!=element && !tile->IsClassSet("picker-tile"))tile=tile->GetParentNode();
        if(!tile || tile==element)return true;
        const auto index=tile->GetAttribute<int>("data-index",-1);
        if(index<0 || std::size_t(index)>=tp.shown.size())return true;
        const auto entry=tp.shown[std::size_t(index)];
        if(type=="click" && !(tp.selected && same(*tp.selected,entry)))select_texture_entry(entry);
        if(type=="dblclick" && entry.usable)kept_element("picker-use")->Click();
        return true;
    }
    if(id=="picker-quick" && type=="click") {
        auto* button=event.GetTargetElement();
        if(!button || !button->HasAttribute("data-texture"))return true;
        const auto texture=button->GetAttribute<Rml::String>("data-texture","");
        if(texture.empty()){select_texture_entry(none_entry());return true;}
        const auto parsed=session::parse_uuid(texture);
        // What a sky or water uses by default is everyone's, and in no inventory.
        if(parsed && tp.target==Target::environment)for(const auto& [label,id]:environment_texture_.quick)if(id==*parsed) {
            Entry entry;entry.source=Source::recent;entry.asset=id;entry.key=session::inventory_uuid(id);entry.name=label;entry.detail="Built in";entry.full=true;
            select_texture_entry(entry);return true;
        }
        if(parsed)if(auto entry=picker::held_entry(tp.held(),*parsed,Source::recent))select_texture_entry(*entry);
        return true;
    }
    if(type!="click")return false;
    if(id=="picker-pipette") {
        tp.pipette=!tp.pipette;tp.pipette_started=std::chrono::steady_clock::now();
        tp.note=tp.pipette ? "Click a face in the world." : "";tp.note_ok=true;render_texture_picker(false);return true;
    }
    if(id=="picker-add-files"){add_local_texture_files();render_texture_picker();return true;}
    if(id=="picker-copy-uuid") {
        if(tp.selected && tp.selected->full && tp.selected->source!=Source::local && tp.selected->asset!=session::Uuid{}) {
            system_.SetClipboardText(session::inventory_uuid(tp.selected->asset));tp.note="UUID copied.";tp.note_ok=true;render_texture_picker(false);
        }
        return true;
    }
    if(id=="picker-remove-file") {
        if(tp.selected && tp.selected->source==Source::local) {
            local_textures_->remove(tp.selected->key);std::erase_if(tp.recent,[&](const Entry& e){return e.key==tp.selected->key;});
            tp.selected.reset();tp.dirty=true;render_texture_picker();
        }
        return true;
    }
    if(id=="picker-revert") {
        if(tp.applied) {
            const auto reply=texture_picker_request(picker::Request::Action::revert);
            tp.applied=false;tp.applied_key.clear();tp.selected.reset();
            tp.note=reply.error.empty() ? "Put back as it was." : reply.error;tp.note_ok=reply.error.empty();
        }
        render_texture_picker(false);return true;
    }
    if(id=="picker-cancel"){close_texture_picker(false);return true;}
    if(id=="picker-use") {
        if(!tp.selected || !tp.selected->usable)return true;
        const auto chosen=*tp.selected;
        if(!(tp.applied && tp.applied_key==chosen.key)) {
            const auto reply=texture_picker_request(picker::Request::Action::apply,chosen.asset,chosen.source==Source::local);
            if(!reply.error.empty()){tp.note=reply.error;tp.note_ok=false;render_texture_picker(false);return true;}
        }
        if(chosen.key!="none")picker::remember(tp.recent,chosen);
        tp.applied=false;close_texture_picker(true);return true;
    }
    return true;
}

void Ui::update_texture_picker() {
    auto& tp=texture_picker_;
    // Local files are watched whether or not the window is open: faces showing them follow their changes.
    if(local_textures_->poll() || local_textures_->revision()!=tp.local_revision) {
        tp.local_revision=local_textures_->revision();
        if(tp.open){tp.dirty=true;if(tp.selected && tp.selected->source==Source::local)tp.preview_key.clear();}
    }
    if(!tp.open || !document_)return;
    texture_holdings();if(tp.material())material_holdings();
    // The search follows the field however its text changed (typed, pasted, or set).
    if(const auto value=static_cast<Rml::ElementFormControlInput*>(kept_element("picker-search"))->GetValue();value!=tp.query){tp.query=value;tp.dirty=true;}
    const auto now=std::chrono::steady_clock::now();
    if(texture_picker_scene_ && now>=tp.scene_refresh && !tp.material()) {
        tp.scene_refresh=now+std::chrono::seconds(2);
        const auto faces=texture_picker_scene_();
        auto scene=picker::scene_entries(tp.holdings,faces);
        if(scene.entries!=tp.scene || scene.hidden!=tp.scene_hidden){tp.scene=std::move(scene.entries);tp.scene_hidden=scene.hidden;tp.dirty=true;}
    }
    if(tp.dirty)render_texture_picker();
    // Materials show balls, asked for while their tiles are shown (update_matballs puts each in when it is drawn).
    if(tp.material())for(const auto& e:tp.shown)matball(e.asset);
    // Thumbnails arrive one by one; each is put into its tile when it does.
    if(assets_ && !tp.material())for(std::size_t i=0;i<tp.shown.size();++i) {
        const auto& e=tp.shown[i];
        if(e.source==Source::local || e.asset==session::Uuid{} || tp.thumbnails_ready.contains(e.asset))continue;
        auto& handle=tp.thumbnails[e.asset];
        if(!handle)handle=assets_.request_texture(e.asset,{25,128,texture::Sampling::srgb_mips});
        const auto asset=handle.snapshot();
        if(!asset.status().final() || !asset.image)continue;
        const auto name=thumb_image(e.asset);renderer_.set_avatar_image(name,asset.image);tp.thumbnails_ready.insert(e.asset);
        for(std::size_t j=i;j<tp.shown.size();++j)if(tp.shown[j].asset==e.asset)
            if(auto* image=kept_element(("picker-thumb-"+std::to_string(j)).c_str())){image->SetAttribute("src","/"+name);image->SetClass("gone",false);}
    }
    if(tp.preview) {
        const auto asset=tp.preview.snapshot();
        if(asset.status().final()) {
            if(asset.image) {
                tp.preview_image="picker-preview-"+session::inventory_uuid(tp.selected ? tp.selected->asset : session::Uuid{})+".png";
                renderer_.set_avatar_image(tp.preview_image,asset.image);
                tp.preview_width=asset.image->width;tp.preview_height=asset.image->height;tp.preview_alpha=!asset.image->opaque;
            } else tp.preview_failed=true;
            tp.preview={};render_texture_picker_preview();
        }
    }
}

void Ui::render_texture_picker(bool rebuild) {
    if(!document_)return;
    auto& tp=texture_picker_;
    const auto get=[&](const char* id){return kept_element(id);};
    const auto enable=[](Rml::Element* e,bool on){if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");};
    text("picker-target",tp.subject.empty() ? std::string(target_name(tp.target)) : std::string(target_name(tp.target))+" \xC2\xB7 "+tp.subject);
    // Sources and their counts.
    for(const auto& s:sources) {
        auto* button=get((std::string("picker-source-")+s.id).c_str());
        button->SetClass("selected",tp.source==s.source);
        button->SetClass("gone",tp.material() && (s.source==Source::local || s.source==Source::scene));
        const auto count=texture_source_entries(s.source).size();
        text(get((std::string("picker-count-")+s.id).c_str()),count ? with_commas(count) : "");
    }
    get("picker-view-grid")->SetClass("selected",!tp.list);get("picker-view-list")->SetClass("selected",tp.list);
    get("picker-pipette")->SetClass("selected",tp.pipette);get("picker-pipette")->SetClass("gone",tp.material());
    get("picker-add-files")->SetClass("gone",tp.source!=Source::local);
    std::string context;
    switch(tp.source) {
    case Source::recent: context=tp.material() ? "Materials you've used this session" : "Textures you've used this session";break;
    case Source::inventory: context=tp.material() ? (tp.materials_complete ? "Your materials" : "Your materials (your inventory is still loading)") :
                                    tp.holdings_complete ? "Your textures" : "Your textures (your inventory is still loading)";break;
    case Source::library: context=tp.material() ? "Materials everyone has" : "Textures everyone has";break;
    case Source::local: context="Only you see these. A file saved again updates by itself.";break;
    case Source::scene: context="Only textures you have in your inventory or the library";break;
    }
    if(tp.pipette)context="Click a face in the world to use its texture.";
    text("picker-context",context);
    if(rebuild) {
        tp.dirty=false;
        auto all=texture_source_entries(tp.source);
        std::vector<Entry> found;std::string footnote;
        for(auto& e:all)if(picker::matches(e,tp.query))found.push_back(std::move(e));
        // A typed UUID: offered only when it passes the rule.
        if(const auto typed=picker::query_uuid(tp.query);typed && found.empty() && tp.source!=Source::local) {
            if(auto entry=picker::held_entry(tp.held(),*typed,Source::recent))found.push_back(std::move(*entry));
            else footnote=tp.material() ? "That UUID isn't a material you have, so it can't be used." : "That UUID isn't a texture you have, so it can't be used.";
        }
        tp.total=found.size();
        if(found.size()>shown_limit)found.resize(shown_limit);
        tp.shown=std::move(found);
        release_texture_picker_images(false);
        if(footnote.empty() && tp.source==Source::scene && tp.scene_hidden)
            footnote=with_commas(tp.scene_hidden)+(tp.scene_hidden==1 ? " face hidden: its texture isn't" : " faces hidden: their textures aren't")+" in your inventory or the library.";
        if(footnote.empty() && tp.total>tp.shown.size())footnote="Showing "+with_commas(tp.shown.size())+" of "+with_commas(tp.total)+". Search to narrow it down.";
        auto* note=get("picker-footnote");text(note,footnote);note->SetClass("gone",footnote.empty());
        auto* grid=get("picker-grid");
        grid->SetClass("picker-list",tp.list);
        // Redrawn in place, the list keeps where it was scrolled to; another source or search starts at the top.
        const auto view=std::to_string(int(tp.source))+(tp.list ? "l" : "g")+tp.query;
        const float scroll=grid->GetAttribute<Rml::String>("data-view","")==view ? grid->GetScrollTop() : 0.f;
        grid->SetAttribute("data-view",view);
        while(auto* child=grid->GetFirstChild())grid->RemoveChild(child);
        if(tp.shown.empty()) {
            auto empty=document_->CreateElement("div");empty->SetClass("picker-empty",true);
            const char* message=!tp.query.empty() ? "Nothing matches that search." :
                tp.source==Source::recent ? "Textures you use show up here." :
                tp.source==Source::local ? "Add image files from this computer to try them on faces." :
                tp.source==Source::scene ? "No textures you own are on faces near you." : "No textures here yet.";
            empty->AppendChild(document_->CreateTextNode(message));grid->AppendChild(std::move(empty));
        }
        for(std::size_t i=0;i<tp.shown.size();++i) {
            const auto& e=tp.shown[i];
            auto tile=document_->CreateElement("button");
            tile->SetClass("picker-tile",true);tile->SetClass("picker-unusable",!e.usable);
            tile->SetAttribute("data-index",int(i));tile->SetAttribute("title",e.detail.empty() ? e.name : e.name+"\n"+e.detail);
            auto swatch=document_->CreateElement("div");swatch->SetClass("picker-swatch",true);swatch->SetClass("picker-checker",true);
            auto image=document_->CreateElement("img");image->SetId("picker-thumb-"+std::to_string(i));
            std::string source;
            if(e.source==Source::local){if(const auto* t=local_textures_->find(e.key);t && t->thumbnail){const auto name=local_image(*t,true);renderer_.set_avatar_image(name,t->thumbnail);source="/"+name;}}
            else if(tp.material()){if(matball(e.asset))source="/"+matball_image(e.asset);}
            else if(tp.thumbnails_ready.contains(e.asset))source="/"+thumb_image(e.asset);
            if(!source.empty())image->SetAttribute("src",source);else image->SetClass("gone",true);
            swatch->AppendChild(std::move(image));
            tile->AppendChild(std::move(swatch));
            auto label=document_->CreateElement("div");label->SetClass("picker-label",true);label->AppendChild(document_->CreateTextNode(e.name));tile->AppendChild(std::move(label));
            auto detail=document_->CreateElement("div");detail->SetClass("picker-detail",true);detail->AppendChild(document_->CreateTextNode(e.detail));tile->AppendChild(std::move(detail));
            const char* badge=e.source==Source::local ? (e.usable ? "live" : "faces only") : !e.usable ? "no copy" : nullptr;
            if(badge){auto b=document_->CreateElement("div");b->SetClass("picker-badge",true);b->SetClass("live",e.usable);b->AppendChild(document_->CreateTextNode(badge));tile->AppendChild(std::move(b));}
            grid->AppendChild(std::move(tile));
        }
        grid->SetScrollTop(scroll);
        // Quick picks for this target.
        auto* quick=get("picker-quick");
        while(auto* child=quick->GetFirstChild())quick->RemoveChild(child);
        const auto offer=[&](const std::string& name,const std::string& texture) {
            auto button=document_->CreateElement("button");button->SetAttribute("data-texture",texture);
            button->AppendChild(document_->CreateTextNode(name));quick->AppendChild(std::move(button));
        };
        for(const auto& pick:picker::quick_picks(tp.target))offer(pick.name,pick.texture);
        if(tp.target==Target::environment)for(const auto& [label,id]:environment_texture_.quick)offer(label,session::inventory_uuid(id));
    }
    // Selection marks.
    if(auto* grid=get("picker-grid"))for(int i=0;i<grid->GetNumChildren();++i) {
        auto* tile=grid->GetChild(i);const auto index=tile->GetAttribute<int>("data-index",-1);
        if(index>=0 && std::size_t(index)<tp.shown.size())tile->SetClass("selected",tp.selected && same(*tp.selected,tp.shown[std::size_t(index)]));
    }
    auto* note=get("picker-note");text(note,tp.note);note->SetClass("gone",tp.note.empty());note->SetClass("ok",tp.note_ok);
    std::string was;
    if(tp.was_known)was=tp.was ? "Was: "+picker::texture_label(tp.held(),*tp.was) : tp.material() ? "Was: several materials" : "Was: several textures";
    if(tp.was && tp.target==Target::environment)for(const auto& [label,id]:environment_texture_.quick)if(id==*tp.was){was="Was: "+label;break;}
    text("picker-was",was);
    enable(get("picker-use"),tp.selected && tp.selected->usable);
    enable(get("picker-revert"),tp.applied);
    auto* live=get("picker-live");if(tp.live)live->SetAttribute("checked","");else live->RemoveAttribute("checked");
    render_texture_picker_preview();
}

void Ui::render_texture_picker_preview() {
    if(!document_)return;
    auto& tp=texture_picker_;
    const auto get=[&](const char* id){return kept_element(id);};
    auto* image=get("picker-preview-image");auto* meta=get("picker-meta");
    while(auto* child=meta->GetFirstChild())meta->RemoveChild(child);
    const auto row=[&](const std::string& key,const std::string& value) {
        auto r=document_->CreateElement("div");r->SetClass("picker-row",true);
        auto k=document_->CreateElement("div");k->SetClass("picker-key",true);k->AppendChild(document_->CreateTextNode(key));r->AppendChild(std::move(k));
        auto v=document_->CreateElement("div");v->SetClass("picker-value",true);v->SetAttribute("title",value);v->AppendChild(document_->CreateTextNode(value));r->AppendChild(std::move(v));
        meta->AppendChild(std::move(r));
    };
    const auto size=[](std::uint32_t w,std::uint32_t h){return std::to_string(w)+" \xC3\x97 "+std::to_string(h);};
    std::string status,shown;bool copy=false,remove=false;
    if(!tp.selected) {status="Choose a texture";text("picker-name","");}
    else {
        const auto& e=*tp.selected;
        text("picker-name",e.name);
        if(e.source==Source::local) {
            remove=true;
            if(const auto* t=local_textures_->find(e.key)) {
                if(t->image){shown=local_image(*t,false);renderer_.set_avatar_image(shown,t->image);row("Size",size(t->width,t->height));row("Alpha",t->image->opaque ? "None" : "Yes");}
                else status=t->error.empty() ? "Loading..." : t->error;
                row("File",t->path.string());row("Seen by","Only you");
                if(!t->error.empty() && t->image)row("Last load",t->error);
            }
        } else if(e.asset==session::Uuid{}) status=tp.material() ? "No material" : "No texture";
        else if(tp.material()) {
            // A material shows its ball once drawn.
            if(matball(e.asset))shown=matball_image(e.asset);else status="Drawing...";
            row("From",e.detail=="Built in" ? "Built in" : e.detail=="Library" ? "Library" : source_name(e.source));
            if(!e.detail.empty() && e.detail!="Built in" && e.detail!="Library")row("Folder",e.detail);
            if(e.source==Source::inventory || e.source==Source::library)row("Permissions",e.full ? "Full" : e.usable ? "Copy" : "No copy");
            copy=e.full;
        } else {
            if(tp.preview_key!=e.key+session::inventory_uuid(e.asset)) {
                if(!tp.preview_image.empty()){Rml::ReleaseTexture(tp.preview_image,&renderer_);renderer_.remove_avatar_image(tp.preview_image);tp.preview_image.clear();}
                tp.preview_key=e.key+session::inventory_uuid(e.asset);tp.preview_width=tp.preview_height=0;tp.preview_failed=false;
                tp.preview=assets_ ? assets_.request_texture(e.asset,{50,2048,texture::Sampling::srgb_mips}) : texture::Assets::Handle{};
            }
            if(!tp.preview_image.empty()) {
                shown=tp.preview_image;row("Size",size(tp.preview_width,tp.preview_height));row("Alpha",tp.preview_alpha ? "Yes" : "None");
            } else status=tp.preview_failed || !assets_ ? "Preview unavailable" : "Loading...";
            row("From",e.detail=="Built in" ? "Built in" : e.detail=="Library" ? "Library" : source_name(e.source));
            if(!e.detail.empty() && e.detail!="Built in" && e.detail!="Library")row(e.source==Source::scene ? "Found" : "Folder",e.detail);
            if(e.source==Source::inventory || e.source==Source::library)row("Permissions",e.full ? "Full" : e.usable ? "Copy" : "No copy");
            copy=e.full;
        }
    }
    if(!shown.empty()){image->SetAttribute("src","/"+shown);image->SetClass("gone",false);}else image->SetClass("gone",true);
    text("picker-preview-status",status);get("picker-preview-status")->SetClass("gone",status.empty());
    get("picker-copy-uuid")->SetClass("gone",!copy);get("picker-remove-file")->SetClass("gone",!remove);
}

}
