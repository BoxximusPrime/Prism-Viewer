#include "translate.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <utility>
#include <regex>
#include <stdexcept>

namespace prism::translate {
namespace {
using namespace std::chrono_literals;
using Json=nlohmann::json;

// llama.cpp b12015 (MIT). The Vulkan build is the pinned download; Prism runs it on the processor only (Engine::start).
constexpr const char* engine_url="https://github.com/ggml-org/llama.cpp/releases/download/b12015/llama-b12015-bin-win-vulkan-x64.zip";
constexpr const char* engine_sha256="20129400daa3d8216a1985abf942d993ba732419053540cca1ad6487bfd8ebe6";
constexpr std::size_t engine_max_bytes=128u<<20;
constexpr const char* engine_folder="engine-b12015";
// Google TranslateGemma 4B (Gemma terms), Q4_K_M GGUF at a pinned revision.
constexpr const char* model_name="translategemma-4b-it.Q4_K_M.gguf";
constexpr const char* model_url="https://huggingface.co/mradermacher/translategemma-4b-it-GGUF/resolve/"
                                "d37868f759d2f817a43d28dd80cf9f982ffa62fd/translategemma-4b-it.Q4_K_M.gguf";
constexpr const char* model_sha256="81200d03e843d2ec1ece6eeafe7d13cb6e5211e1fcd336ade55790b683a08330";
constexpr std::size_t queue_limit=64;
// Below this, the detected language is treated as unclear.
constexpr double detection_confidence=.5;

constexpr Language table[]{
    {"aa","Afar"},{"ab","Abkhazian"},{"af","Afrikaans"},{"ak","Akan"},{"am","Amharic"},{"an","Aragonese"},{"ar","Arabic"},{"as","Assamese"},
    {"az","Azerbaijani"},{"ba","Bashkir"},{"be","Belarusian"},{"bg","Bulgarian"},{"bm","Bambara"},{"bn","Bengali"},{"bo","Tibetan"},{"br","Breton"},
    {"bs","Bosnian"},{"ca","Catalan"},{"ce","Chechen"},{"co","Corsican"},{"cs","Czech"},{"cv","Chuvash"},{"cy","Welsh"},{"da","Danish"},
    {"de","German"},{"dv","Divehi"},{"dz","Dzongkha"},{"ee","Ewe"},{"el","Greek"},{"en","English"},{"eo","Esperanto"},{"es","Spanish"},
    {"et","Estonian"},{"eu","Basque"},{"fa","Persian"},{"ff","Fulah"},{"fi","Finnish"},{"fo","Faroese"},{"fr","French"},{"fy","Western Frisian"},
    {"ga","Irish"},{"gd","Scottish Gaelic"},{"gl","Galician"},{"gn","Guarani"},{"gu","Gujarati"},{"gv","Manx"},{"ha","Hausa"},{"he","Hebrew"},
    {"hi","Hindi"},{"hr","Croatian"},{"ht","Haitian"},{"hu","Hungarian"},{"hy","Armenian"},{"ia","Interlingua"},{"id","Indonesian"},
    {"ie","Interlingue"},{"ig","Igbo"},{"ii","Sichuan Yi"},{"ik","Inupiaq"},{"io","Ido"},{"is","Icelandic"},{"it","Italian"},{"iu","Inuktitut"},
    {"ja","Japanese"},{"jv","Javanese"},{"ka","Georgian"},{"ki","Kikuyu"},{"kk","Kazakh"},{"kl","Kalaallisut"},{"km","Central Khmer"},
    {"kn","Kannada"},{"ko","Korean"},{"ks","Kashmiri"},{"ku","Kurdish"},{"kw","Cornish"},{"ky","Kyrgyz"},{"la","Latin"},{"lb","Luxembourgish"},
    {"lg","Ganda"},{"ln","Lingala"},{"lo","Lao"},{"lt","Lithuanian"},{"lu","Luba-Katanga"},{"lv","Latvian"},{"mg","Malagasy"},{"mi","Maori"},
    {"mk","Macedonian"},{"ml","Malayalam"},{"mn","Mongolian"},{"mr","Marathi"},{"ms","Malay"},{"mt","Maltese"},{"my","Burmese"},
    {"nb","Norwegian Bokmål"},{"nd","North Ndebele"},{"ne","Nepali"},{"nl","Dutch"},{"nn","Norwegian Nynorsk"},{"no","Norwegian"},
    {"nr","South Ndebele"},{"nv","Navajo"},{"ny","Chichewa"},{"oc","Occitan"},{"om","Oromo"},{"or","Oriya"},{"os","Ossetian"},{"pa","Punjabi"},
    {"pl","Polish"},{"ps","Pashto"},{"pt","Portuguese"},{"qu","Quechua"},{"rm","Romansh"},{"rn","Rundi"},{"ro","Romanian"},{"ru","Russian"},
    {"rw","Kinyarwanda"},{"sa","Sanskrit"},{"sc","Sardinian"},{"sd","Sindhi"},{"se","Northern Sami"},{"sg","Sango"},{"si","Sinhala"},{"sk","Slovak"},
    {"sl","Slovenian"},{"sn","Shona"},{"so","Somali"},{"sq","Albanian"},{"sr","Serbian"},{"ss","Swati"},{"st","Southern Sotho"},{"su","Sundanese"},
    {"sv","Swedish"},{"sw","Swahili"},{"ta","Tamil"},{"te","Telugu"},{"tg","Tajik"},{"th","Thai"},{"ti","Tigrinya"},{"tk","Turkmen"},{"tl","Tagalog"},
    {"tn","Tswana"},{"to","Tonga"},{"tr","Turkish"},{"ts","Tsonga"},{"tt","Tatar"},{"ug","Uyghur"},{"uk","Ukrainian"},{"ur","Urdu"},{"uz","Uzbek"},
    {"ve","Venda"},{"vi","Vietnamese"},{"vo","Volapük"},{"wa","Walloon"},{"wo","Wolof"},{"xh","Xhosa"},{"yi","Yiddish"},{"yo","Yoruba"},
    {"za","Zhuang"},{"zh","Chinese"},{"zu","Zulu"},{"fil","Filipino"},
};

bool same_text(std::string_view a,std::string_view b) {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y) {
        return std::tolower(static_cast<unsigned char>(x))==std::tolower(static_cast<unsigned char>(y));
    });
}
std::string_view trim(std::string_view text) {
    const auto first=text.find_first_not_of(" \t\r\n");if(first==text.npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);
}
const std::regex& link_pattern() {
    static const std::regex pattern(R"((?:https?://|secondlife://|hop://|www\.)[^\s<>]+)",std::regex::icase|std::regex::optimize);
    return pattern;
}
std::wstring widen(std::string_view text) {
    if(text.empty())return {};
    std::wstring out(MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),nullptr,0),L'\0');
    MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),out.data(),int(out.size()));return out;
}
std::string narrow(std::wstring_view text) {
    if(text.empty())return {};
    std::string out(WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr),'\0');
    WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),out.data(),int(out.size()),nullptr,nullptr);return out;
}
std::string hex(std::span<const unsigned char> bytes) {
    static constexpr char digits[]="0123456789abcdef";std::string out;
    for(const auto byte:bytes){out+=digits[byte>>4];out+=digits[byte&15];}
    return out;
}
std::string random_hex(std::size_t bytes) {
    std::vector<unsigned char> data(bytes);
    if(BCryptGenRandom(nullptr,data.data(),ULONG(data.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)throw std::runtime_error("Could not create a random key");
    return hex(data);
}

class Sha256 {
public:
    Sha256() {if(BCryptOpenAlgorithmProvider(&algorithm_,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0 || BCryptCreateHash(algorithm_,&hash_,nullptr,0,nullptr,0,0)<0)throw std::runtime_error("SHA-256 is unavailable");}
    ~Sha256() {if(hash_)BCryptDestroyHash(hash_);if(algorithm_)BCryptCloseAlgorithmProvider(algorithm_,0);}
    void add(std::span<const unsigned char> data) {
        while(!data.empty()) {
            const auto part=std::min<std::size_t>(data.size(),1u<<30);
            if(BCryptHashData(hash_,const_cast<PUCHAR>(data.data()),ULONG(part),0)<0)throw std::runtime_error("SHA-256 failed");
            data=data.subspan(part);
        }
    }
    std::string finish() {std::array<unsigned char,32> digest{};if(BCryptFinishHash(hash_,digest.data(),ULONG(digest.size()),0)<0)throw std::runtime_error("SHA-256 failed");return hex(digest);}
private:
    BCRYPT_ALG_HANDLE algorithm_=nullptr;BCRYPT_HASH_HANDLE hash_=nullptr;
};

struct Curl {
    Curl() {if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)throw std::runtime_error("Networking is unavailable");}
    ~Curl() {curl_global_cleanup();}
};
using Easy=std::unique_ptr<CURL,decltype(&curl_easy_cleanup)>;
using Headers=std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)>;
struct Transfer {
    std::stop_token stop;
    std::function<bool(std::span<const unsigned char>)> write;
    std::function<void(std::uint64_t,std::uint64_t)> progress;
};
void transfer_options(CURL* easy,Transfer& transfer) {
    curl_easy_setopt(easy,CURLOPT_WRITEDATA,&transfer);
    curl_easy_setopt(easy,CURLOPT_WRITEFUNCTION,+[](char* data,std::size_t size,std::size_t count,void* context)->std::size_t {
        try {return static_cast<Transfer*>(context)->write({reinterpret_cast<const unsigned char*>(data),size*count})?size*count:0;}
        catch(...) {return 0;}
    });
    curl_easy_setopt(easy,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(easy,CURLOPT_XFERINFODATA,&transfer);
    curl_easy_setopt(easy,CURLOPT_XFERINFOFUNCTION,+[](void* context,curl_off_t total,curl_off_t now,curl_off_t,curl_off_t)->int {
        auto& transfer=*static_cast<Transfer*>(context);
        if(transfer.stop.stop_requested())return 1;
        if(transfer.progress)transfer.progress(std::uint64_t(now),std::uint64_t(total));
        return 0;
    });
}
// A public HTTPS download that follows redirects. Throws with a readable reason.
void download(const std::string& url,Transfer& transfer,std::uint64_t resume_from=0) {
    Easy easy(curl_easy_init(),curl_easy_cleanup);
    if(!easy)throw std::runtime_error("Networking is unavailable");
    curl_easy_setopt(easy.get(),CURLOPT_URL,url.c_str());
    curl_easy_setopt(easy.get(),CURLOPT_PROTOCOLS_STR,"https");
    curl_easy_setopt(easy.get(),CURLOPT_REDIR_PROTOCOLS_STR,"https");
    curl_easy_setopt(easy.get(),CURLOPT_FOLLOWLOCATION,1L);
    curl_easy_setopt(easy.get(),CURLOPT_MAXREDIRS,8L);
    curl_easy_setopt(easy.get(),CURLOPT_CONNECTTIMEOUT_MS,15000L);
    // Stalled for a minute: give up rather than hang the progress bar.
    curl_easy_setopt(easy.get(),CURLOPT_LOW_SPEED_LIMIT,1024L);
    curl_easy_setopt(easy.get(),CURLOPT_LOW_SPEED_TIME,60L);
    curl_easy_setopt(easy.get(),CURLOPT_FAILONERROR,1L);
    curl_easy_setopt(easy.get(),CURLOPT_USERAGENT,"Prism");
    if(resume_from)curl_easy_setopt(easy.get(),CURLOPT_RESUME_FROM_LARGE,curl_off_t(resume_from));
    transfer_options(easy.get(),transfer);
    const auto result=curl_easy_perform(easy.get());
    if(transfer.stop.stop_requested())throw std::runtime_error("Stopped");
    if(result!=CURLE_OK)throw std::runtime_error(std::string("Download failed: ")+curl_easy_strerror(result));
}

// Another Prism may be downloading the same files: only one downloads at a time.
class DownloadLock {
public:
    DownloadLock(const std::filesystem::path& directory,std::stop_token stop,const std::function<void()>& waiting) {
        file_=CreateFileW((directory/"download.lock").c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file_==INVALID_HANDLE_VALUE)throw std::runtime_error("Could not open the translation cache");
        for(bool told=false;;) {
            OVERLAPPED at{};
            if(LockFileEx(file_,LOCKFILE_EXCLUSIVE_LOCK|LOCKFILE_FAIL_IMMEDIATELY,0,1,0,&at))return;
            if(!told){waiting();told=true;}
            for(int i=0;i<5;++i){if(stop.stop_requested()){CloseHandle(file_);throw std::runtime_error("Stopped");}Sleep(100);}
        }
    }
    ~DownloadLock() {OVERLAPPED at{};UnlockFileEx(file_,0,1,0,&at);CloseHandle(file_);}
private:
    HANDLE file_=INVALID_HANDLE_VALUE;
};

std::string file_sha256(const std::filesystem::path& path,std::stop_token stop,const std::function<void(std::uint64_t)>& progress) {
    std::ifstream input(path,std::ios::binary);if(!input)throw std::runtime_error("Could not read the download");
    Sha256 hash;std::vector<unsigned char> buffer(8u<<20);std::uint64_t done=0;
    while(input) {
        if(stop.stop_requested())throw std::runtime_error("Stopped");
        input.read(reinterpret_cast<char*>(buffer.data()),std::streamsize(buffer.size()));
        const auto got=std::size_t(input.gcount());if(!got)break;
        hash.add({buffer.data(),got});done+=got;progress(done);
    }
    return hash.finish();
}

bool engine_file(std::string_view name) {
    const auto lower=[&](std::string_view suffix){return name.size()>=suffix.size() && same_text(name.substr(name.size()-suffix.size()),suffix);};
    return same_text(name,"llama-server.exe") || lower(".dll") || name.find("LICENSE")!=name.npos || name.find("license")!=name.npos;
}

std::uint16_t read16(const unsigned char* p) {return std::uint16_t(p[0]|p[1]<<8);}
std::uint32_t read32(const unsigned char* p) {return std::uint32_t(p[0]|p[1]<<8|p[2]<<16|std::uint32_t(p[3])<<24);}
}

std::span<const Language> languages() {return table;}

std::optional<Language> find_language(std::string_view text) {
    text=trim(text);
    if(text.empty())return {};
    for(const auto& language:table)if(same_text(text,language.code) || same_text(text,language.name))return language;
    std::string tag(text);std::replace(tag.begin(),tag.end(),'_','-');
    if(const auto dash=tag.find('-');dash!=tag.npos && dash>=2 && dash<=3)
        for(const auto& language:table)if(same_text(std::string_view(tag).substr(0,dash),language.code))return language;
    return {};
}

Language system_language() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
    if(LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(),SORT_DEFAULT),name,LOCALE_NAME_MAX_LENGTH,0)>0)
        if(const auto language=find_language(narrow(name)))return *language;
    return *find_language("en");
}

