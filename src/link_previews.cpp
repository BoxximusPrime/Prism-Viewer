#include "link_previews.h"
#include "public_address.h"
#include "version.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <curl/curl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

namespace prism::link_preview {
namespace {
using Microsoft::WRL::ComPtr;
constexpr unsigned worker_count=2;
constexpr std::size_t queue_limit=48;
constexpr std::size_t page_limit=512*1024,image_limit=8*1024*1024;
// Pictures larger than this are not decoded; the rest are cropped to at most 2.5:1 and shrunk to fit the thumbnail
// box (ui_link_previews.cpp draws at most 256 x 192 dp; this is 1.5 times that).
constexpr unsigned max_side=8192,max_pixels=4096*4096,thumb_width=384,thumb_height=288;
constexpr double max_aspect=2.5;

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(),out.end(),out.begin(),[](char c){return c>='A' && c<='Z' ? char(c-'A'+'a') : c;});
    return out;
}
bool word_chars(std::string_view text,bool dash) {
    return !text.empty() && std::all_of(text.begin(),text.end(),[&](char c){
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || (dash && (c=='-' || c=='_'));});
}
// Spaces and bytes past ASCII as %XX, which curl's parser needs; no address has a control character, quote, angle
// bracket, backslash or backtick, so one that does is refused.
std::optional<std::string> encoded(std::string_view url) {
    if (url.empty() || url.size()>2048) return std::nullopt;
    static constexpr char digits[]="0123456789ABCDEF";
    std::string out;out.reserve(url.size());
    for (const char c:url) {
        const auto u=static_cast<unsigned char>(c);
        if (u<0x20 || u==0x7f || std::string_view("\"<>\\`").find(c)!=std::string_view::npos) return std::nullopt;
        if (u==' ' || u>=0x80) {out+='%';out+=digits[u>>4];out+=digits[u&15];}
        else out+=c;
    }
    return out;
}
class Url {
public:
    // A web address, or one relative to `base`: http or https, no user or password, a plain host name, and no port
    // but 443.
    bool parse(std::string_view url,std::string_view base={}) {
        if (!handle_) return false;
        if (!base.empty()) {const auto b=encoded(base);if (!b || curl_url_set(handle_.get(),CURLUPART_URL,b->c_str(),0)!=CURLUE_OK) return false;}
        const auto u=encoded(url);
        if (!u || curl_url_set(handle_.get(),CURLUPART_URL,u->c_str(),0)!=CURLUE_OK) return false;
        const auto scheme=lower(part(CURLUPART_SCHEME));
        if (scheme!="https" && scheme!="http") return false;
        if (has(CURLUPART_USER) || has(CURLUPART_PASSWORD) || has(CURLUPART_OPTIONS)) return false;
        const auto port=part(CURLUPART_PORT);
        if (!port.empty() && !(port=="443" && scheme=="https")) return false;
        host_=lower(part(CURLUPART_HOST));
        if (host_.empty() || host_.size()>253 || host_.find('.')==std::string::npos || host_.front()=='.' || host_.front()=='-' ||
            !std::all_of(host_.begin(),host_.end(),[](char c){return (c>='a' && c<='z') || (c>='0' && c<='9') || c=='.' || c=='-';})) return false;
        path_=part(CURLUPART_PATH);query_=part(CURLUPART_QUERY);
        return true;
    }
    const std::string& host() const {return host_;}
    const std::string& path() const {return path_;}
    const std::string& query() const {return query_;}
    // The address to fetch: HTTPS, without the fragment.
    std::string https() {
        if (curl_url_set(handle_.get(),CURLUPART_SCHEME,"https",0)!=CURLUE_OK || curl_url_set(handle_.get(),CURLUPART_FRAGMENT,nullptr,0)!=CURLUE_OK ||
            curl_url_set(handle_.get(),CURLUPART_PORT,nullptr,0)!=CURLUE_OK) return {};
        auto out=part(CURLUPART_URL);
        return out.size()<=2048 ? out : std::string{};
    }
private:
    std::string part(CURLUPart which) const {
        char* out=nullptr;
        if (curl_url_get(handle_.get(),which,&out,0)!=CURLUE_OK || !out) return {};
        std::string text(out);curl_free(out);return text;
    }
    bool has(CURLUPart which) const {char* out=nullptr;const bool found=curl_url_get(handle_.get(),which,&out,0)==CURLUE_OK;if (out) curl_free(out);return found;}
    std::unique_ptr<CURLU,decltype(&curl_url_cleanup)> handle_{curl_url(),curl_url_cleanup};
    std::string host_,path_,query_;
};

