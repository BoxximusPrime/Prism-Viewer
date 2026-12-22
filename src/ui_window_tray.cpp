// The minimized windows' buttons, along the top of the screen under the top bar: one for each, oldest first. Clicking one
// brings its window back. UiWindow (ui_elements.h) does the minimizing; this only shows what it says.
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <algorithm>
namespace prism {
bool Ui::restore_window(const std::string& id) {
    auto* window=document_ ? dynamic_cast<UiWindow*>(kept_element(id)) : nullptr;
    if(!window || !window->IsMinimized())return false;
    window->SetOpen(true);
    return true;
}

void Ui::update_window_tray() {
    if(!document_ || window_tray_serial_==UiWindow::MinimizeSerial())return;
    window_tray_serial_=UiWindow::MinimizeSerial();
    Rml::ElementList found;document_->GetElementsByTagName(found,"prism-window");
    std::vector<UiWindow*> windows;
    for(auto* element:found)if(auto* window=dynamic_cast<UiWindow*>(element);window && window->IsMinimized())windows.push_back(window);
    std::ranges::sort(windows,{},&UiWindow::MinimizeOrder);
    auto* tray=kept_element("window-tray");
    tray->SetInnerRML("");
    for(auto* window:windows) {
        const auto title=window->GetAttribute<Rml::String>("title",""),icon=window->GetAttribute<Rml::String>("icon","");
        auto button=document_->CreateElement("button");
        button->SetClass("window-tray-button",true);button->SetId("window-tray-"+window->GetId());
        button->SetAttribute("data-window",window->GetId());button->SetAttribute("title",title);
        if(!icon.empty()){auto image=document_->CreateElement("img");image->SetAttribute("src",icon);button->AppendChild(std::move(image));}
        auto label=document_->CreateElement("span");label->AppendChild(document_->CreateTextNode(title));button->AppendChild(std::move(label));
        tray->AppendChild(std::move(button))->AddEventListener("click",this);
    }
}

bool Ui::window_tray_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();
    if(!current || !current->IsClassSet("window-tray-button"))return false;
    if(event.GetType()=="click")restore_window(current->GetAttribute<Rml::String>("data-window",""));
    return true;
}
}