Protected protect_links(std::string_view text,std::string_view prefix) {
    Protected out;out.prefix=prefix;
    const std::string source(text);
    std::size_t last=0;
    for(std::sregex_iterator it(source.begin(),source.end(),link_pattern()),end;it!=end;++it) {
        out.text.append(source,last,std::size_t(it->position())-last);
        out.text+="["+out.prefix+"_"+std::to_string(out.links.size())+"]";
        out.links.push_back(it->str());last=std::size_t(it->position()+it->length());
    }
    out.text.append(source,last);
    return out;
}

std::optional<std::string> restore_links(std::string_view translated,const Protected& source) {
    std::string out(translated);
    if(std::regex_search(out,link_pattern()))return {};
    for(std::size_t i=0;i<source.links.size();++i) {
        const auto marker="["+source.prefix+"_"+std::to_string(i)+"]";
        const auto at=out.find(marker);
        if(at==out.npos || out.find(marker,at+1)!=out.npos)return {};
        out.replace(at,marker.size(),source.links[i]);
    }
    if(!source.prefix.empty() && out.find(source.prefix)!=out.npos)return {};
    return out;
}

bool has_language(std::string_view text) {
    const auto plain=std::regex_replace(std::string(text),link_pattern()," ");
    const auto wide=widen(plain);
    std::vector<WORD> types(wide.size());
    if(!wide.empty() && !GetStringTypeW(CT_CTYPE1,wide.data(),int(wide.size()),types.data()))return false;
    std::size_t letters=0;bool latin_only=true;
    for(std::size_t i=0;i<wide.size();++i) {
        if(IS_HIGH_SURROGATE(wide[i]) || IS_LOW_SURROGATE(wide[i]) || !(types[i]&C1_ALPHA))continue;
        ++letters;if(wide[i]>0x24f)latin_only=false;
    }
    // "k" or "u?" carry no language; one ideograph can.
    return letters>1 || (letters==1 && !latin_only);
}