// A query parameter's value ("v" in "v=abc&t=10").
std::string_view parameter(std::string_view query,std::string_view name) {
    while (!query.empty()) {
        const auto end=query.find('&');const auto pair=query.substr(0,end);
        if (pair.size()>name.size() && pair.substr(0,name.size())==name && pair[name.size()]=='=') return pair.substr(name.size()+1);
        if (end==std::string_view::npos) break;
        query.remove_prefix(end+1);
    }
    return {};
}
std::string_view trimmed_slash(std::string_view path) {if (path.size()>1 && path.back()=='/') path.remove_suffix(1);return path;}
template<std::size_t N> bool one_of(const std::string& value,const std::array<std::string_view,N>& list) {return std::find(list.begin(),list.end(),value)!=list.end();}

// Image hosts whose direct links are trusted: their logs are not the sender's to read.
constexpr std::array<std::string_view,7> image_hosts{"i.gyazo.com","i.redd.it","pbs.twimg.com","cdn.discordapp.com","media.discordapp.net",
                                                     "live.staticflickr.com","picture-service.secondlife.com"};

// Sites whose links name a picture they make for it: smaller and quicker than their pages, and trusted.
std::optional<Source> known_source(const Url& url) {
    const auto& host=url.host();const std::string_view path=trimmed_slash(url.path());
    constexpr std::array<std::string_view,4> youtube{"youtube.com","www.youtube.com","m.youtube.com","music.youtube.com"};
    if (host=="youtu.be" || one_of(host,youtube)) {
        std::string_view id;
        if (host=="youtu.be") id=path.substr(1);
        else if (path=="/watch") id=parameter(url.query(),"v");
        else for (const std::string_view prefix:{"/shorts/","/embed/","/live/","/v/"}) if (path.starts_with(prefix)) id=path.substr(prefix.size());
        if (id.size()!=11 || !word_chars(id,true)) return std::nullopt;
        return Source{"https://i.ytimg.com/vi/"+std::string(id)+"/mqdefault.jpg",true,Kind::video};
    }
    constexpr std::array<std::string_view,4> imgur{"imgur.com","www.imgur.com","m.imgur.com","i.imgur.com"};
    if (one_of(host,imgur)) {
        // Single pictures only: an album's cover needs its page.
        auto id=path.substr(std::min<std::size_t>(1,path.size()));
        if (const auto dot=id.find('.');dot!=std::string_view::npos) {
            constexpr std::array<std::string_view,7> types{"jpg","jpeg","png","gif","gifv","mp4","webp"};
            if (!one_of(lower(id.substr(dot+1)),types)) return std::nullopt;
            id=id.substr(0,dot);
        }
        if ((id.size()!=5 && id.size()!=7) || !word_chars(id,false)) return std::nullopt;
        return Source{"https://i.imgur.com/"+std::string(id)+"l.jpg",true,Kind::image};
    }
    if (host=="giphy.com" || host=="www.giphy.com" || host=="i.giphy.com" || host=="media.giphy.com" || (host.size()==16 && host.starts_with("media") && host.ends_with(".giphy.com"))) {
        std::string_view id;
        if (host=="giphy.com" || host=="www.giphy.com") {
            for (const std::string_view prefix:{"/gifs/","/stickers/","/embed/"}) if (path.starts_with(prefix)) id=path.substr(prefix.size());
            if (const auto dash=id.rfind('-');dash!=std::string_view::npos) id=id.substr(dash+1);
        } else if (host=="i.giphy.com") {
            const auto dot=path.rfind('.');
            if (dot!=std::string_view::npos) id=path.substr(1,dot-1);
        } else if (path.starts_with("/media/")) {
            auto rest=path.substr(7);
            if (rest.starts_with("v1.")) rest=rest.substr(std::min(rest.size(),rest.find('/')+1));
            id=rest.substr(0,rest.find('/'));
        }
        if (id.size()>64 || !word_chars(id,false)) return std::nullopt;
        return Source{"https://media.giphy.com/media/"+std::string(id)+"/480w_s.jpg",true,Kind::image};
    }
    return std::nullopt;
}

