// Test scenes (test_scenes.h, doc/test-scenes.md), for looking at one rendering feature at a time and tuning Settings
// against it. With Settings > Interface > Overlays > Show Dev menu, the login screen lists them along its top right,
// and the Dev menu's Test scenes window lists each with its views: a view of the open scene moves the camera there,
// another scene opens at that view, and Back to login leaves for the login screen.
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>

namespace prism {
namespace {
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
}

void Ui::bind_test_scenes(Rml::ElementDocument* document) {
    document->GetElementById("menu-dev-test-scenes")->AddEventListener("click",this);
    document->GetElementById("test-scenes")->AddEventListener("windowclose",this);
    document->GetElementById("ts-leave")->AddEventListener("click",this);
}

void Ui::set_test_scenes(std::vector<test_scenes::Scene> scenes,std::string open,OpenTestScene on_open,std::function<void()> on_leave) {
    test_scenes_.on_open=std::move(on_open);test_scenes_.on_leave=std::move(on_leave);
    set_test_scenes(std::move(scenes),std::move(open));
}

void Ui::set_test_scenes(std::vector<test_scenes::Scene> scenes,std::string open) {
    // A scene opens under its own sky: the time of day follows it (World > Region environment), without saving that.
    if(!open.empty() && open!=test_scenes_.open) {set_time_of_day(std::nullopt,false);set_day_position(std::nullopt);}
    test_scenes_.scenes=std::move(scenes);test_scenes_.open=std::move(open);
    render_test_scenes();apply_settings();
}

void Ui::render_test_scenes() {
    if(!document_)return;
    const auto& t=test_scenes_;
    std::string strip,list;
    for(std::size_t i=0;i<t.scenes.size();++i) {
        const auto& scene=t.scenes[i];const auto index=std::to_string(i);
        strip+="<button class=\"flat ts-open\" data-scene=\""+index+"\">"+encode(scene.title)+"</button>";
        list+="<div class=\"ts-scene"+std::string(scene.name==t.open ? " open" : "")+"\"><button class=\"flat ts-title ts-open\" data-scene=\""+index+"\">"+
              encode(scene.title)+"</button><div class=\"ts-views\">";
        for(std::size_t v=0;v<scene.views.size();++v)
            list+="<button class=\"flat ts-view ts-open\" data-scene=\""+index+"\" data-view=\""+std::to_string(v)+"\">"+encode(scene.views[v].label)+"</button>";
        list+="</div></div>";
    }
    const std::pair<const char*,const std::string*> targets[]{{"login-scenes-list",&strip},{"ts-list",&list}};
    for(const auto& [id,rml]:targets) {
        auto* element=kept_element(id);element->SetInnerRML(*rml);
        Rml::ElementList buttons;element->GetElementsByClassName(buttons,"ts-open");
        for(auto* button:buttons)button->AddEventListener("click",this);
    }
    kept_element("ts-leave")->SetClass("gone",t.open.empty());
}

bool Ui::test_scenes_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();
    if(!current)return false;
    const auto& id=current->GetId();
    if(id=="menu-dev-test-scenes") {
        kept_element("menu-dev-popup")->SetClass("gone",true);sync_top_menus();
        auto* window=static_cast<UiWindow*>(kept_element("test-scenes"));
        test_scenes_.window_open=!window->IsShown();window->SetOpen(test_scenes_.window_open);
        if(test_scenes_.window_open) {render_test_scenes();window->Activate();}
        return true;
    }
    if(id=="test-scenes" && event.GetType()=="windowclose") {test_scenes_.window_open=false;return true;}
    if(id=="ts-leave") {if(test_scenes_.on_leave)test_scenes_.on_leave();return true;}
    if(!current->IsClassSet("ts-open"))return false;
    const int scene=current->GetAttribute<int>("data-scene",-1),view=current->GetAttribute<int>("data-view",-1);
    if(scene<0 || std::size_t(scene)>=test_scenes_.scenes.size() || !test_scenes_.on_open)return true;
    const auto& chosen=test_scenes_.scenes[std::size_t(scene)];
    const auto view_name=view>=0 && std::size_t(view)<chosen.views.size() ? chosen.views[std::size_t(view)].name : std::string();
    // Opening another scene renders this list again, which would take the clicked button away under its own event.
    test_scenes_.pending={chosen.name,view_name};
    return true;
}

void Ui::update_test_scenes() {
    if(!test_scenes_.pending || !test_scenes_.on_open)return;
    const auto [scene,view]=*std::exchange(test_scenes_.pending,std::nullopt);
    test_scenes_.on_open(scene,view);
}
}