std::string without_model_tokens(std::string_view text) {
    std::string out(text);
    for(const std::string_view token:{"<start_of_turn>","<end_of_turn>","<bos>","<eos>"})
        for(auto at=out.find(token);at!=out.npos;at=out.find(token,at))out.replace(at,token.size()," ");
    return out;
}

std::string detection_prompt(std::string_view text) {
    return "<start_of_turn>user\nIdentify the language of the following chat message. Reply with only the English name of the language.\n\n"+
           std::string(trim(text))+"<end_of_turn>\n<start_of_turn>model\n";
}

std::string detection_grammar() {
    std::string out="root ::= ";
    for(std::size_t i=0;i<std::size(table);++i)out+=(i?" | \"":"\"")+std::string(table[i].name)+"\"";
    return out;
}

std::string translation_prompt(const Language& source,const Language& target,std::string_view text) {
    // TranslateGemma's text template; llama.cpp adds the BOS token.
    const std::string s(source.name),t(target.name);
    return "<start_of_turn>user\nYou are a professional "+s+" ("+std::string(source.code)+") to "+t+" ("+std::string(target.code)+
           ") translator. Your goal is to accurately convey the meaning and nuances of the original "+s+" text while adhering to "+t+
           " grammar, vocabulary, and cultural sensitivities.\nWords written in capital letters are emphasis: translate them, and write their "+t+
           " translation in capital letters too, so \"well THAT is INTERESTING\" keeps the capitals on THAT and INTERESTING.\n"
           "Produce only the "+t+" translation, without any additional explanations or commentary. "
           "Please translate the following "+s+" text into "+t+":\n\n\n"+std::string(trim(text))+"<end_of_turn>\n<start_of_turn>model\n";
}

