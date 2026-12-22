// The Now Playing card, under the top bar while the parcel's music plays: the song, the station, how long it has played
// and the music volume. A click on the song or the station copies it. Settings > Audio, or the music popup, hides it.
#include "ui.h"
#include "parcel_music.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/SystemInterface.h>
#include <chrono>
#include <format>

namespace prism {
namespace {
// "http://radio.example.com:8000/stream" as "radio.example.com".
std::string host_of(std::string_view url) {
    if(const auto scheme=url.find("://");scheme!=url.npos)url.remove_prefix(scheme+3);
    return std::string(url.substr(0,url.find_first_of("/:? ")));
}
}

void Ui::update_now_playing() {
    if(!document_)return;
    const bool shown=kept_element("now-playing-show")->HasAttribute("checked");
    const bool playing=now_playing_sample_ || (parcel_music_ && parcel_music_->playing());
    kept_element("now-playing-toggle")->SetClass("selected",shown);
    kept_element("now-playing")->SetClass("gone",!shown || !playing);
    if(!shown || !playing)return;
    std::string title,station,host;long long seconds=0;
    if(now_playing_sample_) {
        title="Example Artist - A Song Title Long Enough To Be Cut Short";station="Example Radio";
        seconds=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-*now_playing_sample_).count();
    } else {title=parcel_music_->title();station=parcel_music_->station();host=host_of(parcel_music_->url());seconds=parcel_music_->seconds();}
    // A stream that names no song shows its station there, and one that names neither its address.
    if(station.empty())station=host;
    if(title.empty())title=std::exchange(station,station==host ? std::string{} : host);
    const auto time=seconds>=3600 ? std::format("{}:{:02}:{:02}",seconds/3600,seconds/60%60,seconds%60) : std::format("{}:{:02}",seconds/60,seconds%60);
    // Only what changed: each write lays the card out again.
    const auto show=[&](const char* id,std::string& kept,const std::string& now) {
        auto* element=kept_element(id);
        if(kept==now && element->GetNumChildren())return;
        kept=now;text(id,now);element->SetClass("gone",now.empty());
    };
    show("now-playing-title",now_playing_title_,title);show("now-playing-station",now_playing_station_,station);
    show("now-playing-time",now_playing_time_,time);
}

bool Ui::now_playing_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();if(!current)return false;
    const auto& id=current->GetId();
    if(id!="now-playing-title" && id!="now-playing-station" && id!="now-playing-toggle")return false;
    if(event.GetType()!="click")return true;
    if(id=="now-playing-toggle") {
        // The setting's own change event saves it.
        auto* setting=kept_element("now-playing-show");
        if(setting->HasAttribute("checked"))setting->RemoveAttribute("checked");else setting->SetAttribute("checked","");
        update_now_playing();
    } else Rml::GetSystemInterface()->SetClipboardText(id=="now-playing-title" ? now_playing_title_ : now_playing_station_);
    return true;
}
}
