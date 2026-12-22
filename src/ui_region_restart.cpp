#include "ui.h"
#include "ui_elements.h"
#include "ui_sound.h"
#include <RmlUi/Core.h>
#include <algorithm>
// The region restart warning: the simulator announces that the region restarts in so many minutes or seconds, and repeats it
// as the time runs down. The window counts down to the restart, sounds the alert each time it is told, and goes when the
// restart is cancelled, the avatar leaves the region, or a minute after the time is up.
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
// The reference viewer's "UISndRestart" setting.
constexpr auto linger=std::chrono::seconds(60);
std::string clock_text(std::int64_t seconds) {
    seconds=std::max<std::int64_t>(0,seconds);
    const auto minutes=seconds/60,rest=seconds%60;
    return std::to_string(minutes)+(rest<10 ? ":0" : ":")+std::to_string(rest);
}
}

void Ui::bind_region_restart(Rml::ElementDocument* document) {
    document->GetElementById("region-restart")->AddEventListener("windowclose",this);
    if(restart_active_)update_region_restart();
}

void Ui::show_region_restart(const std::string& region,int seconds) {
    if(!document_)return;
    restart_active_=true;restart_end_=Clock::now()+std::chrono::seconds(std::clamp(seconds,0,86400));
    restart_region_=region_name_;restart_name_=region.empty() ? region_name_ : region;
    auto* window=static_cast<UiWindow*>(kept_element("region-restart"));
    const std::string name=restart_name_.empty() ? std::string("The region you are in") : "The region you are in now ("+(place_hidden() ? std::string("hidden") : restart_name_)+")";
    text("region-restart-message",name+" is about to restart.\n\nIf you stay in this region you will be logged out.");
    if(!window->IsOpen())window->SetOpen(true);
    update_region_restart();
    if(asset_sound_)if(const auto id=session::parse_uuid(region_restart_sound))asset_sound_(*id);
}

void Ui::update_region_restart() {
    if(!restart_active_ || !document_)return;
    const auto now=Clock::now();
    // Another region: the warning was for the one left behind.
    if(restart_region_!=region_name_ && !region_name_.empty()){close_region_restart();return;}
    if(now>restart_end_+linger){close_region_restart();return;}
    const auto left=std::chrono::duration_cast<std::chrono::seconds>(restart_end_-now+std::chrono::milliseconds(999)).count();
    const auto shown=left>0 ? clock_text(left) : std::string("Restarting...");
    if(kept_element("region-restart-time")->GetInnerRML()!=shown)text("region-restart-time",shown);
    kept_element("region-restart")->SetClass("urgent",left<=30);
}

void Ui::close_region_restart() {
    restart_active_=false;
    if(!document_)return;
    auto* window=static_cast<UiWindow*>(kept_element("region-restart"));
    if(window && window->IsOpen())window->SetOpen(false,false);
}

bool Ui::region_restart_event(Rml::Event& event) {
    if(event.GetCurrentElement()->GetId()!="region-restart")return false;
    if(event.GetType()=="windowclose")restart_active_=false;
    return true;
}

}