bool extract_zip(std::span<const unsigned char> zip,const std::filesystem::path& directory,bool (*keep)(std::string_view),std::string& error) {
    try {
        if(zip.size()<22)throw std::runtime_error("archive is too small");
        std::size_t end=zip.size()-22;
        for(;;) {
            if(read32(&zip[end])==0x06054b50u)break;
            if(end==0 || zip.size()-end>22+65535)throw std::runtime_error("archive has no directory");
            --end;
        }
        const std::size_t count=read16(&zip[end+10]);
        std::size_t at=read32(&zip[end+16]);
        std::filesystem::create_directories(directory);
        for(std::size_t entry=0;entry<count;++entry) {
            if(at+46>zip.size() || read32(&zip[at])!=0x02014b50u)throw std::runtime_error("archive directory is damaged");
            const auto method=read16(&zip[at+10]);const auto crc=read32(&zip[at+16]);
            const std::size_t packed=read32(&zip[at+20]),size=read32(&zip[at+24]);
            const std::size_t name_length=read16(&zip[at+28]),extra=read16(&zip[at+30]),comment=read16(&zip[at+32]);
            const std::size_t local=read32(&zip[at+42]);
            if(at+46+name_length>zip.size())throw std::runtime_error("archive directory is damaged");
            const std::string name(reinterpret_cast<const char*>(&zip[at+46]),name_length);
            at+=46+name_length+extra+comment;
            if(name.empty() || name.find_first_of("/\\:")!=name.npos || name.find("..")!=name.npos || !keep(name))continue;
            if(local+30>zip.size() || read32(&zip[local])!=0x04034b50u)throw std::runtime_error("archive entry is damaged");
            const std::size_t data=local+30+read16(&zip[local+26])+read16(&zip[local+28]);
            if(data+packed>zip.size() || size>(256u<<20))throw std::runtime_error("archive entry is damaged");
            std::vector<unsigned char> out(size);
            if(method==0) {
                if(packed!=size)throw std::runtime_error("archive entry is damaged");
                std::memcpy(out.data(),&zip[data],size);
            } else if(method==8) {
                z_stream stream{};
                if(inflateInit2(&stream,-MAX_WBITS)!=Z_OK)throw std::runtime_error("decompression is unavailable");
                stream.next_in=const_cast<Bytef*>(&zip[data]);stream.avail_in=uInt(packed);
                stream.next_out=out.data();stream.avail_out=uInt(size);
                const auto result=inflate(&stream,Z_FINISH);const auto produced=stream.total_out;inflateEnd(&stream);
                if(result!=Z_STREAM_END || produced!=size)throw std::runtime_error("archive entry "+name+" is damaged");
            } else throw std::runtime_error("archive entry "+name+" uses an unsupported compression");
            if(crc32(0,out.data(),uInt(out.size()))!=crc)throw std::runtime_error("archive entry "+name+" failed its checksum");
            std::ofstream file(directory/name,std::ios::binary|std::ios::trunc);
            file.write(reinterpret_cast<const char*>(out.data()),std::streamsize(out.size()));
            if(!file)throw std::runtime_error("could not write "+name);
        }
        return true;
    } catch(const std::exception& failure) {error=failure.what();return false;}
}

