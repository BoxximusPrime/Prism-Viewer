#include "spell_check.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <spellcheck.h>
#include <wrl/client.h>
#include <algorithm>
#include <mutex>
#include <atomic>
#include <set>

namespace prism {
namespace {
using Microsoft::WRL::ComPtr;
std::atomic<unsigned> dictionary_generation=1; // moves on when a word is added or ignored, so every field checks again
std::wstring wide(std::string_view text)
{
    if(text.empty())return {};
    std::wstring out(MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),nullptr,0),L'\0');
    MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),out.data(),int(out.size()));
    return out;
}
std::string narrow(std::wstring_view text)
{
    if(text.empty())return {};
    std::string out(WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr),'\0');
    WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),out.data(),int(out.size()),nullptr,nullptr);
    return out;
}
// Words added or ignored this run: kept here too, since each thread has its own checker (the interface is drawn on the
// render thread, menus answered on the window's) and a checker's Ignore lasts only for itself.
std::mutex dictionary_mutex;
std::set<std::wstring> ignored_words;
bool ignored(const std::wstring& word) {std::lock_guard lock(dictionary_mutex);return ignored_words.contains(word);}
// The checker for the Windows display language (US English when Windows has none for it), made on first use on each
// thread: a COM object made on one thread refuses calls from another.
ISpellChecker* checker()
{
    thread_local ComPtr<ISpellChecker> made;thread_local bool tried=false;
    if(tried)return made.Get();
    tried=true;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED); // already initialised either way is fine
    ComPtr<ISpellCheckerFactory> factory;
    const HRESULT created=CoCreateInstance(__uuidof(SpellCheckerFactory),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};GetUserDefaultLocaleName(locale,LOCALE_NAME_MAX_LENGTH);
    if(FAILED(created))return nullptr;
    for(const wchar_t* language:{static_cast<const wchar_t*>(locale),L"en-US"}) {
        BOOL supported=FALSE;
        if(*language && SUCCEEDED(factory->IsSupported(language,&supported)) && supported && SUCCEEDED(factory->CreateSpellChecker(language,&made)))break;
    }
    return made.Get();
}
}


std::vector<Misspelling> misspellings(std::string_view text)
{
    std::vector<Misspelling> found;
    auto* spell=checker();if(!spell || text.empty())return found;
    const auto words=wide(text);
    ComPtr<IEnumSpellingError> errors;
    const HRESULT checked=spell->Check(words.c_str(),&errors);
    if(FAILED(checked) || !errors)return found;
    for(ComPtr<ISpellingError> error;errors->Next(&error)==S_OK;error.Reset()) {
        ULONG start=0,length=0;CORRECTIVE_ACTION action=CORRECTIVE_ACTION_NONE;
        error->get_StartIndex(&start);error->get_Length(&length);error->get_CorrectiveAction(&action);
        // A repeated word ("the the") is not a misspelling to underline.
        if(action==CORRECTIVE_ACTION_DELETE || action==CORRECTIVE_ACTION_NONE || start+length>words.size())continue;
        if(ignored(words.substr(start,length)))continue;
        const auto begin=narrow(std::wstring_view(words).substr(0,start)).size();
        found.push_back({begin,begin+narrow(std::wstring_view(words).substr(start,length)).size()});
    }
    return found;
}

std::vector<std::string> spelling_suggestions(std::string_view word,std::size_t most)
{
    std::vector<std::string> out;
    auto* spell=checker();if(!spell || word.empty())return out;
    ComPtr<IEnumString> suggestions;
    if(FAILED(spell->Suggest(wide(word).c_str(),&suggestions)) || !suggestions)return out;
    for(LPOLESTR next=nullptr;out.size()<most && suggestions->Next(1,&next,nullptr)==S_OK;) {out.push_back(narrow(next));CoTaskMemFree(next);}
    return out;
}

void spelling_add(std::string_view word)
{
    if(word.empty())return;
    if(auto* spell=checker())spell->Add(wide(word).c_str());
    {std::lock_guard lock(dictionary_mutex);ignored_words.insert(wide(word));}
    ++dictionary_generation;
}
void spelling_ignore(std::string_view word)
{
    if(word.empty())return;
    {std::lock_guard lock(dictionary_mutex);ignored_words.insert(wide(word));}
    ++dictionary_generation;
}