// Attributes of an HTML tag: the text between its name and its '>'.
struct Attribute {std::string name;std::string value;};
std::vector<Attribute> attributes(std::string_view tag) {
    std::vector<Attribute> out;
    const auto space=[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n' || c=='\f';};
    for (std::size_t at=0;at<tag.size() && out.size()<32;) {
        while (at<tag.size() && (space(tag[at]) || tag[at]=='/')) ++at;
        const auto start=at;
        while (at<tag.size() && !space(tag[at]) && tag[at]!='=' && tag[at]!='/') ++at;
        if (at==start) {++at;continue;}
        Attribute attribute{lower(tag.substr(start,at-start)),{}};
        while (at<tag.size() && space(tag[at])) ++at;
        if (at<tag.size() && tag[at]=='=') {
            ++at;while (at<tag.size() && space(tag[at])) ++at;
            if (at<tag.size() && (tag[at]=='"' || tag[at]=='\'')) {
                const char quote=tag[at++];const auto end=tag.find(quote,at);
                attribute.value=tag.substr(at,end==std::string_view::npos ? std::string_view::npos : end-at);
                at=end==std::string_view::npos ? tag.size() : end+1;
            } else {
                const auto begin=at;while (at<tag.size() && !space(tag[at])) ++at;
                attribute.value=tag.substr(begin,at-begin);
            }
        }
        out.push_back(std::move(attribute));
    }
    return out;
}
// The character references an address in an attribute uses: &amp; and friends, and ASCII by number.
std::string unescaped(std::string_view text) {
    std::string out;out.reserve(text.size());
    for (std::size_t at=0;at<text.size();) {
        if (text[at]!='&') {out+=text[at++];continue;}
        const auto end=text.find(';',at);
        if (end==std::string_view::npos || end-at>10) {out+=text[at++];continue;}
        const auto name=lower(text.substr(at+1,end-at-1));
        char c=0;
        if (name=="amp") c='&';else if (name=="quot") c='"';else if (name=="apos") c='\'';else if (name=="lt") c='<';else if (name=="gt") c='>';
        else if (name.size()>1 && name[0]=='#') {
            const bool hex=name[1]=='x';unsigned value=0;bool valid=name.size()>(hex ? 2u : 1u);
            for (std::size_t i=hex ? 2 : 1;i<name.size() && valid;++i) {
                const char d=name[i];
                const int digit=d>='0' && d<='9' ? d-'0' : hex && d>='a' && d<='f' ? d-'a'+10 : -1;
                valid=digit>=0;value=value*(hex ? 16 : 10)+unsigned(std::max(digit,0));
            }
            if (valid && value>=0x20 && value<0x7f) c=char(value);
        }
        if (c) {out+=c;at=end+1;} else out+=text[at++];
    }
    return out;
}
std::size_t find_lower(std::string_view text,std::string_view what,std::size_t from=0) {
    const auto found=std::search(text.begin()+std::ptrdiff_t(std::min(from,text.size())),text.end(),what.begin(),what.end(),
        [](char a,char b){return (a>='A' && a<='Z' ? char(a-'A'+'a') : a)==b;});
    return found==text.end() ? std::string_view::npos : std::size_t(found-text.begin());
}

curl_socket_t open_socket(void*,curlsocktype,curl_sockaddr* address) {
    if (!public_address(address->family,&address->addr,address->addrlen) || address_port(address->family,&address->addr)!=443) return CURL_SOCKET_BAD;
    return socket(address->family,address->socktype,address->protocol);
}
struct Body {
    CURL* easy=nullptr;
    std::stop_token stop;
    bool page_allowed=false,decided=false,page=false,cut=false;
    std::size_t limit=0;
    std::vector<std::uint8_t> bytes;
    std::string url;
};
std::size_t write_body(char* data,std::size_t size,std::size_t count,void* context) {
    auto& body=*static_cast<Body*>(context);const auto length=size*count;
    if (!body.decided) {
        // The type decides what is read: a page's head, or a picture whole. Anything else is not read at all.
        body.decided=true;
        char* type=nullptr;curl_easy_getinfo(body.easy,CURLINFO_CONTENT_TYPE,&type);
        auto kind=lower(type ? std::string_view(type) : std::string_view());
        kind=kind.substr(0,kind.find(';'));while (!kind.empty() && kind.back()==' ') kind.pop_back();
        if (body.page_allowed && (kind=="text/html" || kind=="application/xhtml+xml")) {body.page=true;body.limit=page_limit;}
        else if (kind.starts_with("image/") || kind=="application/octet-stream" || kind=="binary/octet-stream" || kind.empty()) body.limit=image_limit;
        else return 0;
    }
    if (length>body.limit-body.bytes.size()) {
        // A page past its first part: what came is enough to find its picture.
        if (body.page) {body.bytes.insert(body.bytes.end(),data,data+(body.limit-body.bytes.size()));body.cut=true;}
        return 0;
    }
    body.bytes.insert(body.bytes.end(),data,data+length);
    return length;
}
std::optional<Body> fetch(const std::string& url,bool trusted,bool page_allowed,std::stop_token stop) {
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> easy(curl_easy_init(),curl_easy_cleanup);
    if (!easy) return std::nullopt;
    static const std::string agent=std::string("Mozilla/5.0 (compatible; Prism/")+version_text()+")";
    std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> headers(curl_slist_append(nullptr,page_allowed ?
        "Accept: text/html,application/xhtml+xml,image/png,image/jpeg,image/gif,image/webp;q=0.9,*/*;q=0.5" :
        "Accept: image/png,image/jpeg,image/gif,image/webp;q=0.9"),curl_slist_free_all);
    Body body;body.easy=easy.get();body.stop=stop;body.page_allowed=page_allowed;
    const auto set=[&](CURLoption option,auto value){return curl_easy_setopt(easy.get(),option,value)==CURLE_OK;};
    if (!headers || !set(CURLOPT_URL,url.c_str()) || !set(CURLOPT_PROXY,"") || !set(CURLOPT_PROTOCOLS_STR,"https") ||
        !set(CURLOPT_REDIR_PROTOCOLS_STR,"https") || !set(CURLOPT_FOLLOWLOCATION,trusted ? 0L : 1L) || !set(CURLOPT_MAXREDIRS,4L) ||
        !set(CURLOPT_DISALLOW_USERNAME_IN_URL,1L) || !set(CURLOPT_OPENSOCKETFUNCTION,open_socket) ||
        !set(CURLOPT_CONNECTTIMEOUT_MS,6000L) || !set(CURLOPT_TIMEOUT_MS,15000L) || !set(CURLOPT_NOSIGNAL,1L) ||
        !set(CURLOPT_MAXFILESIZE_LARGE,curl_off_t(image_limit)) || !set(CURLOPT_FAILONERROR,1L) ||
        !set(CURLOPT_USERAGENT,agent.c_str()) || !set(CURLOPT_HTTPHEADER,headers.get()) ||
        !set(CURLOPT_WRITEDATA,&body) || !set(CURLOPT_WRITEFUNCTION,write_body) || !set(CURLOPT_NOPROGRESS,0L) ||
        !set(CURLOPT_XFERINFODATA,&body) ||
        !set(CURLOPT_XFERINFOFUNCTION,+[](void* context,curl_off_t,curl_off_t,curl_off_t,curl_off_t)->int {return static_cast<Body*>(context)->stop.stop_requested() ? 1 : 0;}))
        return std::nullopt;
    const auto result=curl_easy_perform(easy.get());
    long status=0;curl_easy_getinfo(easy.get(),CURLINFO_RESPONSE_CODE,&status);
    if (status!=200 || body.bytes.empty() || !(result==CURLE_OK || (result==CURLE_WRITE_ERROR && body.cut))) return std::nullopt;
    char* where=nullptr;curl_easy_getinfo(easy.get(),CURLINFO_EFFECTIVE_URL,&where);
    body.url=where ? where : url;body.easy=nullptr;
    return body;
}

// The container a picture's first bytes name; null for anything but JPEG, PNG, GIF and WebP.
const GUID* picture_format(std::span<const std::uint8_t> b) {
    if (b.size()>=3 && b[0]==0xFF && b[1]==0xD8 && b[2]==0xFF) return &GUID_ContainerFormatJpeg;
    if (b.size()>=8 && std::memcmp(b.data(),"\x89PNG\r\n\x1a\n",8)==0) return &GUID_ContainerFormatPng;
    if (b.size()>=6 && (std::memcmp(b.data(),"GIF87a",6)==0 || std::memcmp(b.data(),"GIF89a",6)==0)) return &GUID_ContainerFormatGif;
    if (b.size()>=12 && std::memcmp(b.data(),"RIFF",4)==0 && std::memcmp(b.data()+8,"WEBP",4)==0) return &GUID_ContainerFormatWebp;
    return nullptr;
}
std::shared_ptr<const texture::Image> decode(IWICImagingFactory* factory,std::span<const std::uint8_t> bytes) {
    const auto* format=picture_format(bytes);
    if (!format || bytes.size()>image_limit) return {};
    ComPtr<IWICStream> stream;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),DWORD(bytes.size()))) ||
        FAILED(factory->CreateDecoder(*format,&GUID_VendorMicrosoft,&decoder)) || FAILED(decoder->Initialize(stream.Get(),WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0,&frame))) return {};
    UINT width=0,height=0;
    if (FAILED(frame->GetSize(&width,&height)) || !width || !height || width>max_side || height>max_side || std::uint64_t(width)*height>max_pixels) return {};
    // A banner or a long strip is cut to its middle.
    WICRect crop{0,0,INT(width),INT(height)};
    if (width>height*max_aspect) {crop.Width=INT(height*max_aspect);crop.X=INT(width-UINT(crop.Width))/2;}
    else if (height>width*max_aspect) {crop.Height=INT(width*max_aspect);crop.Y=INT(height-UINT(crop.Height))/2;}
    ComPtr<IWICBitmapSource> input=frame;
    if (crop.Width!=INT(width) || crop.Height!=INT(height)) {
        ComPtr<IWICBitmapClipper> clipper;
        if (FAILED(factory->CreateBitmapClipper(&clipper)) || FAILED(clipper->Initialize(frame.Get(),&crop))) return {};
        input=clipper;
    }
    const double scale=std::min({1.,double(thumb_width)/crop.Width,double(thumb_height)/crop.Height});
    const UINT w=std::max(1u,UINT(crop.Width*scale+.5)),h=std::max(1u,UINT(crop.Height*scale+.5));
    if (w!=UINT(crop.Width) || h!=UINT(crop.Height)) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(input.Get(),w,h,WICBitmapInterpolationModeFant))) return {};
        input=scaler;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(input.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return {};
    auto image=std::make_shared<texture::Image>();
    image->width=w;image->height=h;image->rgba.resize(std::size_t(w)*h*4);
    if (FAILED(converter->CopyPixels(nullptr,w*4,UINT(image->rgba.size()),image->rgba.data()))) return {};
    image->opaque=true;
    for (std::size_t i=3;i<image->rgba.size();i+=4) if (image->rgba[i]!=255) {image->opaque=false;break;}
    return image;
}
std::shared_ptr<const texture::Image> load(IWICImagingFactory* factory,const Source& source,std::stop_token stop) {
    auto body=fetch(source.fetch,source.trusted,!source.trusted,stop);
    if (!body) return {};
    if (!body->page) return decode(factory,body->bytes);
    const auto picture=page_image(std::string_view(reinterpret_cast<const char*>(body->bytes.data()),body->bytes.size()),body->url);
    if (picture.empty() || stop.stop_requested()) return {};
    auto image=fetch(picture,false,false,stop);
    return image ? decode(factory,image->bytes) : nullptr;
}
}