// The llama.cpp server: a child process inside a job object, so it ends with Prism even after a crash.
struct Service::Engine {
    HANDLE job=nullptr,process=nullptr;
    std::string base,key;
    std::filesystem::path log_file; // engine.log, or engine-<pid>.log beside it where another viewer's engine writes that
    Easy easy{nullptr,curl_easy_cleanup};
    ~Engine() {
        if(job){TerminateJobObject(job,0);CloseHandle(job);}
        if(process){WaitForSingleObject(process,5000);CloseHandle(process);}
    }
    bool alive() const {return process && WaitForSingleObject(process,0)==WAIT_TIMEOUT;}

    void start(const std::filesystem::path& directory,const std::filesystem::path& model,const std::filesystem::path& log_path) {
        WSADATA winsock{};
        if(WSAStartup(MAKEWORD(2,2),&winsock))throw std::runtime_error("Networking is unavailable");
        std::uint16_t port=0;
        if(const auto probe=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);probe!=INVALID_SOCKET) {
            sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            int length=sizeof(address);
            if(!bind(probe,reinterpret_cast<sockaddr*>(&address),sizeof(address)) && !getsockname(probe,reinterpret_cast<sockaddr*>(&address),&length))port=ntohs(address.sin_port);
            closesocket(probe);
        }
        WSACleanup();
        if(!port)throw std::runtime_error("No local port is free for the translation engine");
        key=random_hex(32);
        base="http://127.0.0.1:"+std::to_string(port);