std::optional<UiSpellcheck::Hit> UiSpellcheck::HitTest(Rml::Vector2f point) const
{
    const auto at=point-origin_;
    const float line=Target() ? Target()->GetLineHeight() : 0.f;
    for(const auto& mark:marks_)
        if(at.x>=mark.position.x && at.x<mark.position.x+mark.size.x && at.y>=mark.position.y-line && at.y<mark.position.y+mark.size.y)return mark.hit;
    return std::nullopt;
}

void UiSpellcheck::OnRender()
{
    auto* input=text_field(Target());
    if(!input){marks_.clear();return;}
    const auto value=input->GetValue();
    if(!checked_ || *checked_!=value || generation_!=dictionary_generation){found_=misspellings(value);checked_=value;generation_=dictionary_generation;key_.clear();}
    // The text the field draws, a piece per line and per side of the selection; each piece is found in the value in turn.
    Rml::ElementText* font=nullptr;
    struct Piece {const Rml::ElementText* element;const std::string* text;Rml::Vector2f position;};
    std::vector<Piece> pieces;
    for(int i=0;i<input->GetNumChildren(true);++i)
        if(auto* text=dynamic_cast<Rml::ElementText*>(input->GetChild(i))) {
            if(!font)font=text;
            for(const auto& line:text->GetLines())if(!line.text.empty())pieces.push_back({text,&line.text,line.position});
        }
    if(!font || found_.empty() || value.empty()){marks_.clear();return;}
    std::ranges::sort(pieces,[](const Piece& a,const Piece& b){return a.position.y!=b.position.y ? a.position.y<b.position.y : a.position.x<b.position.x;});
    // The word being typed (the caret just after it) is not marked until it is left.
    std::size_t caret=std::string::npos;
    if(GetContext() && GetContext()->GetFocusElement()==input) {
        int start=0,end=0;text_field_selection(input,&start,&end);
        if(start==end)caret=std::size_t(Rml::StringUtilities::ConvertCharacterOffsetToByteOffset(value,start));
    }
    // The text is drawn moved by the field's scroll; the waves are kept to the field's content box. They are not clipped as
    // its text is: that clip is the content box, which the waves (under the baseline) fall just outside of.
    origin_=font->GetAbsoluteOffset(Rml::BoxArea::Border);
    const float left=input->GetAbsoluteOffset(Rml::BoxArea::Content).x-origin_.x,right=left+input->GetBox().GetSize(Rml::BoxArea::Content).x;
    std::string key=value;key+='';key+=std::to_string(caret);key+='';key+=std::to_string(int(left));
    for(const auto& piece:pieces){key+='';key+=*piece.text;key+=std::to_string(piece.position.x);key+=',';key+=std::to_string(piece.position.y);}
    if(key!=key_) {
        key_=std::move(key);marks_.clear();
        const float dp=Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        std::size_t cursor=0;
        for(const auto& piece:pieces) {
            const auto at=value.find(*piece.text,cursor);if(at==std::string::npos)continue;
            const auto end=at+piece.text->size();cursor=end;
            for(const auto& miss:found_) {
                if(miss.end==caret || miss.end<=at || miss.begin>=end)continue;
                const auto from=std::max(miss.begin,at)-at,to=std::min(miss.end,end)-at;
                const float x0=piece.position.x+float(Rml::ElementUtilities::GetStringWidth(const_cast<Rml::ElementText*>(piece.element),piece.text->substr(0,from)));
                const float x1=piece.position.x+float(Rml::ElementUtilities::GetStringWidth(const_cast<Rml::ElementText*>(piece.element),piece.text->substr(0,to)));
                const float a=std::max(x0,left),b=std::min(x1,right);
                if(b>a)marks_.push_back({{a,piece.position.y+1.f*dp},{b-a,3.f*dp},{value.substr(miss.begin,miss.end-miss.begin),miss.begin,miss.end}});
            }
        }
        auto mesh=geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const auto color=Rml::Colourb(235,80,80,255).ToPremultiplied();
        const float step=std::max(1.f,std::round(1.5f*dp));
        for(const auto& mark:marks_)
            for(float x=0;x<mark.size.x;x+=step) {
                const int phase=int(x/step+.5f)%4;const float y=(phase==0 ? 2.f : phase==2 ? 0.f : 1.f)*dp;
                Rml::MeshUtilities::GenerateQuad(mesh,mark.position+Rml::Vector2f(x,y),{std::min(step,mark.size.x-x),std::max(1.f,std::round(1.f*dp))},color);
            }
        geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));
    }
    if(!marks_.empty())geometry_.Render(origin_);
}
}
