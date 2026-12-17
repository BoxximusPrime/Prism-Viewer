#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "session_xml.h"
#include <windows.h>
#include <objbase.h>
#include <xmllite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <span>

namespace prism::session {
std::optional<std::vector<std::uint8_t>> decode_base64(std::string_view text,std::size_t limit) {
    std::string compact; compact.reserve(text.size());
    for (char c:text) {
        if (c==' ' || c=='\r' || c=='\n' || c=='\t') continue;
        compact.push_back(c);
    }
    if (compact.empty() || compact.size()%4 || compact.size()/4*3>limit+2) return std::nullopt;
    const auto digit=[](char c)->int {
        if (c>='A' && c<='Z') return c-'A'; if (c>='a' && c<='z') return c-'a'+26;
        if (c>='0' && c<='9') return c-'0'+52; if (c=='+') return 62; if (c=='/') return 63; return -1;
    };
    std::vector<std::uint8_t> out; out.reserve(compact.size()/4*3);
    for (std::size_t i=0;i<compact.size();i+=4) {
        const bool last=i+4==compact.size(), p2=compact[i+2]=='=', p3=compact[i+3]=='=';
        const int a=digit(compact[i]), b=digit(compact[i+1]), c=p2 ? 0 : digit(compact[i+2]), d=p3 ? 0 : digit(compact[i+3]);
        if (a<0 || b<0 || c<0 || d<0 || ((p2 || p3) && !last) || (p2 && !p3) ||
            (p2 && (b&15)) || (p3 && !p2 && (c&3))) return std::nullopt;
        const unsigned n=(unsigned(a)<<18)|(unsigned(b)<<12)|(unsigned(c)<<6)|unsigned(d);
        out.push_back(std::uint8_t(n>>16)); if (!p2) out.push_back(std::uint8_t(n>>8)); if (!p3) out.push_back(std::uint8_t(n));
    }
    return out.size()<=limit ? std::optional(std::move(out)) : std::nullopt;
}
namespace {
constexpr std::size_t max_xml = 2 * 1024 * 1024, max_text = 256 * 1024,max_nodes = 16384, max_depth = 32;

struct Memory {
    HGLOBAL handle = nullptr;
    std::size_t size = 0;
    ~Memory() {
        if (handle) {
            if (void* data = GlobalLock(handle)) { SecureZeroMemory(data,size); GlobalUnlock(handle); }
            GlobalFree(handle);
        }
    }
};

struct WipeString {
    std::string& value;
    ~WipeString() { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); }
};

struct Node {
    std::string name, text;
    std::vector<Node> children;
    Node() = default;
    Node(Node&&) noexcept = default;
    Node& operator=(Node&&) noexcept = default;
    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;
    ~Node() { if (!text.empty()) SecureZeroMemory(text.data(),text.size()); }
};

std::optional<std::string> utf8(const wchar_t* text, unsigned length,std::size_t limit=max_text)
{
    if (!length) return std::string{};
    if (length > limit) return std::nullopt;
    const int count = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,int(length),nullptr,0,nullptr,nullptr);
    if (count <= 0 || std::size_t(count) > limit) return std::nullopt;
    std::string result(std::size_t(count),'\0');
    if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,int(length),result.data(),count,nullptr,nullptr) != count) return std::nullopt;
    return result;
}