        SECURITY_ATTRIBUTES inherit{sizeof(inherit),nullptr,TRUE};
        log_file=log_path;
        auto log=CreateFileW(log_file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,&inherit,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(log==INVALID_HANDLE_VALUE && GetLastError()==ERROR_SHARING_VIOLATION) {
            log_file.replace_filename(log_path.stem().wstring()+L"-"+std::to_wstring(GetCurrentProcessId())+log_path.extension().wstring());
            log=CreateFileW(log_file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,&inherit,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        }
        const auto none=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
        const auto close_handles=[&]{if(log!=INVALID_HANDLE_VALUE)CloseHandle(log);if(none!=INVALID_HANDLE_VALUE)CloseHandle(none);};
        if(log==INVALID_HANDLE_VALUE || none==INVALID_HANDLE_VALUE){close_handles();throw std::runtime_error("Could not create the translation engine log");}
        // Only the log and NUL are inherited, not every inheritable handle Prism holds.
        std::array<HANDLE,2> inherited{log,none};
        SIZE_T size=0;InitializeProcThreadAttributeList(nullptr,1,0,&size);
        std::vector<unsigned char> attributes(size);
        auto* list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);
        startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput=none;startup.StartupInfo.hStdOutput=log;startup.StartupInfo.hStdError=log;
        if(!InitializeProcThreadAttributeList(list,1,0,&size) ||
           !UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited.data(),sizeof(inherited),nullptr,nullptr)) {
            close_handles();throw std::runtime_error("Could not start the translation engine");
        }
        startup.lpAttributeList=list;
        const auto executable=directory/"llama-server.exe";
        // On the processor only, and below Prism's priority. On the graphics card every request took the card from
        // the viewer for as long as it ran: the frame's GPU time went from 10 to 43 ms, and a short line still took
        // 1.2 s (2026-12-19, RTX 5090, a busy region; doc/performance/2026-11-10-rendering-review.md). Two slots,
        // detection in 0 and translation in 1, with the whole attention cache kept (--swa-full; Gemma's sliding
        // window otherwise has every prompt read again from its start), so a request reads only what follows the
        // prompt it shares with the one before it in its slot: 0.35 s to detect and about 1 s to translate a line.
        std::wstring command=L"\""+executable.native()+L"\" -m \""+model.native()+L"\" --host 127.0.0.1 --port "+std::to_wstring(port)+
            L" --api-key "+widen(key)+L" -c 4096 -np 2 -ngl 0 --device none --swa-full -t 4 --poll 0 --no-webui --no-slots --offline";
        job=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        PROCESS_INFORMATION created{};
        const bool ok=job && SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits)) &&
            CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_SUSPENDED|CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,
                           nullptr,directory.c_str(),&startup.StartupInfo,&created);
        DeleteProcThreadAttributeList(list);close_handles();
        if(!ok)throw std::runtime_error("Could not start the translation engine");
        process=created.hProcess;
        if(!AssignProcessToJobObject(job,process)){TerminateProcess(process,1);CloseHandle(created.hThread);throw std::runtime_error("Could not start the translation engine");}
        ResumeThread(created.hThread);CloseHandle(created.hThread);
        easy.reset(curl_easy_init());
        if(!easy)throw std::runtime_error("Networking is unavailable");
    }

    // A request to the local server; the status is returned for /health polling.
    Json call(const std::string& path,const Json* body,long timeout_ms,std::stop_token stop,long* status=nullptr) {
        auto* handle=easy.get();
        curl_easy_reset(handle);
        std::string response,payload=body?body->dump(-1,' ',false,Json::error_handler_t::replace):std::string{};
        Transfer transfer{stop,[&](std::span<const unsigned char> data){
            if(response.size()+data.size()>(4u<<20))return false;
            response.append(reinterpret_cast<const char*>(data.data()),data.size());return true;}};
        const auto url=base+path;
        Headers headers(curl_slist_append(nullptr,("Authorization: Bearer "+key).c_str()),curl_slist_free_all);
        headers.reset(curl_slist_append(headers.release(),"Content-Type: application/json"));
        curl_easy_setopt(handle,CURLOPT_URL,url.c_str());
        curl_easy_setopt(handle,CURLOPT_PROXY,"");
        curl_easy_setopt(handle,CURLOPT_NOPROXY,"*");
        curl_easy_setopt(handle,CURLOPT_HTTPHEADER,headers.get());
        curl_easy_setopt(handle,CURLOPT_TIMEOUT_MS,timeout_ms);
        if(body){curl_easy_setopt(handle,CURLOPT_POSTFIELDS,payload.c_str());curl_easy_setopt(handle,CURLOPT_POSTFIELDSIZE_LARGE,curl_off_t(payload.size()));}
        transfer_options(handle,transfer);
        const auto result=curl_easy_perform(handle);
        if(stop.stop_requested())throw std::runtime_error("Stopped");
        if(result!=CURLE_OK)throw std::runtime_error(std::string("The translation engine did not answer: ")+curl_easy_strerror(result));
        long code=0;curl_easy_getinfo(handle,CURLINFO_RESPONSE_CODE,&code);
        if(status){*status=code;return {};}
        if(code!=200)throw std::runtime_error("The translation engine refused the request (HTTP "+std::to_string(code)+")");
        return Json::parse(response);
    }
};

