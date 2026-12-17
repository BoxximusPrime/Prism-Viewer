#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include "script_definitions.h"
#include "session.h"
#include "session_http.h"
#include "session_xml.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

namespace prism {
namespace {
constexpr std::size_t max_reply=16*1024*1024;

std::string uuid_text(const session::Uuid& id) {
    char text[37];
    std::snprintf(text,sizeof text,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        id[0],id[1],id[2],id[3],id[4],id[5],id[6],id[7],id[8],id[9],id[10],id[11],id[12],id[13],id[14],id[15]);
    return text;
}
std::filesystem::path cache_root() {
    static const std::filesystem::path root=[] {
        PWSTR path=nullptr;
        if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&path)))return std::filesystem::path{};
        std::filesystem::path result=std::filesystem::path(path)/L"Prism"/L"cache";
        CoTaskMemFree(path);return result;
    }();
    return root;
}
std::filesystem::path cache_directory(const session::Uuid& id) {
    const auto root=cache_root();
    return root.empty() ? root : root/("syntax_"+uuid_text(id));
}
std::string_view text(const std::vector<std::uint8_t>& body) {return {reinterpret_cast<const char*>(body.data()),body.size()};}
std::size_t skip_space(std::string_view xml,std::size_t at) {
    while(at<xml.size() && (xml[at]==' ' || xml[at]=='\t' || xml[at]=='\r' || xml[at]=='\n'))++at;
    return at;
}
// Just past the element that starts at `at` (its '<'), or npos.
std::size_t element_end(std::string_view xml,std::size_t at) {
    int depth=0;
    while(at<xml.size()) {
        if(xml[at]!='<'){at=xml.find('<',at);if(at==std::string_view::npos)return at;continue;}
        const auto close=xml.find('>',at);
        if(close==std::string_view::npos)return close;
        const auto tag=xml.substr(at+1,close-at-1);
        if(tag.starts_with('/'))--depth;
        else if(!tag.ends_with('/') && !tag.starts_with('?') && !tag.starts_with('!'))++depth;
        at=close+1;
        if(depth<=0)return at;
    }
    return std::string_view::npos;
}
// "<x ...>text</x>" gives text; "<x/>" nothing.
std::string_view inner(std::string_view element) {
    const auto open=element.find('>');
    if(open==std::string_view::npos || open==0 || element[open-1]=='/')return {};
    const auto close=element.rfind("</");
    if(close==std::string_view::npos || close<open)return {};
    return element.substr(open+1,close-open-1);
}
std::string unescape(std::string_view text) {
    std::string out;out.reserve(text.size());
    for(std::size_t i=0;i<text.size();) {
        if(text[i]!='&'){out+=text[i++];continue;}
        const auto end=text.find(';',i);
        if(end==std::string_view::npos || end-i>10){out+=text[i++];continue;}
        const auto entity=text.substr(i+1,end-i-1);
        unsigned long code=0;bool numeric=false;
        if(entity=="lt")out+='<';else if(entity=="gt")out+='>';else if(entity=="amp")out+='&';
        else if(entity=="quot")out+='"';else if(entity=="apos")out+='\'';
        else if(entity.starts_with('#')) {
            numeric=true;
            const std::string digits(entity.substr(entity.size()>1 && (entity[1]=='x' || entity[1]=='X') ? 2 : 1));
            code=std::strtoul(digits.c_str(),nullptr,entity.size()>1 && (entity[1]=='x' || entity[1]=='X') ? 16 : 10);
        } else {out+=text[i++];continue;}
        if(numeric) { // UTF-8
            if(code<0x80)out+=char(code);
            else if(code<0x800){out+=char(0xC0|code>>6);out+=char(0x80|(code&0x3F));}
            else if(code<0x10000){out+=char(0xE0|code>>12);out+=char(0x80|(code>>6&0x3F));out+=char(0x80|(code&0x3F));}
            else if(code<0x110000){out+=char(0xF0|code>>18);out+=char(0x80|(code>>12&0x3F));out+=char(0x80|(code>>6&0x3F));out+=char(0x80|(code&0x3F));}
        }
        i=end+1;
    }
    return out;
}
// A name that can only be a file in the cache folder.
bool plain_name(std::string_view name) {
    if(name.empty() || name.size()>128 || name.front()=='.')return false;
    for(const char c:name)if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='.' || c=='_' || c=='-'))return false;
    return true;
}
// SimulatorFeatures, then the files when the cache has none for its id. Nothing when the id could not be had, or its
// files were offered but could not be fetched (the next region tries again).
std::optional<session::Uuid> fetch(const session::HttpsUrl& features,std::shared_ptr<const session::HttpsUrl> definitions,std::stop_token stop) {
    using namespace std::chrono_literals;
    const auto reply=session::https_get_large(features,stop,30s);
    if(reply.error!=session::HttpError::none){if(!stop.stop_requested())std::cerr << "Script definitions: SimulatorFeatures failed (HTTP " << reply.status << ")\n";return std::nullopt;}
    const auto id=read_syntax_id(text(reply.body));
    if(!id || *id==session::Uuid{})return std::nullopt;
    const auto directory=cache_directory(*id);
    std::error_code error;
    if(directory.empty())return std::nullopt;
    if(std::filesystem::is_directory(directory,error) || !definitions)return id;
    const auto files_reply=session::https_get_llsd(*definitions,max_reply,stop,60s);
    if(files_reply.error!=session::HttpError::none){if(!stop.stop_requested())std::cerr << "Script definitions: ScriptDefinitions failed (HTTP " << files_reply.status << ")\n";return std::nullopt;}
    const auto files=read_script_definitions(text(files_reply.body));
    if(files.empty()){std::cerr << "Script definitions: the reply held no files\n";return std::nullopt;}
    // Written beside the cache folder and renamed into place, so a folder there is always whole.
    auto partial=directory;partial+=L"-partial-"+std::to_wstring(GetCurrentProcessId());
    std::filesystem::remove_all(partial,error);
    std::filesystem::create_directories(partial,error);
    for(const auto& [name,bytes]:files) {
        std::ofstream out(partial/std::filesystem::path(std::u8string(name.begin(),name.end())),std::ios::binary);
        out.write(bytes.data(),std::streamsize(bytes.size()));
        if(!out){std::filesystem::remove_all(partial,error);std::cerr << "Script definitions: could not write " << name << "\n";return std::nullopt;}
    }
    std::filesystem::rename(partial,directory,error);
    if(error) { // another viewer put it there first
        std::filesystem::remove_all(partial,error);
        if(!std::filesystem::is_directory(directory,error))return std::nullopt;
    }
    std::cerr << "Script definitions: " << files.size() << " files for " << uuid_text(*id) << "\n";
    return id;
}
}

