// Link previews in direct messages: a thumbnail below a message for each of its first three web links that has one,
// opening the link when clicked. link_previews.h says what is fetched, from whom, and why.
#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cstdio>

namespace prism {
namespace {
using namespace std::chrono_literals;
constexpr std::size_t links_per_message=3;
constexpr const char* strangers_key="chat.link_previews_strangers";
// The largest a thumbnail is drawn, in dp; a small picture is not drawn past twice its size.
// card_gap and row_margin are what a card and the row add around a picture (direct-message.rcss).
constexpr float box_width=256.f,box_height=192.f,card_gap=6.f,row_margin=4.f;
std::string image_name(const std::string& link)
{
    std::uint64_t hash=1469598103934665603ull;
    for (const unsigned char c:link) {hash^=c;hash*=1099511628211ull;}
    char name[48];std::snprintf(name,sizeof(name),"link-preview-%016llx.png",static_cast<unsigned long long>(hash));
    return name;
}
Rml::String dp(float value) {char text[32];std::snprintf(text,sizeof(text),"%.1fdp",value);return text;}
}

Rml::ElementPtr Ui::link_preview_row(const session::Uuid& peer,bool outgoing,Rml::Element& bubble)
{
    // One's own links and a friend's, from any site; a stranger's as Settings says (link_previews.h says why).
    const bool stranger=!outgoing && !is_friend(peer);
    if (stranger && link_previews_strangers_!="trusted" && link_previews_strangers_!="all") return {};
    const bool trusted_only=stranger && link_previews_strangers_!="all";
    Rml::ElementList links;bubble.GetElementsByClassName(links,"slurl-link");
    std::vector<std::pair<std::string,link_preview::Source>> found;
    for (auto* link:links) {
        const auto href=link->GetAttribute<Rml::String>("href","");
        if (!strings::web_url(href)) continue;
        auto source=link_preview::source(href);
        if (!source || (trusted_only && !source->trusted) ||
            std::any_of(found.begin(),found.end(),[&](const auto& entry){return entry.second.fetch==source->fetch;})) continue;
        found.emplace_back(href,std::move(*source));
        if (found.size()==links_per_message) break;
    }
    if (found.empty()) return {};
    if (!link_previews_) link_previews_=std::make_unique<link_preview::Previews>();
    auto row=document_->CreateElement("div");
    row->SetClass("dm-previews",true);row->SetClass(outgoing?"outgoing":"incoming",true);row->SetClass("gone",true);
    for (auto& [link,source]:found) link_preview_waits_.push_back({row->GetObserverPtr(),peer,std::move(link),std::move(source)});
    return row;
}

void Ui::update_link_previews()
{
    const auto* toggle=kept_element("link-previews");
    const bool shown=!toggle || toggle->HasAttribute("checked");
    if (shown!=link_previews_shown_) {
        link_previews_shown_=shown;
        if (auto* host=kept_element("dm-live-windows")) host->SetClass("dm-no-previews",!shown);
    }
    if (!shown || link_preview_waits_.empty() || !link_previews_ || !document_) return;
    const auto now=std::chrono::steady_clock::now();
    if (now<link_preview_check_) return;
    link_preview_check_=now+100ms;
    const float ratio=context_->GetDensityIndependentPixelRatio();
    // Oldest first, so the newest are asked for last and fetched first.
    for (std::size_t i=0;i<link_preview_waits_.size();) {
        auto& wait=link_preview_waits_[i];
        auto* row=wait.row.get();
        const auto found=direct_messages_.find(wait.peer);
        if (!row || !row->GetParentNode() || found==direct_messages_.end()) {link_preview_waits_.erase(link_preview_waits_.begin()+std::ptrdiff_t(i));continue;}
        auto& conversation=found->second;
        // Only rows in the layout of an open window ask: opening a long history does not load every link it ever had.
        if (!conversation.window || !conversation.window->IsOpen() || row->IsClassSet("dm-folded")) {++i;continue;}
        const auto preview=link_previews_->get(wait.link,wait.source);
        if (preview.state==link_preview::Previews::State::loading) {++i;continue;}
        if (preview.state==link_preview::Previews::State::ready && preview.image) {
            const auto name=image_name(wait.link);
            if (link_preview_images_.insert(name).second) renderer_.set_avatar_image(name,preview.image);
            const float aspect=float(preview.image->width)/float(preview.image->height);
            float width=std::min(box_width,box_height*aspect);
            width=std::min(width,2.f*float(preview.image->width));
            const float height=width/aspect;
            auto card=document_->CreateElement("a");
            card->SetClass("slurl-link",true);card->SetClass("dm-preview",true);card->SetAttribute("href",wait.link);
            // Sized here, not by its picture: a flex item shrinks to nothing around a replaced element.
            card->SetProperty("width",dp(width));card->SetProperty("height",dp(height));
            auto picture=document_->CreateElement("img");
            picture->SetAttribute("src",name);picture->SetProperty("width",dp(width));picture->SetProperty("height",dp(height));
            card->AppendChild(std::move(picture));
            if (preview.kind==link_preview::Kind::video) {
                auto play=document_->CreateElement("span");play->SetClass("dm-preview-play",true);
                play->AppendChild(document_->CreateElement("span"));card->AppendChild(std::move(play));
            }
            // A card placed above the view would push what is being read down: the view moves with it.
            remember_direct_scroll(conversation);
            auto* history=row->GetParentNode();
            auto* message=row->GetPreviousSibling();
            if (!conversation.scroll_at_bottom && message && message->GetAbsoluteOffset(Rml::BoxArea::Border).y<history->GetAbsoluteOffset(Rml::BoxArea::Border).y)
                conversation.scroll+=(height+card_gap+(row->IsClassSet("gone")?row_margin:0.f))*ratio;
            auto* added=row->AppendChild(std::move(card));
            added->AddEventListener("click",this);added->AddEventListener("keydown",this);
            row->SetClass("gone",false);
            conversation.scroll_pending=true;
        }
        link_preview_waits_.erase(link_preview_waits_.begin()+std::ptrdiff_t(i));
    }
    for (const auto& link:link_previews_->frame()) {
        const auto name=image_name(link);
        if (link_preview_images_.erase(name)) {Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    }
}

// Settings > General > Link previews > From non-friends.
void Ui::bind_link_previews(Rml::ElementDocument* document)
{
    auto* strangers=dynamic_cast<Rml::ElementFormControlSelect*>(document->GetElementById("link-previews-strangers"));
    if (!strangers) return;
    strangers->AddEventListener("change",this);
    link_previews_strangers_=UserPrefs::Get(strangers_key,std::string("none"));
    if (link_previews_strangers_!="trusted" && link_previews_strangers_!="all") link_previews_strangers_="none";
    link_previews_syncing_=true;strangers->SetValue(link_previews_strangers_);link_previews_syncing_=false;
}
bool Ui::link_preview_event(Rml::Event& event)
{
    auto* element=event.GetCurrentElement();
    if (!element || element->GetId()!="link-previews-strangers" || event.GetType()!="change") return false;
    if (link_previews_syncing_) return true;
    const auto value=static_cast<Rml::ElementFormControlSelect*>(element)->GetValue();
    if (value=="none" || value=="trusted" || value=="all") {link_previews_strangers_=value;UserPrefs::Save(strangers_key,link_previews_strangers_);}
    return true;
}

// Dev (agent control's dev_run "link_preview_sample"): a conversation with someone who is not a friend. One's own links
// preview; each run adds a message from them with a trusted link and another, previewed as From non-friends says now.
void Ui::test_link_previews()
{
    const auto peer=*session::parse_uuid("5b0e7c1a-2d4f-4e6a-9b3c-8f1d2e3a4b5c");
    auto& conversation=direct_messages_[peer];
    if (conversation.messages.empty()) {
        conversation.name="Link preview sample";
        for (const auto& [outgoing,message]:std::initializer_list<std::pair<bool,const char*>>{
            {true,"My page: https://github.com/curl/curl"},
            {true,"A picture: https://upload.wikimedia.org/wikipedia/commons/thumb/3/3f/Fronalpstock_big.jpg/960px-Fronalpstock_big.jpg"},
            {true,"This computer (no preview): https://127.0.0.1/a.png and http://localhost:8080/a.png"},
            {true,"A video: https://www.youtube.com/watch?v=jNQXAC9IVRw"}})
            conversation.messages.emplace_back(outgoing,message);
    }
    conversation.messages.emplace_back(false,"From someone who isn't a friend (From non-friends: "+link_previews_strangers_+
        "): https://www.youtube.com/watch?v=jNQXAC9IVRw https://github.com/curl/curl");
    open_direct_message(peer,conversation.name);
    render_direct_messages();
}

void Ui::clear_link_previews()
{
    link_preview_waits_.clear();
    for (const auto& name:link_preview_images_) {Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    link_preview_images_.clear();
}
}
