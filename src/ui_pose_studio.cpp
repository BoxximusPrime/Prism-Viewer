// Pose studio window (ui/pose-studio.rml), from Me > Pose studio or photo mode's pose button: start and stop posing,
// the handles' axes, the bones by body part with their turns, and the selected bone's turn and offset: each slider moves
// them from where its drag began and springs back to the middle when let go; the boxes beside them take exact values. Closing
// it ends posing. pose_studio.h holds the pose itself and the handles in the world.
#include "ui.h"
#include "ui_elements.h"
#include "pose_studio.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
namespace prism {
namespace {
constexpr const char* rotation_ids[3]{"pose-rot-x","pose-rot-y","pose-rot-z"};
constexpr const char* offset_ids[3]{"pose-pos-x","pose-pos-y","pose-pos-z"};
constexpr const char* buttons[]{"menu-pose-studio","menu-posebox-stop","posebox-stop","pose-start","pose-local","pose-handles","pose-bones",
    "pose-save","pose-load","pose-reset-bone","pose-reset-all"};
std::string lower(std::string s) {for(auto& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
std::optional<float> parse(std::string_view text,float limit) {
    const auto first=text.find_first_not_of(" \t");if(first==text.npos)return {};
    text=text.substr(first);
    while(!text.empty() && (text.back()==' ' || text.back()=='m' || text.back()=='\xB0' || text.back()=='\xC2'))text.remove_suffix(1);
    if(text.starts_with('+'))text.remove_prefix(1);
    float value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || !std::isfinite(value) || std::abs(value)>limit)return {};
    return value;
}
std::string degrees_text(float v) {return std::format("{:.1f}\xC2\xB0",std::abs(v)<.05f ? 0.f : v);}
std::string metres_text(float v) {return std::format("{:.3f} m",std::abs(v)<.0005f ? 0.f : v);}
Rml::ElementFormControlInput* input(Rml::Element* e) {return static_cast<Rml::ElementFormControlInput*>(e);}
void enable(Rml::Element* e,bool on) {if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");}
}

void Ui::bind_pose_studio(Rml::ElementDocument* document) {
    for(const char* id:buttons)document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("pose-studio")->AddEventListener("windowclose",this);
    document->GetElementById("pose-search")->AddEventListener("change",this);
    for(const auto* ids:{rotation_ids,offset_ids})for(unsigned i=0;i<3;++i) {
        document->GetElementById(ids[i])->AddEventListener("change",this);
        auto* value=document->GetElementById(Rml::String(ids[i])+"-value");
        value->AddEventListener("change",this);value->AddEventListener("blur",this);
    }
    pose_.revision=UINT64_MAX;pose_.session=UINT32_MAX;pose_.shown=UINT32_MAX;pose_.rows.clear();
    pose_.active=!(pose_studio_ && pose_studio_->wants_skeleton());pose_.linked=false;
}
void Ui::set_pose_studio(pose::Studio* studio) {
    if(pose_studio_ && pose_studio_!=studio)pose_studio_->stop();
    pose_studio_=studio;pose_.revision=UINT64_MAX;pose_.session=UINT32_MAX;
}
void Ui::open_pose_studio(bool open) {
    if(open==pose_visible_)return;
    pose_visible_=open;
    // A pose poseBOX sends goes on without the window.
    if(!open && pose_studio_ && !pose_studio_->linked())pose_studio_->stop();
    apply_settings();
}
void Ui::build_pose_rows() {
    auto* list=kept_element("pose-bones");
    pose_.rows.clear();
    const auto* skeleton=pose_studio_ && pose_studio_->active() ? pose_studio_->skeleton() : nullptr;
    if(!skeleton){list->SetInnerRML("");return;}
    const auto filter=lower(pose_.filter);
    std::array<std::vector<std::pair<unsigned,unsigned>>,pose::group_count> groups;
    for(unsigned j=0;j<skeleton->joints.size();++j) {
        if(!pose_studio_->listed(j))continue;
        const auto& name=skeleton->joints[j].name;
        if(!filter.empty() && lower(name+" "+pose::joint_label(name)).find(filter)==std::string::npos)continue;
        const auto group=pose::joint_group(name);
        unsigned depth=0;
        for(auto parent=skeleton->joints[j].parent;parent<skeleton->joints.size() && pose::joint_group(skeleton->joints[parent].name)==group;
            parent=skeleton->joints[parent].parent)++depth;
        groups[group].emplace_back(j,depth);
    }
    std::string rml;
    for(unsigned g=0;g<pose::group_count;++g) {
        if(groups[g].empty())continue;
        rml+=std::format("<div class=\"pose-group\">{}</div>",pose::group_names[g]);
        for(const auto& [j,depth]:groups[g])
            rml+=std::format("<div class=\"pose-bone\" data-joint=\"{}\"><span class=\"pose-bone-name\" style=\"padding-left: {}dp;\">{}</span>"
                             "<span class=\"pose-v x\"></span><span class=\"pose-v y\"></span><span class=\"pose-v z\"></span></div>",
                             j,6+depth*10,Rml::StringUtilities::EncodeRml(pose::joint_label(skeleton->joints[j].name)));
    }
    if(rml.empty())rml="<div class=\"pose-empty\">No matching bones</div>";
    list->SetInnerRML(rml);
    for(int i=0;i<list->GetNumChildren();++i) {
        auto* row=list->GetChild(i);const auto joint=row->GetAttribute<int>("data-joint",-1);
        if(joint>=0)pose_.rows.emplace_back(unsigned(joint),row);
    }
    pose_.revision=UINT64_MAX;
}
void Ui::show_pose_values(bool) {
    const bool active=pose_studio_ && pose_studio_->active();
    for(const auto& [joint,row]:pose_.rows) {
        const auto d=pose_studio_->degrees(joint);
        for(int i=0;i<3;++i)text(row->GetChild(i+1),std::format("{:.1f}",std::abs(d[i])<.05f ? 0.f : d[i]));
        row->SetClass("edited",pose_studio_->edited(joint));
        row->SetClass("selected",joint==pose_studio_->selected());
    }
    const auto joint=active ? pose_studio_->selected() : UINT32_MAX;
    const bool bone=active && joint<pose_studio_->joints(),own=!pose_studio_ || !pose_studio_->linked(); // poseBOX's pose is only shown
    text("pose-bone-name",bone ? pose::joint_label(pose_studio_->skeleton()->joints[joint].name) : std::string());
    const auto degrees=bone ? pose_studio_->degrees(joint) : pose::Vec3{};
    const auto offset=bone ? pose_studio_->offset(joint) : pose::Vec3{};
    pose_.syncing=true;
    for(unsigned i=0;i<3;++i) {
        auto* rotation=kept_element(rotation_ids[i]);auto* moved=kept_element(offset_ids[i]);
        if(pose_.jog<0)for(auto* slider:{rotation,moved})if(input(slider)->GetValue()!="0")input(slider)->SetValue("0");
        auto* rotation_value=kept_element(Rml::String(rotation_ids[i])+"-value");auto* offset_value=kept_element(Rml::String(offset_ids[i])+"-value");
        if(context_->GetFocusElement()!=rotation_value)input(rotation_value)->SetValue(degrees_text(degrees[i]));
        if(context_->GetFocusElement()!=offset_value)input(offset_value)->SetValue(metres_text(offset[i]));
        for(auto* e:{rotation,moved,rotation_value,offset_value})enable(e,bone && own);
    }
    pose_.syncing=false;pose_.shown=joint;
    enable(kept_element("pose-save"),active);
    for(const char* id:{"pose-load","pose-reset-all"})enable(kept_element(id),active && own);
    enable(kept_element("pose-reset-bone"),bone && own);
}
void Ui::update_pose_studio() {
    if(!document_ || !pose_studio_)return;
    if(pose_.jog>=0 && !(GetKeyState(VK_LBUTTON)&0x8000)) {
        // The slider was let go: it goes back to the middle, ready to move the value on from where it is now.
        pose_.jog=-1;pose_.syncing=true;
        for(const auto* ids:{rotation_ids,offset_ids})for(unsigned i=0;i<3;++i)input(kept_element(ids[i]))->SetValue("0");
        pose_.syncing=false;
    }
    auto& studio=*pose_studio_;
    const bool active=studio.active(),starting=studio.starting();
    const bool linked=studio.linked();
    if(active!=pose_.active || starting!=pose_.starting || linked!=pose_.linked) {
        if(linked!=pose_.linked)for(const char* id:{"menu-posebox-stop","posebox-live"})kept_element(id)->SetClass("gone",!linked);
        pose_.active=active;pose_.starting=starting;pose_.linked=linked;
        auto* start=kept_element("pose-start");
        text(start,active ? linked ? "Stop poseBOX link" : "Stop posing" : starting ? "Starting\xE2\x80\xA6" : "Start posing");
        start->SetClass("button-accent",!active);
        if(!active)pose_.session=UINT32_MAX;
    }
    if(pose_.reset_armed!=std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now()-pose_.reset_armed>=std::chrono::seconds(3)) {
        pose_.reset_armed={};auto* reset=kept_element("pose-reset-all");text(reset,"Reset pose");reset->SetClass("armed",false);
    }
    if(!pose_visible_)return;
    if(studio.session()!=pose_.session){pose_.session=studio.session();build_pose_rows();}
    if(studio.revision()==pose_.revision)return;
    if(linked) {
        // It changes with every frame poseBOX plays: a few times a second is enough to read.
        const auto now=std::chrono::steady_clock::now();
        if(now-pose_.linked_shown<std::chrono::milliseconds(200))return;
        pose_.linked_shown=now;
    }
    // A hand or foot handle chose a bone a search hides: the search ends.
    const auto selected=studio.selected();
    if(active && selected<studio.joints() && std::none_of(pose_.rows.begin(),pose_.rows.end(),[&](const auto& r){return r.first==selected;})) {
        pose_.filter.clear();input(kept_element("pose-search"))->SetValue("");
        build_pose_rows();
        for(const auto& [joint,row]:pose_.rows)if(joint==selected)row->ScrollIntoView(false);
    }
    pose_.revision=studio.revision();
    show_pose_values(true);
}
void Ui::pose_file(bool save) {
    using Microsoft::WRL::ComPtr;
    if(!pose_studio_ || !pose_studio_->active())return;
    ComPtr<IFileDialog> dialog;
    if(FAILED(save ? CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)) :
                     CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return;
    const COMDLG_FILTERSPEC types[]{{L"Pose files",L"*.xml"},{L"All files",L"*.*"}};
    dialog->SetFileTypes(2,types);dialog->SetDefaultExtension(L"xml");
    dialog->SetTitle(save ? L"Save pose" : L"Load pose");
    if(save)dialog->SetFileName(L"Pose.xml");
    DWORD options=0;dialog->GetOptions(&options);dialog->SetOptions(options|FOS_FORCEFILESYSTEM|(save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    if(FAILED(dialog->Show(window_)))return;
    ComPtr<IShellItem> item;PWSTR wide=nullptr;
    if(FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&wide)))return;
    const std::filesystem::path path(wide);CoTaskMemFree(wide);
    const bool done=save ? pose_studio_->save(path) : pose_studio_->load(path);
    if(!done)confirm_action(save ? "Pose not saved" : "Pose not loaded",
        save ? "The pose could not be written there. The file that was there is unchanged." :
               "That file is not a pose this avatar can take. The pose is unchanged.","OK",[]{});
}
bool Ui::pose_key(UINT message,WPARAM wparam) {
    // Ctrl+Z undoes a pose edit, Ctrl+Y or Ctrl+Shift+Z does it again, while posing and not typing in a field.
    if(message!=WM_KEYDOWN || (wparam!='Z' && wparam!='Y') || !(GetKeyState(VK_CONTROL)&0x8000) || (GetKeyState(VK_MENU)&0x8000))return false;
    if(!pose_studio_ || !pose_studio_->active() || !pose_visible_ || ime_.IsComposing() || focus_keys()==FocusKeys::typing)return false;
    if(wparam=='Y' || (GetKeyState(VK_SHIFT)&0x8000))pose_studio_->redo();else pose_studio_->undo();
    return true;
}
bool Ui::pose_studio_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();if(!element)return false;
    const auto& id=element->GetId();const auto& type=event.GetType();
    if(id=="menu-pose-studio" || id=="photo-pose") {
        kept_element("menu-me-popup")->SetClass("gone",true);
        if(!restore_window("pose-studio"))open_pose_studio(!pose_visible_);
        if(id=="photo-pose")show_photo_values();
        return true;
    }
    if(id=="menu-posebox-stop" || id=="posebox-stop") {
        kept_element("menu-me-popup")->SetClass("gone",true);
        if(pose_studio_ && pose_studio_->linked())pose_studio_->stop();
        return true;
    }
    if(id!="pose-studio" && !id.starts_with("pose-"))return false;
    if(id=="pose-studio"){if(type=="windowclose"){open_pose_studio(false);show_photo_values();}return true;}
    if(!pose_studio_)return true;
    auto& studio=*pose_studio_;
    if(id=="pose-start") {
        if(studio.wants_skeleton())studio.stop();else studio.start();
        return true;
    }
    if(id=="pose-local"){pose_.local=!pose_.local;element->SetClass("on",pose_.local);return true;}
    if(id=="pose-handles"){pose_.handles=!pose_.handles;element->SetClass("on",pose_.handles);return true;}
    if(id=="pose-search") {
        pose_.filter=input(element)->GetValue();build_pose_rows();show_pose_values(false);
        return true;
    }
    if(id=="pose-bones") {
        for(auto* hit=event.GetTargetElement();hit && hit!=element;hit=hit->GetParentNode()) {
            if(const auto joint=hit->GetAttribute<int>("data-joint",-1);joint>=0){studio.select(unsigned(joint));return true;}
        }
        return true;
    }
    const auto joint=studio.selected();
    for(const auto* ids:{rotation_ids,offset_ids})for(unsigned i=0;i<3;++i) {
        const bool rotation=ids==rotation_ids;const Rml::String slider=ids[i],value=slider+"-value";
        if(id!=slider && id!=value)continue;
        if(pose_.syncing || joint>=studio.joints())return true;
        if(id==value && type=="blur"){pose_.revision=UINT64_MAX;return true;}
        const auto parsed=parse(input(element)->GetValue(),rotation ? 360.f : 5.f);
        if(!parsed)return true;
        const auto now=rotation ? studio.degrees(joint) : studio.offset(joint);
        auto v=now;bool began=true;
        if(id==slider) {
            const int which=(rotation ? 0 : 3)+int(i);
            began=pose_.jog!=which || pose_.jog_joint!=joint;
            if(began){pose_.jog=which;pose_.jog_joint=joint;pose_.jog_base=now;}
            v[i]=pose_.jog_base[i]+*parsed;
            if(rotation)v[i]=std::remainder(v[i],360.f);
        } else v[i]=*parsed;
        if(v==now)return true;
        // A slider's drag is one undo step; so are edits of one box less than a second apart (the bone, turn or offset,
        // and axis make the key).
        if(id!=slider || began)studio.remember(id==slider ? 0 : 1+(std::uint64_t(joint)*2+(rotation ? 0 : 1))*3+i);
        if(rotation)studio.set_degrees(joint,v);else studio.set_offset(joint,v);
        // The control moved keeps its place; the rest show the new pose.
        pose_.revision=studio.revision();show_pose_values(false);
        return true;
    }
    if(id=="pose-save" || id=="pose-load"){pose_file(id=="pose-save");return true;}
    if(id=="pose-reset-bone"){studio.reset_joint(joint);return true;}
    if(id=="pose-reset-all") {
        // A second click within three seconds resets every bone.
        const auto now=std::chrono::steady_clock::now();
        if(now-pose_.reset_armed<std::chrono::seconds(3)){studio.reset_all();pose_.reset_armed={};text(element,"Reset pose");element->SetClass("armed",false);}
        else {pose_.reset_armed=now;text(element,"Reset all?");element->SetClass("armed",true);}
        return true;
    }
    return true;
}
}