std::optional<Node> read_xml(std::string_view input, bool llsd = false, bool inventory = false)
{
    if (input.empty() || input.size() > (inventory ? 16*1024*1024 : max_xml)) return std::nullopt;
    Memory memory{GlobalAlloc(GMEM_MOVEABLE,input.size()),input.size()};
    if (!memory.handle) return std::nullopt;
    void* data = GlobalLock(memory.handle);
    if (!data) return std::nullopt;
    std::copy(input.begin(),input.end(),static_cast<char*>(data));
    GlobalUnlock(memory.handle);
    Microsoft::WRL::ComPtr<IStream> stream;
    Microsoft::WRL::ComPtr<IXmlReader> reader;
    if (FAILED(CreateStreamOnHGlobal(memory.handle,FALSE,&stream)) ||
        FAILED(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(reader.GetAddressOf()),nullptr)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth,max_depth)) || FAILED(reader->SetInput(stream.Get()))) return std::nullopt;
    Node root;
    std::vector<Node*> stack;
    std::size_t nodes = 0;
    bool have_root = false;
    XmlNodeType type{};
    HRESULT result = S_OK;
    while ((result = reader->Read(&type)) == S_OK) {
        if (type == XmlNodeType_Element) {
            if (++nodes > (inventory ? 1000000 : max_nodes) || stack.size() >= max_depth) return std::nullopt;
            const wchar_t* name = nullptr; UINT length = 0;
            if (FAILED(reader->GetLocalName(&name,&length))) return std::nullopt;
            auto converted = utf8(name,length);
            if (!converted || converted->empty() || converted->size() > 128) return std::nullopt;
            UINT attributes = 0;
            if (FAILED(reader->GetAttributeCount(&attributes))) return std::nullopt;
            if (attributes) {
                if (!llsd || *converted != "binary" || attributes != 1 || FAILED(reader->MoveToFirstAttribute())) return std::nullopt;
                const wchar_t* attribute = nullptr; const wchar_t* value = nullptr; UINT attribute_size = 0, value_size = 0;
                if (FAILED(reader->GetLocalName(&attribute,&attribute_size)) || FAILED(reader->GetValue(&value,&value_size)) ||
                    std::wstring_view(attribute,attribute_size) != L"encoding" || std::wstring_view(value,value_size) != L"base64" ||
                    FAILED(reader->MoveToElement())) return std::nullopt;
            }
            Node* node;
            if (stack.empty()) {
                if (have_root) return std::nullopt;
                have_root = true; node = &root;
            } else {
                stack.back()->children.emplace_back(); node = &stack.back()->children.back();
            }
            node->name = std::move(*converted);
            if (!reader->IsEmptyElement()) stack.push_back(node);
        } else if (type == XmlNodeType_EndElement) {
            if (stack.empty()) return std::nullopt;
            stack.pop_back();
        } else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace) {
            const wchar_t* text = nullptr; UINT length = 0;
            if (FAILED(reader->GetValue(&text,&length))) return std::nullopt;
            const auto limit = !stack.empty() && stack.back()->name=="binary" ? 96*1024u : max_text;
            auto converted = utf8(text,length,limit);
            if (!converted) return std::nullopt;
            if (stack.empty()) {
                if (std::any_of(converted->begin(),converted->end(),[](unsigned char c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; })) return std::nullopt;
            } else {
                if (converted->size() > limit - stack.back()->text.size()) return std::nullopt;
                stack.back()->text += *converted;
                if (!converted->empty()) SecureZeroMemory(converted->data(),converted->size());
            }
        } else if (type != XmlNodeType_XmlDeclaration && type != XmlNodeType_Comment) return std::nullopt;
    }
    if (result != S_FALSE || !have_root || !stack.empty()) return std::nullopt;
    return root;
}