std::optional<Source> source(std::string_view link) {
    Url url;
    if (!url.parse(link)) return std::nullopt;
    if (auto known=known_source(url)) return known;
    auto fetch=url.https();
    if (fetch.empty()) return std::nullopt;
    return Source{std::move(fetch),one_of(url.host(),image_hosts),Kind::image};
}

std::string page_image(std::string_view html,std::string_view page_url) {
    // The head only: a picture named in the body is not the page's.
    if (const auto end=std::min(find_lower(html,"</head"),find_lower(html,"<body"));end!=std::string_view::npos) html=html.substr(0,end);
    std::string best;int rank=99;
    for (std::size_t at=0;(at=html.find('<',at))!=std::string_view::npos;++at) {
        const auto rest=html.substr(at+1);
        const bool meta=find_lower(rest.substr(0,5),"meta")==0 && rest.size()>4 && std::string_view(" \t\r\n").find(rest[4])!=std::string_view::npos;
        const bool link=find_lower(rest.substr(0,5),"link")==0 && rest.size()>4 && std::string_view(" \t\r\n").find(rest[4])!=std::string_view::npos;
        if (!meta && !link) continue;
        // The tag ends at the first '>' outside quotes.
        std::size_t end=5;char quote=0;
        for (;end<rest.size();++end) {const char c=rest[end];if (quote) {if (c==quote) quote=0;} else if (c=='"' || c=='\'') quote=c;else if (c=='>') break;}
        if (end>=rest.size()) break;
        std::string key,value,rel;
        for (auto& attribute:attributes(rest.substr(5,end-5))) {
            if (attribute.name=="property" || attribute.name=="name") key=lower(attribute.value);
            else if (attribute.name=="content" || attribute.name=="href") value=std::move(attribute.value);
            else if (attribute.name=="rel") rel=lower(attribute.value);
        }
        at+=end;
        int found=99;
        if (meta) found=key=="og:image:secure_url" ? 0 : key=="og:image" || key=="og:image:url" ? 1 : key=="twitter:image" || key=="twitter:image:src" ? 2 : 99;
        else if (rel=="image_src") found=3;
        if (found<rank && !value.empty()) {best=unescaped(value);rank=found;}
        if (rank==0) break;
    }
    if (best.empty()) return {};
    Url url;
    return url.parse(best,page_url) ? url.https() : std::string{};
}

