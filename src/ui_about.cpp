// Help > About Prism: the viewer's version and build, the computer, the graphics card and what the renderer is doing,
// and a button that copies all of it as plain text for a tester to paste into a report.
#include "ui.h"
#include "ui_elements.h"
#include "runtime_paths.h"
#include "version.h"
#include <RmlUi/Core.h>
#include <shellapi.h>
#include <algorithm>
#include <fstream>
#include <iterator>

namespace prism {
namespace {
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
}

void Ui::bind_about(Rml::ElementDocument* document) {
    for(const char* id:{"menu-help","menu-about","about-copy","about-logs","menu-licenses","licenses-list","menu-update","login-update"})document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"about","licenses"})document->GetElementById(id)->AddEventListener("windowclose",this);
}

namespace {
std::vector<AboutRow> about_rows(const std::string& region,void* window,const std::function<std::vector<AboutRow>()>& details) {
    std::vector<AboutRow> rows{{"Viewer","Version",version_text()},
        {"Viewer","Build",std::string(build_commit())+", "+build_date()},
        {"Viewer","Install",packaged() ? executable_directory().string() : "Development build"}};
    if(!region.empty())rows.push_back({"Viewer","Region",region});
    for(auto& row:machine_details(window))rows.push_back(std::move(row));
    if(details)for(auto& row:details())rows.push_back(std::move(row));
    return rows;
}
}

void Ui::render_about() {
    if(!document_ || !about_open_)return;
    std::string rml,section;
    for(const auto& row:about_rows(readable(region_name_),window_,about_details_)) {
        if(row.section!=section) {section=row.section;rml+="<div class=\"about-section\">"+encode(section)+"</div>";}
        rml+="<div class=\"about-row\"><span class=\"about-label\">"+encode(row.label)+"</span><span class=\"about-value\">"+encode(row.value)+"</span></div>";
    }
    kept_element("about-rows")->SetInnerRML(rml);
    text("about-copy","Copy");
}

void Ui::open_about() {
    about_open_=true;
    auto* window=static_cast<UiWindow*>(kept_element("about"));
    window->SetOpen(true);window->Activate();
    render_about();
}

namespace {
// The license files, by name, in name order.
std::vector<std::filesystem::path> license_files() {
    std::vector<std::filesystem::path> files;std::error_code error;
    for(std::filesystem::directory_iterator it(licenses_directory(),error),end;!error && it!=end;it.increment(error))
        if(it->is_regular_file(error) && it->path().extension()==L".txt")files.push_back(it->path());
    std::ranges::sort(files,[](const auto& a,const auto& b){return _wcsicmp(a.filename().c_str(),b.filename().c_str())<0;});
    return files;
}
}

void Ui::render_licenses() {
    if(!document_ || !licenses_open_)return;
    const auto files=license_files();
    if(files.empty()) {kept_element("licenses-list")->SetInnerRML("");text("licenses-text","No licenses were found beside the viewer.");return;}
    if(std::ranges::none_of(files,[&](const auto& f){return f.filename().string()==licenses_shown_;}))licenses_shown_=files.front().filename().string();
    std::string rml;
    for(const auto& file:files) {
        const auto name=file.filename().string();auto label=file.stem().string();std::ranges::replace(label,'-',' ');
        rml+="<button class=\"flat"+std::string(name==licenses_shown_ ? " selected" : "")+"\" data-file=\""+encode(name)+"\">"+encode(label)+"</button>";
    }
    kept_element("licenses-list")->SetInnerRML(rml);
    std::ifstream in(licenses_directory()/licenses_shown_,std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
    std::erase(body,'\r');
    // RmlUi folds an empty line away even in pre-wrap text: each holds a no-break space.
    for(std::size_t at=0;(at=body.find("\n\n",at))!=std::string::npos;)body.insert(at+1,"\xC2\xA0");
    auto* shown=kept_element("licenses-text");shown->SetInnerRML(encode(body));shown->SetScrollTop(0);
}

void Ui::open_licenses() {
    licenses_open_=true;
    auto* window=static_cast<UiWindow*>(kept_element("licenses"));
    window->SetOpen(true);window->Activate();
    render_licenses();
}

void Ui::render_release_check() {
    if(!document_)return;
    const bool newer=!update_version_.empty();
    text("menu-update-label",newer ? "Get Prism "+update_version_ : std::string("Check for updates"));
    text("menu-update-state",newer || update_state_==UpdateState::idle ? "" : update_state_==UpdateState::checking ? "Checking" :
        update_state_==UpdateState::current ? "Up to date" : "Couldn't check");
    text("login-update",newer ? "Get Prism "+update_version_ : std::string());
    kept_element("login-update")->SetClass("gone",!newer);
}

void Ui::update_release_check() {
    const auto now=std::chrono::steady_clock::now();
    if(session_ && login_page_shown_ && now>=update_next_check_) {release_check_.request();update_next_check_=now+std::chrono::hours(1);}
    if(auto result=release_check_.take()) {
        if(result->ok)update_version_=std::move(result->newer);
        // Only a check asked for in the menu says how it went.
        if(update_state_==UpdateState::checking)update_state_=result->ok ? UpdateState::current : UpdateState::failed;
        render_release_check();
    }
}

bool Ui::about_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();const auto type=event.GetType();
    if(id=="menu-update" || id=="login-update") {
        if(type!="click")return true;
        if(!update_version_.empty()) {
            kept_element("menu-help-popup")->SetClass("gone",true);sync_top_menus();
            ShellExecuteW(window_,L"open",release_page,nullptr,nullptr,SW_SHOWNORMAL);
        } else {update_state_=UpdateState::checking;release_check_.request();render_release_check();} // the menu stays open to show the answer
        return true;
    }
    if(id=="menu-licenses") {if(type=="click"){kept_element("menu-help-popup")->SetClass("gone",true);sync_top_menus();open_licenses();}return true;}
    if(id=="licenses") {
        // The text can be long, and every window's contents are laid out with the HUD: it goes when the window closes.
        if(type=="windowclose") {licenses_open_=false;kept_element("licenses-list")->SetInnerRML("");kept_element("licenses-text")->SetInnerRML("");}
        return type=="windowclose";
    }
    if(id=="licenses-list" && type=="click") {
        for(auto* e=event.GetTargetElement();e && e!=event.GetCurrentElement();e=e->GetParentNode())
            if(e->HasAttribute("data-file")) {licenses_shown_=e->GetAttribute<Rml::String>("data-file","");render_licenses();break;}
        return true;
    }
    if(id=="menu-about") {if(type=="click"){kept_element("menu-help-popup")->SetClass("gone",true);sync_top_menus();open_about();}return true;}
    if(id=="about") {if(type=="windowclose")about_open_=false;return type=="windowclose";}
    if(id=="about-logs" && type=="click") {ShellExecuteW(window_,L"open",log_directory().c_str(),nullptr,nullptr,SW_SHOWNORMAL);return true;}
    if(id=="about-copy" && type=="click") {
        std::string copied="Prism "+std::string(version_text()),section;
        for(const auto& row:about_rows(readable(region_name_),window_,about_details_)) {
            if(row.section!=section) {section=row.section;copied+="\n\n"+section;}
            copied+="\n"+row.label+": "+row.value;
        }
        Rml::GetSystemInterface()->SetClipboardText(copied+"\n");
        text("about-copy","Copied");
        return true;
    }
    return false;
}
}