std::filesystem::path Service::default_cache() {
    PWSTR local=nullptr;std::filesystem::path out;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local)))out=std::filesystem::path(local)/"Prism"/"Translate";
    CoTaskMemFree(local);
    return out;
}

Service::Service(std::filesystem::path cache):cache_(std::move(cache)) {}
Service::~Service() {set_enabled(false);}

bool Service::model_installed() const {
    std::error_code error;
    return std::filesystem::file_size(cache_/model_name,error)==model_bytes && !error;
}

Status Service::status() const {std::lock_guard lock(mutex_);return status_;}

void Service::set_status(State state,std::string message,std::uint64_t received,std::uint64_t total) {
    std::lock_guard lock(mutex_);status_={state,std::move(message),received,total};
}

void Service::set_enabled(bool enabled) {
    if(enabled==enabled_)return;
    enabled_=enabled;
    if(enabled) {
        set_status(State::starting,"Starting");
        worker_=std::jthread([this](std::stop_token stop){run(stop);});
        return;
    }
    worker_.request_stop();wake_.notify_all();
    if(worker_.joinable())worker_.join();
    worker_={};engine_.reset();
    fail_queued("Translation is off");
    set_status(State::off,"");
}

void Service::submit(Request request) {
    std::lock_guard lock(mutex_);
    std::string refused=!enabled_?"Translation is off":status_.state==State::error?status_.message:
                        queue_.size()>=queue_limit?"Too many messages are waiting for translation":std::string{};
    if(!refused.empty()){results_.push_back({request.id,false,false,{},std::move(request.text),std::move(refused)});return;}
    queue_.push_back(std::move(request));wake_.notify_all();
}

std::vector<Result> Service::poll() {std::lock_guard lock(mutex_);return std::exchange(results_,{});}

void Service::fail_queued(const std::string& error) {
    std::lock_guard lock(mutex_);
    for(auto& request:queue_)results_.push_back({request.id,false,false,{},std::move(request.text),error});
    queue_.clear();
}

void Service::prepare(std::stop_token stop) {
    if(cache_.empty())throw std::runtime_error("No folder is available for the translation model");
    std::filesystem::create_directories(cache_);
    const auto engine_directory=cache_/engine_folder;
    const auto model=cache_/model_name;
    const auto installed=[&]{std::error_code e;return std::filesystem::exists(engine_directory/"llama-server.exe",e) && std::filesystem::exists(engine_directory/"complete",e);};
    if(!installed() || !model_installed()) {
        DownloadLock lock(cache_,stop,[&]{set_status(State::downloading,"Waiting for another Prism to finish downloading");});
        if(!installed()) {
            set_status(State::downloading,"Downloading the translation engine");
            std::vector<unsigned char> archive;
            Transfer transfer{stop,[&](std::span<const unsigned char> data){
                if(archive.size()+data.size()>engine_max_bytes)return false;
                archive.insert(archive.end(),data.begin(),data.end());return true;},
                [&](std::uint64_t now,std::uint64_t total){set_status(State::downloading,"Downloading the translation engine",now,total);}};
            download(engine_url,transfer);
            set_status(State::verifying,"Checking the translation engine");
            Sha256 hash;hash.add(archive);
            if(hash.finish()!=engine_sha256)throw std::runtime_error("The translation engine download was damaged. Turn translation on again to retry.");
            const auto staging=cache_/(std::string(engine_folder)+".partial");
            std::filesystem::remove_all(staging);
            std::string error;
            if(!extract_zip(archive,staging,engine_file,error))throw std::runtime_error("Could not unpack the translation engine: "+error);
            std::ofstream(staging/"complete")<<engine_url<<'\n';
            std::filesystem::remove_all(engine_directory);
            std::filesystem::rename(staging,engine_directory);
        }
        if(!model_installed()) {
            const auto partial=std::filesystem::path(model).concat(".part");
            for(int attempt=0;;++attempt) {
                std::error_code ignored;
                auto start=std::filesystem::exists(partial,ignored)?std::filesystem::file_size(partial,ignored):0;
                if(ignored || start>model_bytes){std::filesystem::remove(partial,ignored);start=0;}
                std::ofstream out(partial,std::ios::binary|(start?std::ios::app:std::ios::trunc));
                if(!out)throw std::runtime_error("Could not write the translation model");
                std::uint64_t written=start;
                Transfer transfer{stop,[&](std::span<const unsigned char> data){
                    written+=data.size();if(written>model_bytes)return false;
                    out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));return bool(out);},
                    [&](std::uint64_t now,std::uint64_t){set_status(State::downloading,"Downloading the translation model",start+now,model_bytes);}};
                set_status(State::downloading,"Downloading the translation model",start,model_bytes);
                try {download(model_url,transfer,start);out.close();break;}
                catch(const std::exception&) {
                    out.close();
                    // A server that ignores the resume range: start over once.
                    if(stop.stop_requested() || attempt || !start)throw;
                    std::filesystem::remove(partial,ignored);
                }
            }
            set_status(State::verifying,"Checking the translation model",0,model_bytes);
            const auto digest=file_sha256(partial,stop,[&](std::uint64_t done){set_status(State::verifying,"Checking the translation model",done,model_bytes);});
            if(digest!=model_sha256 || std::filesystem::file_size(partial)!=model_bytes) {
                std::filesystem::remove(partial);
                throw std::runtime_error("The translation model download was damaged. Turn translation on again to retry.");
            }
            std::filesystem::rename(partial,model);
        }
    }
    set_status(State::starting,"Loading the translation model");
    engine_=std::make_unique<Engine>();
    engine_->start(engine_directory,model,cache_/"engine.log");
    const auto deadline=std::chrono::steady_clock::now()+180s;
    for(;;) {
        if(!engine_->alive())throw std::runtime_error("The translation engine stopped while loading. See "+narrow(engine_->log_file.native()));
        long status=0;
        try {engine_->call("/health",nullptr,1000,stop,&status);}
        catch(const std::exception&) {if(stop.stop_requested())throw;}
        if(status==200)return;
        if(std::chrono::steady_clock::now()>=deadline)throw std::runtime_error("The translation model took too long to load");
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock,stop,250ms,[]{return false;});
        if(stop.stop_requested())throw std::runtime_error("Stopped");
    }
}

