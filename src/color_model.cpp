#include "color_model.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <vector>

namespace prism::color {
namespace {
constexpr float undefined=1e-6f;
float unit(float value) {return std::isfinite(value)?std::clamp(value,0.f,1.f):0.f;}
float degrees(float value) {return std::isfinite(value)?std::clamp(value,0.f,360.f):0.f;}
// Shared by HSV and HSL: the fully saturated colour of a hue, scaled to chroma `c` and lifted by `m`.
Rgb from_chroma(float hue,float c,float m) {
    const float h=std::fmod(degrees(hue),360.f)/60.f,x=c*(1.f-std::abs(std::fmod(h,2.f)-1.f));
    Rgb rgb{};
    switch(int(h)) {
    case 0: rgb={c,x,0};break; case 1: rgb={x,c,0};break; case 2: rgb={0,c,x};break;
    case 3: rgb={0,x,c};break; case 4: rgb={x,0,c};break; default: rgb={c,0,x};break;
    }
    return clamp({rgb.r+m,rgb.g+m,rgb.b+m});
}
std::string_view trim(std::string_view text) {
    const auto first=text.find_first_not_of(" \t\r\n");if(first==text.npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);
}
std::vector<std::string_view> split(std::string_view text,char separator) {
    std::vector<std::string_view> parts;
    for(;;){const auto at=text.find(separator);parts.push_back(trim(text.substr(0,at)));if(at==text.npos)return parts;text.remove_prefix(at+1);}
}
int hex_digit(char c) {
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='f')return c-'a'+10;
    if(c>='A' && c<='F')return c-'A'+10;
    return -1;
}
}

Rgb clamp(const Rgb& rgb) {return {unit(rgb.r),unit(rgb.g),unit(rgb.b)};}
Rgb from_hsv(const Hsv& hsv) {const float v=unit(hsv.v),c=v*unit(hsv.s);return from_chroma(hsv.h,c,v-c);}
Rgb from_hsl(const Hsl& hsl) {const float l=unit(hsl.l),c=(1.f-std::abs(2.f*l-1.f))*unit(hsl.s);return from_chroma(hsl.h,c,l-c*.5f);}
Rgb from_bytes(int r,int g,int b) {return clamp({float(r)/255.f,float(g)/255.f,float(b)/255.f});}
std::array<int,3> bytes(const Rgb& rgb) {
    const auto c=clamp(rgb);const auto byte=[](float v){return int(std::lround(v*255.f));};
    return {byte(c.r),byte(c.g),byte(c.b)};
}
float luminance(const Rgb& rgb) {
    const auto linear=[](float v){v=unit(v);return v<=.04045f?v/12.92f:std::pow((v+.055f)/1.055f,2.4f);};
    return .2126f*linear(rgb.r)+.7152f*linear(rgb.g)+.0722f*linear(rgb.b);
}

Hsv State::hsv() const {return {hue_,hsv_saturation_,std::max({rgb_.r,rgb_.g,rgb_.b})};}
Hsl State::hsl() const {return {hue_,hsl_saturation_,(std::max({rgb_.r,rgb_.g,rgb_.b})+std::min({rgb_.r,rgb_.g,rgb_.b}))*.5f};}
void State::set_rgb(const Rgb& rgb) {rgb_=clamp(rgb);learn(true,true,true);}
void State::set_hsv(const Hsv& hsv) {
    rgb_=from_hsv(hsv);hue_=degrees(hsv.h);hsv_saturation_=unit(hsv.s);learn(false,false,true);
}
void State::set_hsl(const Hsl& hsl) {
    rgb_=from_hsl(hsl);hue_=degrees(hsl.h);hsl_saturation_=unit(hsl.s);learn(false,true,false);
}
void State::learn(bool hue,bool hsv_saturation,bool hsl_saturation) {
    const float high=std::max({rgb_.r,rgb_.g,rgb_.b}),low=std::min({rgb_.r,rgb_.g,rgb_.b}),c=high-low,l=(high+low)*.5f;
    if(hue && c>undefined) {
        float h=high==rgb_.r?std::fmod((rgb_.g-rgb_.b)/c,6.f):high==rgb_.g?(rgb_.b-rgb_.r)/c+2.f:(rgb_.r-rgb_.g)/c+4.f;
        if(h<0)h+=6.f;
        hue_=degrees(h*60.f);
    }
    if(hsv_saturation && high>undefined)hsv_saturation_=unit(c/high);
    if(hsl_saturation && l>undefined && l<1.f-undefined)hsl_saturation_=unit(c/(1.f-std::abs(2.f*l-1.f)));
}

std::string format_hex(const Rgb& rgb) {const auto b=bytes(rgb);return std::format("#{:02X}{:02X}{:02X}",b[0],b[1],b[2]);}
std::string format_bytes(const Rgb& rgb) {const auto b=bytes(rgb);return std::format("{}, {}, {}",b[0],b[1],b[2]);}
std::string format_unit(float value) {return std::format("{:.3f}",unit(value));}
std::string format_normalized(const Rgb& rgb) {return format_unit(rgb.r)+", "+format_unit(rgb.g)+", "+format_unit(rgb.b);}
std::string format_vector(const Rgb& rgb) {return "<"+format_normalized(rgb)+">";}

std::optional<float> parse_number(std::string_view text,float low,float high) {
    text=trim(text);if(text.starts_with('+'))text.remove_prefix(1);
    if(text.empty())return {};
    float value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || !std::isfinite(value) || value<low || value>high)return {};
    return value;
}
std::optional<int> parse_byte(std::string_view text) {
    text=trim(text);if(text.starts_with('+'))text.remove_prefix(1);
    int value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(text.empty() || parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || value<0 || value>255)return {};
    return value;
}
std::optional<Rgb> parse_hex(std::string_view text) {
    text=trim(text);
    if(text.starts_with('#'))text.remove_prefix(1);else if(text.starts_with("0x") || text.starts_with("0X"))text.remove_prefix(2);
    if(text.size()!=3 && text.size()!=6)return {};
    int digits[6]{};
    for(std::size_t i=0;i<text.size();++i)if((digits[i]=hex_digit(text[i]))<0)return {};
    if(text.size()==3)return from_bytes(digits[0]*17,digits[1]*17,digits[2]*17);
    return from_bytes(digits[0]*16+digits[1],digits[2]*16+digits[3],digits[4]*16+digits[5]);
}
std::optional<Rgb> parse_vector(std::string_view text) {
    text=trim(text);
    if(text.starts_with('<')!=text.ends_with('>') || text=="<")return {};
    if(text.starts_with('<'))text=text.substr(1,text.size()-2);
    const auto parts=split(text,',');if(parts.size()!=3)return {};
    float c[3]{};
    for(int i=0;i<3;++i){const auto value=parse_number(parts[i],0,1);if(!value)return {};c[i]=*value;}
    return Rgb{c[0],c[1],c[2]};
}
std::optional<Rgb> parse_any(std::string_view text) {
    text=trim(text);
    if(text.find(',')==text.npos)return parse_hex(text);
    if(text.starts_with('<'))return parse_vector(text);
    const auto parts=split(text,',');if(parts.size()!=3)return {};
    bool whole=true;int b[3]{};
    for(int i=0;i<3 && whole;++i){const auto value=parse_byte(parts[i]);whole=bool(value);if(value)b[i]=*value;}
    if(whole && (b[0]>1 || b[1]>1 || b[2]>1))return from_bytes(b[0],b[1],b[2]);
    return parse_vector(text);
}
}