bool whitespace(std::string_view value)
{
    return std::all_of(value.begin(),value.end(),[](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
}

std::string_view trim(std::string_view value)
{
    while (!value.empty() && whitespace(value.substr(0,1))) value.remove_prefix(1);
    while (!value.empty() && whitespace(value.substr(value.size()-1))) value.remove_suffix(1);
    return value;
}

std::optional<Value> parse_value(const Node& node, unsigned depth)
{
    if (node.name != "value" || depth > max_depth) return std::nullopt;
    if (node.children.empty()) return Value(Value::Data(node.text));
    if (node.children.size() != 1 || !whitespace(node.text)) return std::nullopt;
    const auto& typed = node.children.front();
    if (typed.name == "string" || typed.name == "base64" || typed.name == "dateTime.iso8601") {
        if (!typed.children.empty()) return std::nullopt;
        return Value(Value::Data(typed.text));
    }
    if (typed.name == "int" || typed.name == "i4" || typed.name == "i8") {
        const auto text = trim(typed.text);
        std::int64_t number = 0;
        const auto [end,error] = std::from_chars(text.data(),text.data()+text.size(),number);
        if (!typed.children.empty() || text.empty() || error != std::errc{} || end != text.data()+text.size()) return std::nullopt;
        return Value(Value::Data(number));
    }
    if (typed.name == "boolean") {
        const auto text = trim(typed.text);
        if (!typed.children.empty() || (text != "0" && text != "1")) return std::nullopt;
        return Value(Value::Data(text == "1"));
    }
    if (typed.name == "double") {
        const auto text = trim(typed.text);
        double number = 0;
        const auto [end,error] = std::from_chars(text.data(),text.data()+text.size(),number);
        if (!typed.children.empty() || text.empty() || error != std::errc{} || end != text.data()+text.size() || !std::isfinite(number)) return std::nullopt;
        return Value(Value::Data(number));
    }
    if (typed.name == "array") {
        if (!whitespace(typed.text) || typed.children.size() != 1 || typed.children[0].name != "data" || !whitespace(typed.children[0].text) ||
            typed.children[0].children.size() > 100000) return std::nullopt;
        Value::Array values;
        for (const auto& item : typed.children[0].children) {
            auto value = parse_value(item,depth+1);
            if (!value) return std::nullopt;
            values.push_back(std::move(*value));
        }
        return Value(Value::Data(std::move(values)));
    }
    if (typed.name == "struct") {
        if (!whitespace(typed.text) || typed.children.size() > 4096) return std::nullopt;
        Value::Object values;
        for (const auto& member : typed.children) {
            if (member.name != "member" || !whitespace(member.text) || member.children.size() != 2 ||
                member.children[0].name != "name" || !member.children[0].children.empty() || member.children[0].text.empty() ||
                member.children[0].text.size() > 256) return std::nullopt;
            auto value = parse_value(member.children[1],depth+1);
            if (!value || !values.emplace(member.children[0].text,std::move(*value)).second) return std::nullopt;
        }
        return Value(Value::Data(std::move(values)));
    }
    return std::nullopt;
}

bool append_escaped(std::string& output, std::string_view text)
{
    if (text.size() > max_text || text.find("\xef\xbf\xbe") != std::string_view::npos ||
        text.find("\xef\xbf\xbf") != std::string_view::npos ||
        (!text.empty() && MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0) <= 0)) return false;
    for (unsigned char c : text) {
        switch (c) {
            case '&': output += "&amp;"; break;
            case '<': output += "&lt;"; break;
            case '>': output += "&gt;"; break;
            case '\"': output += "&quot;"; break;
            case '\'': output += "&apos;"; break;
            default:
                if (c < 32 && c != '\t' && c != '\n' && c != '\r') return false;
                output.push_back(char(c));
        }
        if (output.size() > max_xml) return false;
    }
    return true;
}

bool append_value(std::string& output, const Value& value, unsigned depth)
{
    if (depth > max_depth) return false;
    output += "<value>";
    if (const auto* text = std::get_if<std::string>(&value.data)) {
        output += "<string>";
        if (!append_escaped(output,*text)) return false;
        output += "</string>";
    } else if (const auto* number = std::get_if<std::int64_t>(&value.data)) {
        output += "<int>" + std::to_string(*number) + "</int>";
    } else if (const auto* boolean = std::get_if<bool>(&value.data)) {
        output += *boolean ? "<boolean>1</boolean>" : "<boolean>0</boolean>";
    } else if (const auto* number = std::get_if<double>(&value.data)) {
        if (!std::isfinite(*number)) return false;
        std::array<char,64> buffer{};
        const auto [end,error] = std::to_chars(buffer.data(),buffer.data()+buffer.size(),*number,std::chars_format::general,
                                               std::numeric_limits<double>::max_digits10);
        if (error != std::errc{}) return false;
        output += "<double>";
        output.append(buffer.data(),end);
        output += "</double>";
    } else if (const auto* array = std::get_if<Value::Array>(&value.data)) {
        if (array->size() > 4096) return false;
        output += "<array><data>";
        for (const auto& item : *array) if (!append_value(output,item,depth+1)) return false;
        output += "</data></array>";
    } else if (const auto* map = std::get_if<Value::Object>(&value.data)) {
        const auto& object = *map;
        if (object.size() > 4096) return false;
        output += "<struct>";
        for (const auto& [name,item] : object) {
            if (name.empty() || name.size() > 256) return false;
            output += "<member><name>";
            if (!append_escaped(output,name)) return false;
            output += "</name>";
            if (!append_value(output,item,depth+1)) return false;
            output += "</member>";
        }
        output += "</struct>";
    } else return false;
    output += "</value>";
    return output.size() <= max_xml;
}
}

Value::~Value()
{
    if (auto* text = std::get_if<std::string>(&data); text && !text->empty()) SecureZeroMemory(text->data(),text->size());
}

std::optional<XmlResponse> parse_xmlrpc_response(std::string_view xml)
{
    auto root = read_xml(xml,false,true);
    if (!root || root->name != "methodResponse" || !whitespace(root->text) || root->children.size() != 1) return std::nullopt;
    const auto& envelope = root->children[0];
    const Node* value = nullptr;
    bool fault = false;
    if (envelope.name == "fault" && whitespace(envelope.text) && envelope.children.size() == 1) {
        fault = true; value = &envelope.children[0];
    } else if (envelope.name == "params" && whitespace(envelope.text) && envelope.children.size() == 1 &&
               envelope.children[0].name == "param" && whitespace(envelope.children[0].text) && envelope.children[0].children.size() == 1) {
        value = &envelope.children[0].children[0];
    } else return std::nullopt;
    auto parsed = parse_value(*value,0);
    if (!parsed) return std::nullopt;
    return XmlResponse{fault,std::move(*parsed)};
}