void Service::run(std::stop_token stop) {
    std::optional<Curl> curl;
    try {curl.emplace();prepare(stop);}
    catch(const std::exception& failure) {
        engine_.reset();
        if(stop.stop_requested())return;
        set_status(State::error,failure.what());fail_queued(failure.what());return;
    }
    set_status(State::ready,"Ready");
    for(;;) {
        Request request;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock,stop,[&]{return !queue_.empty();});
            if(stop.stop_requested())return;
            request=std::move(queue_.front());queue_.pop_front();
        }
        Result result;
        try {result=answer(request,stop);}
        catch(const std::exception& failure) {result={request.id,false,false,{},request.text,stop.stop_requested()?"Translation is off":failure.what()};}
        const bool lost=!stop.stop_requested() && !engine_->alive();
        {
            std::lock_guard lock(mutex_);
            if(lost)result={request.id,false,false,{},request.text,"The translation engine stopped"};
            results_.push_back(std::move(result));
        }
        if(stop.stop_requested())return;
        if(lost){set_status(State::error,"The translation engine stopped. Turn translation off and on to restart it.");fail_queued("The translation engine stopped");return;}
    }
}

Result Service::answer(const Request& request,std::stop_token stop) {
    Result result{request.id,true,false,{},request.text,{}};
    const auto text=without_model_tokens(request.text);
    if(!has_language(text))return result;
    std::optional<Language> source;
    {
        const Json body{{"prompt",detection_prompt(text)},{"grammar",detection_grammar()},{"temperature",0},{"n_predict",16},{"n_probs",1},{"cache_prompt",true},{"id_slot",0}};
        const auto reply=engine_->call("/completion",&body,30000,stop);
        double confidence=0;
        if(const auto probabilities=reply.find("completion_probabilities");probabilities!=reply.end() && probabilities->is_array() && !probabilities->empty())
            confidence=std::exp((*probabilities)[0].value("logprob",-100.0));
        if(confidence>=detection_confidence)source=find_language(reply.value("content",std::string{}));
    }
    if(!source)source=request.fallback;
    if(!source || source->code==request.target.code)return result;
    const auto protect=protect_links(text,"PRISMURL"+random_hex(4));
    const Json body{{"prompt",translation_prompt(*source,request.target,protect.text)},{"temperature",0},{"n_predict",1024},{"cache_prompt",true},
                    {"id_slot",1},{"stop",{"<end_of_turn>","<eos>"}}};
    const auto reply=engine_->call("/completion",&body,120000,stop);
    if(reply.value("truncated",false) || reply.value("stop_type",std::string{})=="limit")throw std::runtime_error("The message is too long to translate");
    const auto translated=std::string(trim(reply.value("content",std::string{})));
    if(translated.empty())throw std::runtime_error("The model returned no translation");
    const auto restored=restore_links(translated,protect);
    if(!restored)throw std::runtime_error("The model changed a link, so the message was not translated");
    if(same_text(trim(*restored),trim(request.text)))return result;
    result.translated=true;result.source=source->name;result.text=*restored;
    return result;
}

}