Previews::Previews() {
    static const bool ready=curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK;
    if (!ready) return;
    for (unsigned i=0;i<worker_count;++i) workers_.emplace_back([this](std::stop_token stop){run(stop);});
}
Previews::~Previews() {
    for (auto& worker:workers_) worker.request_stop();
    wake_.notify_all();
    workers_.clear();
}
Previews::Preview Previews::get(const std::string& link,const Source& source) {
    std::lock_guard lock(mutex_);
    auto [found,added]=previews_.try_emplace(link);found->second.used=frame_;
    if (added) found->second.kind=source.kind;
    if (found->second.state==State::loading) {
        // Newest first; one asked for long ago is dropped from the queue rather than fetched.
        if (const auto queued=std::find_if(queue_.begin(),queue_.end(),[&](const auto& entry){return entry.first==link;});queued!=queue_.end()) queue_.erase(queued);
        else if (!added) return found->second; // being fetched now
        queue_.emplace_front(link,source);
        while (queue_.size()>queue_limit) {previews_.erase(queue_.back().first);queue_.pop_back();}
        wake_.notify_one();
    }
    return found->second;
}
std::vector<std::string> Previews::frame(std::size_t limit) {
    std::lock_guard lock(mutex_);
    ++frame_;
    std::vector<std::string> forgotten;
    if (previews_.size()<=limit) return forgotten;
    std::vector<std::pair<std::uint64_t,std::string>> finished;
    for (const auto& [link,preview]:previews_) if (preview.state!=State::loading) finished.emplace_back(preview.used,link);
    std::sort(finished.begin(),finished.end());
    for (std::size_t i=0;i<finished.size() && previews_.size()>limit;++i) {previews_.erase(finished[i].second);forgotten.push_back(std::move(finished[i].second));}
    return forgotten;
}
void Previews::run(std::stop_token stop) {
    const bool com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
    {
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
        while (!stop.stop_requested()) {
            std::pair<std::string,Source> job;
            {
                std::unique_lock lock(mutex_);
                if (!wake_.wait(lock,stop,[&]{return !queue_.empty();})) break;
                job=std::move(queue_.front());queue_.pop_front();
            }
            std::shared_ptr<const texture::Image> image;
            try {image=load(factory.Get(),job.second,stop);} catch (...) {image.reset();}
            std::lock_guard lock(mutex_);
            if (const auto found=previews_.find(job.first);found!=previews_.end() && found->second.state==State::loading) {
                found->second.image=std::move(image);found->second.state=found->second.image ? State::ready : State::none;
            }
        }
    }
    if (com) CoUninitialize();
}
}