std::optional<std::string> make_xmlrpc_call(std::string_view method, const Value::Object& parameters)
{
    if (method.empty() || method.size() > 128 || !std::all_of(method.begin(),method.end(),[](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
    })) return std::nullopt;
    std::string output = "<?xml version=\"1.0\"?><methodCall><methodName>";
    WipeString wipe{output};
    output.append(method);
    output += "</methodName><params><param><value><struct>";
    if (parameters.size() > 4096) return std::nullopt;
    for (const auto& [name,value] : parameters) {
        if (name.empty() || name.size() > 256) return std::nullopt;
        output += "<member><name>";
        if (!append_escaped(output,name)) return std::nullopt;
        output += "</name>";
        if (!append_value(output,value,1)) return std::nullopt;
        output += "</member>";
    }
    output += "</struct></value></param></params></methodCall>";
    if (output.size() > max_xml) return std::nullopt;
    return std::optional<std::string>(std::move(output));
}

namespace {
std::optional<Value> parse_llsd_value(const Node& node, unsigned depth,bool inventory = false)
{
    if (depth > max_depth) return std::nullopt;
    if (node.name == "map") {
        if (!whitespace(node.text) || node.children.size() % 2 || node.children.size() > (inventory ? 200000 : 8192)) return std::nullopt;
        Value::Object values;
        for (std::size_t i = 0; i < node.children.size(); i += 2) {
            const auto& key = node.children[i];
            if (key.name != "key" || !key.children.empty() || key.text.empty() || key.text.size() > 256) return std::nullopt;
            auto value = parse_llsd_value(node.children[i+1],depth+1,inventory);
            if (!value || !values.emplace(key.text,std::move(*value)).second) return std::nullopt;
        }
        return Value(Value::Data(std::move(values)));
    }
    if (node.name == "array") {
        if (!whitespace(node.text) || node.children.size() > (inventory ? 100000 : 4096)) return std::nullopt;
        Value::Array values;
        for (const auto& child : node.children) {
            auto value = parse_llsd_value(child,depth+1,inventory);
            if (!value) return std::nullopt;
            values.push_back(std::move(*value));
        }
        return Value(Value::Data(std::move(values)));
    }
    if (!node.children.empty()) return std::nullopt;
    if (node.name == "undef") {
        if (!whitespace(node.text)) return std::nullopt;
        return Value(Value::Data(std::monostate{}));
    }
    if (node.name == "string" || node.name == "uuid" || node.name == "uri" || node.name == "date" || node.name == "binary")
        return Value(Value::Data(node.text));
    const auto value = trim(node.text);
    if (node.name == "boolean") {
        if (value.empty() || value == "0" || value == "false") return Value(Value::Data(false));
        if (value == "1" || value == "true") return Value(Value::Data(true));
        return std::nullopt;
    }
    if (node.name == "integer") {
        std::int64_t result = 0;
        if (value.empty()) return Value(Value::Data(result));
        const auto [end,error] = std::from_chars(value.data(),value.data()+value.size(),result);
        if (error != std::errc{} || end != value.data()+value.size()) return std::nullopt;
        return Value(Value::Data(result));
    }
    if (node.name == "real") {
        double result = 0;
        if (value.empty()) return Value(Value::Data(result));
        const auto [end,error] = std::from_chars(value.data(),value.data()+value.size(),result);
        if (error != std::errc{} || end != value.data()+value.size() || !std::isfinite(result)) return std::nullopt;
        return Value(Value::Data(result));
    }
    return std::nullopt;
}
}

std::optional<Value> parse_llsd(std::string_view xml)
{
    auto root = read_xml(xml,true);
    if (!root || root->name != "llsd" || !whitespace(root->text) || root->children.size() != 1) return std::nullopt;
    return parse_llsd_value(root->children[0],0);
}

std::optional<Value> parse_inventory_llsd(std::string_view xml)
{
    auto root=read_xml(xml,true,true);
    if (!root || root->name!="llsd" || !whitespace(root->text) || root->children.size()!=1) return std::nullopt;
    return parse_llsd_value(root->children[0],0,true);
}

std::optional<std::string> make_event_queue_request(const Value* acknowledgement, bool done)
{
    std::string output = "<llsd><map><key>ack</key>";
    WipeString wipe{output};
    if (!acknowledgement || std::holds_alternative<std::monostate>(acknowledgement->data)) output += "<undef/>";
    else if (const auto* number = std::get_if<std::int64_t>(&acknowledgement->data)) output += "<integer>" + std::to_string(*number) + "</integer>";
    else if (const auto* text = std::get_if<std::string>(&acknowledgement->data)) {
        output += "<string>";
        if (!append_escaped(output,*text)) return std::nullopt;
        output += "</string>";
    } else return std::nullopt;
    output += done ? "<key>done</key><boolean>true</boolean></map></llsd>" :
                     "<key>done</key><boolean>false</boolean></map></llsd>";
    return std::optional<std::string>(std::move(output));
}

}