std::vector<std::pair<std::string,std::string>> read_script_definitions(std::string_view xml) {
    std::vector<std::pair<std::string,std::string>> files;
    const auto key=xml.find("<key>files</key>");
    if(key==std::string_view::npos)return files;
    auto at=skip_space(xml,key+16);
    if(!xml.substr(at).starts_with("<map"))return files;
    const auto map_end=element_end(xml,at),open=xml.find('>',at);
    if(map_end==std::string_view::npos || xml[open-1]=='/')return files;
    std::set<std::string,std::less<>> seen;
    for(at=open+1;;) {
        at=skip_space(xml,at);
        if(at>=map_end || xml.substr(at).starts_with("</"))break;
        if(!xml.substr(at).starts_with("<key>"))return {};
        const auto name_end=xml.find("</key>",at);
        if(name_end==std::string_view::npos || name_end>map_end)return {};
        auto name=unescape(xml.substr(at+5,name_end-at-5));
        at=skip_space(xml,name_end+6);
        const auto value_end=element_end(xml,at);
        if(value_end==std::string_view::npos || value_end>map_end)return {};
        const auto element=xml.substr(at,value_end-at);at=value_end;
        std::optional<std::string> bytes;
        if(element.starts_with("<binary")) {
            const auto encoded=inner(element);
            if(skip_space(encoded,0)==encoded.size())bytes.emplace();
            else if(const auto decoded=session::decode_base64(encoded,max_reply))bytes.emplace(decoded->begin(),decoded->end());
        } else if(element.starts_with("<string"))bytes=unescape(inner(element));
        else if(element.starts_with("<map") || element.starts_with("<array"))bytes="<?xml version=\"1.0\" ?>\n<llsd>\n"+std::string(element)+"\n</llsd>\n";
        if(bytes && plain_name(name) && seen.insert(name).second)files.emplace_back(std::move(name),std::move(*bytes));
    }
    return files;
}

std::optional<session::Uuid> read_syntax_id(std::string_view xml) {
    const auto value=session::parse_llsd(xml);
    const auto* object=value ? std::get_if<session::Value::Object>(&value->data) : nullptr;
    if(!object)return std::nullopt;
    const auto found=object->find("LSLSyntaxId");
    const auto* id=found!=object->end() ? std::get_if<std::string>(&found->second.data) : nullptr;
    return id ? session::parse_uuid(*id) : std::nullopt;
}

ScriptDefinitions::~ScriptDefinitions() {thread_={};} // its thread uses mutex_ and found_, which go first

bool ScriptDefinitions::update(session::Session* session) {
    if(session) {
        auto endpoints=session->script_definition_endpoints();
        if(endpoints.features!=features_ || endpoints.definitions!=definitions_) {
            features_=std::move(endpoints.features);definitions_=std::move(endpoints.definitions);
            thread_={}; // a fetch for the region before stops first
            if(features_)thread_=std::jthread([this,features=features_,definitions=definitions_](std::stop_token stop) {
                auto id=fetch(*features,definitions,stop);
                if(id && !stop.stop_requested()){std::lock_guard lock(mutex_);found_=id;}
            });
        }
    }
    std::optional<session::Uuid> found;
    {std::lock_guard lock(mutex_);found.swap(found_);}
    if(!found || *found==id_)return false;
    id_=*found;
    return true;
}

std::vector<std::string> ScriptDefinitions::files() const {
    std::vector<std::string> names;
    if(id_==session::Uuid{})return names;
    std::error_code error;
    const auto directory=cache_directory(id_);
    if(directory.empty())return names;
    for(std::filesystem::directory_iterator it(directory,error),end;!error && it!=end;it.increment(error)) {
        if(!it->is_regular_file(error))continue;
        const auto name=it->path().filename().u8string();
        std::string plain(name.begin(),name.end());
        if(plain_name(plain))names.push_back(std::move(plain));
    }
    std::sort(names.begin(),names.end());
    return names;
}

std::optional<std::string> ScriptDefinitions::read(std::string_view name) const {
    const auto names=files();
    if(std::find(names.begin(),names.end(),name)==names.end())return std::nullopt;
    std::ifstream in(cache_directory(id_)/std::filesystem::path(std::u8string(name.begin(),name.end())),std::ios::binary);
    if(!in)return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in),{});
}

}
