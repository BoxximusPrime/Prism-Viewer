#include "avatar_definition.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <deque>
#include <set>
#include <stdexcept>

namespace prism::avatar {
namespace {
using namespace DirectX;
constexpr std::size_t xml_limit=4*1024*1024, node_limit=8192, depth_limit=64;
[[noreturn]] void invalid(const char* why) { throw std::runtime_error(why); }
void require(bool condition,const char* why) { if (!condition) invalid(why); }
bool whitespace(std::string_view s) { return s.find_first_not_of(" \t\r\n")==s.npos; }
struct Node {
    std::string name;
    std::map<std::string,std::string,std::less<>> attributes;
    std::vector<Node> children;
    std::string_view attr(std::string_view key,std::string_view fallback={}) const {
        const auto it=attributes.find(key); return it==attributes.end() ? fallback : it->second;
    }
    bool has(std::string_view key) const { return attributes.contains(key); }
};
std::string ascii(const wchar_t* value,UINT length) {
    require(length<=512,"Avatar XML token too long");
    std::string result; result.reserve(length);
    for (UINT i=0;i<length;++i) {
        require(value[i]>0 && value[i]<128,"Non-ASCII avatar XML token"); result.push_back(char(value[i]));
    }
    return result;
}
Node xml(std::string_view bytes) {
    require(!bytes.empty() && bytes.size()<=xml_limit,"Avatar XML size invalid");
    Microsoft::WRL::ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()),UINT(bytes.size())));
    Microsoft::WRL::ComPtr<IXmlReader> reader;
    require(stream && SUCCEEDED(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(reader.GetAddressOf()),nullptr)) &&
            SUCCEEDED(reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit)) &&
            SUCCEEDED(reader->SetProperty(XmlReaderProperty_MaxElementDepth,depth_limit)) &&
            SUCCEEDED(reader->SetInput(stream.Get())),"Cannot initialize avatar XML reader");
    Node root; std::vector<Node*> stack; std::size_t count=0; bool found=false;
    XmlNodeType type{}; HRESULT hr;
    while ((hr=reader->Read(&type))==S_OK) {
        if (type==XmlNodeType_Element) {
            require(++count<=node_limit && stack.size()<depth_limit,"Avatar XML nesting/count limit");
            Node* current;
            if (stack.empty()) { require(!found,"Multiple avatar XML roots"); found=true; current=&root; }
            else { stack.back()->children.emplace_back(); current=&stack.back()->children.back(); }
            const wchar_t* value=nullptr; UINT length=0;
            require(SUCCEEDED(reader->GetQualifiedName(&value,&length)),"Avatar XML name missing");
            current->name=ascii(value,length);
            require(!current->name.empty() && current->name.find(':')==std::string::npos,"Avatar XML namespace unsupported");
            UINT attributes=0; require(SUCCEEDED(reader->GetAttributeCount(&attributes)) && attributes<=32,"Avatar XML attributes limit");
            if (attributes) {
                require(reader->MoveToFirstAttribute()==S_OK,"Avatar XML attribute missing");
                for (UINT i=0;i<attributes;++i) {
                    require(SUCCEEDED(reader->GetQualifiedName(&value,&length)),"Avatar XML attribute name missing");
                    auto key=ascii(value,length);
                    require(key.find(':')==std::string::npos && key!="xmlns","Avatar XML namespace unsupported");
                    require(SUCCEEDED(reader->GetValue(&value,&length)),"Avatar XML attribute value missing");
                    require(current->attributes.emplace(std::move(key),ascii(value,length)).second,"Duplicate avatar XML attribute");
                    if (i+1<attributes) require(reader->MoveToNextAttribute()==S_OK,"Avatar XML attribute missing");
                }
                require(reader->MoveToElement()==S_OK,"Avatar XML element missing");
            }
            if (!reader->IsEmptyElement()) stack.push_back(current);
        } else if (type==XmlNodeType_EndElement) {
            require(!stack.empty(),"Avatar XML end mismatch"); stack.pop_back();
        } else if (type==XmlNodeType_Text || type==XmlNodeType_Whitespace) {
            const wchar_t* value=nullptr; UINT length=0;
            require(SUCCEEDED(reader->GetValue(&value,&length)),"Avatar XML text missing");
            for (UINT i=0;i<length;++i) require(value[i]==L' ' || value[i]==L'\r' || value[i]==L'\n' || value[i]==L'\t',"Unexpected avatar XML text");
        } else require(type==XmlNodeType_Comment || type==XmlNodeType_XmlDeclaration,"Unsupported avatar XML node");
    }
    require(hr==S_FALSE && found && stack.empty(),"Malformed avatar XML"); return root;
}
template<class T> T number(std::string_view text) {
    while (!text.empty() && whitespace(text.substr(0,1))) text.remove_prefix(1);
    while (!text.empty() && whitespace(text.substr(text.size()-1))) text.remove_suffix(1);
    if (!text.empty() && text.front()=='+') text.remove_prefix(1);
    require(!text.empty(),"Missing avatar numeric value");
    T result{}; const auto parsed=std::from_chars(text.data(),text.data()+text.size(),result);
    require(parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && std::isfinite(double(result)),"Invalid avatar numeric value");
    return result;
}
float scalar(const Node& node,std::string_view key,float fallback) {
    const auto value=node.has(key) ? number<float>(node.attr(key)) : fallback;
    require(std::abs(value)<=65536,"Avatar numeric value out of range"); return value;
}
XMFLOAT3 vector(std::string_view text) {
    float values[3]{};
    for (float& v:values) {
        const auto start=text.find_first_not_of(" \t\r\n"); require(start!=text.npos,"Avatar vector incomplete"); text.remove_prefix(start);
        const auto end=text.find_first_of(" \t\r\n"); v=number<float>(text.substr(0,end));
        require(std::abs(v)<=65536,"Avatar vector out of range");
        text=end==text.npos ? std::string_view{} : text.substr(end);
    }
    require(whitespace(text),"Avatar vector has trailing values"); return {values[0],values[1],values[2]};
}
bool boolean(const Node& n,std::string_view key,bool fallback=false) {
    if (!n.has(key)) return fallback;
    const auto s=n.attr(key); require(s=="true" || s=="false" || s=="0" || s=="1","Invalid avatar boolean");
    return s=="true" || s=="1";
}
std::string name(std::string_view s) {
    require(!s.empty() && s.size()<=128 && std::all_of(s.begin(),s.end(),[](unsigned char c){return c>=32 && c<127;}),"Invalid avatar name");
    return std::string(s);
}
std::string filename(std::string_view s) {
    if (s.empty()) return {};
    require(s!="." && s!=".." && s.find_first_of("/\\:")==s.npos,"Avatar content path must be a filename"); return name(s);
}
XMFLOAT4 euler(XMFLOAT3 degrees,bool attachment=false) {
    const auto x=XMMatrixRotationX(XMConvertToRadians(degrees.x));
    const auto y=XMMatrixRotationY(XMConvertToRadians(degrees.y));
    const auto z=XMMatrixRotationZ(XMConvertToRadians(degrees.z));
    XMFLOAT4 result;
    // Skeleton XML uses Maya XYZ; attachment Euler attributes use legacy ZYX.
    XMStoreFloat4(&result,XMQuaternionNormalize(XMQuaternionRotationMatrix(attachment ? z*y*x : x*y*z)));
    return result;
}
void register_name(SkeletonDefinition& result,std::string_view value,std::uint16_t index) {
    require(result.names.emplace(name(value),index).second,"Duplicate avatar joint/alias");
}
void bone(SkeletonDefinition& result,const Node& node,std::uint16_t parent) {
    require(node.name=="bone" || node.name=="collision_volume","Unknown skeleton child");
    require(result.joints.size()<definition_joint_limit,"Avatar joint limit");
    const auto index=std::uint16_t(result.joints.size()); JointDefinition j;
    j.name=name(node.attr("name")); j.parent=parent; j.volume=node.name=="collision_volume";
    j.rest.position=vector(node.attr("pos")); j.rest.scale=vector(node.attr("scale")); j.rest.rotation=euler(vector(node.attr("rot")));
    require(j.rest.scale.x>0 && j.rest.scale.y>0 && j.rest.scale.z>0,"Nonpositive skeleton scale");
    if (!j.volume) j.pivot=vector(node.attr("pivot"));
    if (node.has("end")) j.end=vector(node.attr("end"));
    require(node.attr("support","base")=="base" || node.attr("support")=="extended","Unknown skeleton support");
    j.extended=node.attr("support")=="extended";
    register_name(result,j.name,index);
    auto aliases=node.attr("aliases"); unsigned alias_count=0;
    while (!whitespace(aliases)) {
        require(++alias_count<=16,"Skeleton alias limit"); aliases.remove_prefix(aliases.find_first_not_of(" \t\r\n"));
        const auto end=aliases.find_first_of(" \t\r\n"); register_name(result,aliases.substr(0,end),index);
        aliases=end==aliases.npos ? std::string_view{} : aliases.substr(end);
    }
    result.joints.push_back(std::move(j));
    require(!result.joints[index].volume || node.children.empty(),"Collision volume cannot parent bones");
    for (const auto& child:node.children) bone(result,child,index);
}
std::uint16_t joint(const SkeletonDefinition& skeleton,std::string_view key) {
    const auto result=skeleton.find(key); require(result!=no_joint,"Unknown avatar joint"); return result;
}
void parameter(AvatarDefinition& out,const Node& n,int mesh) {
    require(out.parameters.size()<definition_parameter_limit,"Avatar parameter limit");
    VisualParameter p; p.id=number<unsigned>(n.attr("id")); p.group=number<unsigned>(n.attr("group","0"));
    require(p.id<=1000000 && p.group<=3,"Avatar parameter identity out of range"); p.name=name(n.attr("name"));
    p.minimum=scalar(n,"value_min",0); p.maximum=scalar(n,"value_max",1);
    require(p.minimum<p.maximum,"Avatar parameter range empty");
    p.initial=std::clamp(scalar(n,"value_default",0),p.minimum,p.maximum); p.mesh=mesh;
    const auto sex=n.attr("sex","both"); require(sex=="both" || sex=="male" || sex=="female","Invalid avatar parameter sex");
    p.sex=sex=="both" ? 3u : sex=="male" ? 2u : 1u;
    const auto text=[&](std::string_view key){return n.attr(key).empty() ? std::string{} : name(n.attr(key));};
    p.wearable=text("wearable");p.edit_group=text("edit_group");p.label=text("label");p.label_min=text("label_min");p.label_max=text("label_max");
    p.edit_order=scalar(n,"edit_group_order",0);p.camera_distance=scalar(n,"camera_distance",.5f);
    p.camera_angle=scalar(n,"camera_angle",0);p.camera_elevation=scalar(n,"camera_elevation",0);
    const auto index=unsigned(out.parameters.size());
    const auto [it,added]=out.parameter_ids.emplace(p.id,index); p.master=it->second;
    require(added!=boolean(n,"shared"),"Duplicate/unresolved shared avatar parameter");
    if (!added) require(out.parameters[p.master].name==p.name && out.parameters[p.master].group==p.group,"Shared parameter identity mismatch");
    require(n.children.size()<=1,"Multiple avatar parameter kinds");
    std::map<std::uint16_t,JointDelta> deltas;
    for (const auto& kind:n.children) {
        if (kind.name=="param_skeleton") {
            for (const auto& b:kind.children) {
                require(b.name=="bone","Unknown skeleton parameter effect"); const auto id=joint(out.skeleton,b.attr("name"));
                auto& d=deltas[id]; d.joint=id; d.scale=vector(b.attr("scale"));
                if (b.has("offset")) d.offset=vector(b.attr("offset"));
                for (unsigned child=0;child<out.skeleton.joints.size();++child) {
                    const auto& j=out.skeleton.joints[child];
                    if (j.parent!=id || !j.volume) continue;
                    auto& inherited=deltas[std::uint16_t(child)]; inherited.joint=std::uint16_t(child);
                    XMStoreFloat3(&inherited.scale,XMVectorMultiply(XMLoadFloat3(&j.rest.scale),XMLoadFloat3(&d.scale)));
                }
            }
        } else if (kind.name=="param_morph") {
            require(mesh>=0,"Morph without system mesh"); p.morph=true;
            for (const auto& v:kind.children) {
                require(v.name=="volume_morph","Unknown morph joint effect"); const auto id=joint(out.skeleton,v.attr("name"));
                require(out.skeleton.joints[id].volume,"Morph volume names a bone");
                auto& d=deltas[id]; require(d.joint==no_joint,"Duplicate volume morph"); d.joint=id;
                d.scale=vector(v.attr("scale","0 0 0")); d.offset=vector(v.attr("pos","0 0 0"));
            }
        } else if (kind.name=="param_driver") {
            require(added,"Shared parameter cannot be a driver"); std::set<unsigned> targets;
            for (const auto& v:kind.children) {
                require(v.name=="driven","Unknown driver effect"); DrivenParameter d;
                d.target=number<unsigned>(v.attr("id")); require(targets.insert(d.target).second,"Duplicate driven target");
                d.min1=scalar(v,"min1",p.minimum); d.max1=scalar(v,"max1",p.maximum);
                d.max2=scalar(v,"max2",p.maximum); d.min2=scalar(v,"min2",p.maximum);
                require(d.min1<=d.max1 && d.max1<=d.max2 && d.max2<=d.min2,"Invalid driver ramp"); p.driven.push_back(d);
            }
        } else require(kind.name=="param_color" || kind.name=="param_alpha","Unknown avatar parameter kind");
    }
    if (!added) require(p.morph && out.parameters[p.master].morph,"Shared non-morph parameter");
    for (const auto& [id,d]:deltas) p.deltas.push_back(d);
    out.parameters.push_back(std::move(p));
}
void appearance_nodes(AvatarDefinition& out,const Node& n,int mesh=-1) {
    if (n.name=="mesh") {
        require(out.meshes.size()<64,"System mesh definition limit"); SystemMeshDefinition m;
        m.type=name(n.attr("type")); m.file=filename(n.attr("file_name")); m.reference=filename(n.attr("reference"));
        require(!m.file.empty(),"Missing system mesh filename"); m.lod=number<unsigned>(n.attr("lod"));
        require(m.lod<=7,"System mesh LOD limit"); m.minimum_pixel_area=scalar(n,"min_pixel_area",.1f);
        if (!n.has("min_pixel_area") && n.has("min_pixel_width")) {
            const auto width=scalar(n,"min_pixel_width",0); require(width>=0,"Invalid mesh pixel width");
            m.minimum_pixel_area=width*width;
        }
        require(m.minimum_pixel_area>=0,"Invalid mesh pixel area");
        require(std::none_of(out.meshes.begin(),out.meshes.end(),[&](const auto& other){return other.type==m.type && other.lod==m.lod;}),"Duplicate system mesh LOD");
        mesh=int(out.meshes.size()); out.meshes.push_back(std::move(m));
    } else if (n.name=="attachment_point") {
        require(out.attachments.size()<255,"Attachment definition limit"); AttachmentDefinition a;
        a.id=number<unsigned>(n.attr("id")); require(a.id>0 && a.id<=127,"Attachment selector out of range");
        require(std::none_of(out.attachments.begin(),out.attachments.end(),[&](const auto& other){return other.id==a.id;}),"Duplicate attachment point");
        a.name=name(n.attr("name")); a.joint=joint(out.skeleton,n.attr("joint")); a.hud=boolean(n,"hud");
        a.first_person=boolean(n,"visible_in_first_person"); a.transform.position=vector(n.attr("position","0 0 0"));
        a.transform.rotation=euler(vector(n.attr("rotation","0 0 0")),true); out.attachments.push_back(std::move(a)); return;
    } else if (n.name=="param") { parameter(out,n,mesh); return; }
    for (const auto& child:n.children) appearance_nodes(out,child,mesh);
}
void link_parameters(AvatarDefinition& out) {
    std::vector<unsigned> incoming(out.parameters.size()); std::deque<unsigned> ready;
    for (const auto& [id,index]:out.parameter_ids) {
        auto& p=out.parameters[index]; if (p.group==0 || p.group==3) out.transmitted.push_back(index);
        for (auto& d:p.driven) {
            const auto target=out.parameter_ids.find(d.target); require(target!=out.parameter_ids.end(),"Missing driven parameter");
            d.target=target->second;
            require(++incoming[d.target]==1,"Multiple drivers for one parameter");
            require(out.parameters[d.target].group!=0 && out.parameters[d.target].group!=3,"Driver targets transmitted parameter");
        }
    }
    require(!out.transmitted.empty() && out.transmitted.size()<=255,"Transmitted parameter count invalid");
    for (const auto& [id,index]:out.parameter_ids) if (!incoming[index]) ready.push_back(index);
    std::size_t visited=0;
    while (!ready.empty()) {
        const auto index=ready.front(); ready.pop_front(); ++visited; const auto& p=out.parameters[index];
        if (!p.driven.empty()) out.driver_order.push_back(index);
        for (const auto& d:p.driven) if (--incoming[d.target]==0) ready.push_back(d.target);
    }
    require(visited==out.parameter_ids.size(),"Cyclic avatar parameter drivers");
}
void link_masks(AvatarDefinition& out,const Node& root) {
    constexpr std::array<std::string_view,11> regions{"head","upper_body","lower_body","eyes","skirt","hair","leftarm","leftleg","aux1","aux2","aux3"};
    unsigned count=0;
    for (const auto& node:root.children) if (node.name=="morph_masks") for (const auto& mask:node.children) {
        require(mask.name=="mask" && ++count<=64,"Invalid morph mask list");
        const auto region=std::find(regions.begin(),regions.end(),mask.attr("body_region"));
        require(region!=regions.end(),"Unknown morph mask bake slot");
        bool matched=false;
        for (auto& p:out.parameters) if (p.morph && p.name==mask.attr("morph_name")) {
            require(p.mask_slot<0,"Duplicate morph mask"); matched=true;
            p.mask_slot=int(region-regions.begin()); p.mask_invert=boolean(mask,"invert");
        }
        require(matched,"Unknown masked morph");
    }
}
// The wearable textures a layer can name (LLAvatarAppearanceDictionary): TextureEntry index and wearable type.
struct LocalTexture { std::string_view name; int entry,wearable; };
constexpr LocalTexture local_textures[]{
    {"head_bodypaint",0,1},{"upper_shirt",1,4},{"lower_pants",2,5},{"eyes_iris",3,3},{"hair_grain",4,2},{"upper_bodypaint",5,1},{"lower_bodypaint",6,1},
    {"lower_shoes",7,6},{"lower_socks",12,7},{"upper_jacket",13,8},{"lower_jacket",14,8},{"upper_gloves",15,9},{"upper_undershirt",16,10},
    {"lower_underpants",17,11},{"skirt",18,12},{"lower_alpha",21,13},{"upper_alpha",22,13},{"head_alpha",23,13},{"eyes_alpha",24,13},{"hair_alpha",25,13},
    {"head_tattoo",26,14},{"upper_tattoo",27,14},{"lower_tattoo",28,14},{"head_universal_tattoo",29,16},{"upper_universal_tattoo",30,16},
    {"lower_universal_tattoo",31,16},{"skirt_tattoo",32,16},{"hair_tattoo",33,16},{"eyes_tattoo",34,16},{"leftarm_tattoo",35,16},{"leftleg_tattoo",36,16},
    {"aux1_tattoo",37,16},{"aux2_tattoo",38,16},{"aux3_tattoo",39,16}};
bool flag(const Node& n,std::string_view key,bool fallback=false) {
    if (!n.has(key)) return fallback;
    std::string s(n.attr(key)); for (auto& c:s) c=char(std::tolower(static_cast<unsigned char>(c)));
    require(s=="true" || s=="false" || s=="0" || s=="1","Invalid avatar layer flag"); return s=="true" || s=="1";
}
std::array<float,4> color(std::string_view text) {
    std::array<float,4> out{};
    for (unsigned i=0;i<4;++i) {
        const auto comma=text.find(','); require((comma==text.npos)==(i==3),"Avatar layer colour needs four components");
        out[i]=number<float>(text.substr(0,comma))/255.f; require(out[i]>=0 && out[i]<=1,"Avatar layer colour out of range");
        text=comma==text.npos ? std::string_view{} : text.substr(comma+1);
    }
    return out;
}
// A layer's or a global colour's parameters: the visual parameters are already in the definition, this adds what they draw.
void layer_parameters(const AvatarDefinition& out,const Node& owner,std::vector<LayerColor>& colors,std::vector<LayerAlpha>* alphas) {
    for (const auto& p:owner.children) {
        if (p.name!="param") continue;
        const auto found=out.parameter_ids.find(number<unsigned>(p.attr("id"))); require(found!=out.parameter_ids.end(),"Avatar layer parameter missing");
        for (const auto& kind:p.children) {
            if (kind.name=="param_color") {
                LayerColor c; c.parameter=found->second; const auto op=kind.attr("operation","add");
                require(op=="add" || op=="multiply" || op=="blend","Unknown layer colour operation");
                c.operation=op=="add" ? LayerColor::Operation::add : op=="multiply" ? LayerColor::Operation::multiply : LayerColor::Operation::blend;
                for (const auto& v:kind.children) {require(v.name=="value" && c.colors.size()<64,"Invalid layer colour list"); c.colors.push_back(color(v.attr("color")));}
                require(!c.colors.empty(),"Layer colour parameter has no colours"); colors.push_back(std::move(c));
            } else if (kind.name=="param_alpha") {
                require(alphas,"Alpha parameter outside a layer"); LayerAlpha a; a.parameter=found->second;
                if (kind.has("tga_file")) a.file=filename(kind.attr("tga_file"));
                a.domain=scalar(kind,"domain",0); require(a.domain>=0 && a.domain<=1,"Layer alpha domain out of range");
                a.multiply=flag(kind,"multiply_blend"); a.skip_if_zero=flag(kind,"skip_if_zero"); alphas->push_back(std::move(a));
            }
        }
    }
}
void link_layers(AvatarDefinition& out,const Node& root) {
    constexpr std::array<std::string_view,11> regions{"head","upper_body","lower_body","eyes","skirt","hair","leftarm","leftleg","aux1","aux2","aux3"};
    for (const auto& node:root.children) {
        if (node.name=="global_color") {
            require(out.global_colors.size()<16,"Global colour limit"); GlobalColorDefinition g; g.name=name(node.attr("name"));
            layer_parameters(out,node,g.colors,nullptr); out.global_colors.push_back(std::move(g));
        } else if (node.name=="layer_set") {
            LayerSetDefinition set; const auto region=std::find(regions.begin(),regions.end(),node.attr("body_region"));
            require(region!=regions.end(),"Unknown layer set body region"); set.slot=unsigned(region-regions.begin());
            require(std::none_of(out.layer_sets.begin(),out.layer_sets.end(),[&](const auto& other){return other.slot==set.slot;}),"Duplicate layer set");
            set.width=number<unsigned>(node.attr("width")); set.height=number<unsigned>(node.attr("height"));
            require(set.width && set.height && set.width<=4096 && set.height<=4096,"Layer set size invalid");
            set.clear_alpha=flag(node,"clear_alpha",true);
            for (const auto& n:node.children) {
                require(n.name=="layer" && set.layers.size()<128,"Invalid layer list"); LayerDefinition layer; layer.name=name(n.attr("name"));
                if (n.has("global_color")) layer.global_color=name(n.attr("global_color"));
                if (n.has("fixed_color")) layer.fixed_color=color(n.attr("fixed_color"));
                layer.bump=n.attr("render_pass")=="bump"; layer.write_all_channels=flag(n,"write_all_channels"); layer.visibility_mask=flag(n,"visibility_mask");
                for (const auto& t:n.children) if (t.name=="texture") {
                    if (t.has("tga_file")) {layer.file=filename(t.attr("tga_file")); layer.file_is_mask=flag(t,"file_is_mask");}
                    if (t.has("local_texture")) {
                        const auto found=std::find_if(std::begin(local_textures),std::end(local_textures),[&](const auto& l){return l.name==t.attr("local_texture");});
                        require(found!=std::end(local_textures),"Unknown layer wearable texture");
                        layer.texture_entry=found->entry; layer.wearable=found->wearable; layer.alpha_only=flag(t,"local_texture_alpha_only");
                    }
                }
                layer_parameters(out,n,layer.colors,&layer.alphas); set.layers.push_back(std::move(layer));
            }
            out.layer_sets.push_back(std::move(set));
        }
    }
}
}
float driven_weight(float value,const VisualParameter& source,const VisualParameter& target,const DrivenParameter& d) {
    float t;
    if (value<=d.min1) t=d.min1==d.max1 && d.min1<=source.minimum ? 1.f : 0.f;
    else if (value<=d.max1) t=(value-d.min1)/(d.max1-d.min1);
    else if (value<=d.max2) t=1;
    else if (value<=d.min2) t=1-(value-d.max2)/(d.min2-d.max2);
    else t=d.max2>=source.maximum ? 1.f : 0.f;
    return std::lerp(target.minimum,target.maximum,t);
}

std::uint16_t SkeletonDefinition::find(std::string_view name) const {
    const auto it=names.find(name); return it==names.end() ? no_joint : it->second;
}
SkeletonDefinition decode_skeleton(std::string_view bytes) {
    const auto root=xml(bytes); require(root.name=="linden_skeleton" && root.attr("version")=="2.0","Unsupported skeleton definition");
    SkeletonDefinition out;
    for (const auto* s:{"mRoot","mScreen"}) {
        JointDefinition j; j.name=s; j.synthetic=true; register_name(out,s,std::uint16_t(out.joints.size())); out.joints.push_back(j);
    }
    require(root.children.size()==1 && root.children.front().name=="bone","Skeleton requires one root bone");
    bone(out,root.children.front(),0);
    unsigned bones=0,volumes=0;
    for (const auto& j:out.joints) if (!j.synthetic) { if (j.volume) ++volumes; else ++bones; }
    require(bones==number<unsigned>(root.attr("num_bones")) && volumes==number<unsigned>(root.attr("num_collision_volumes")),"Skeleton declared counts differ");
    return out;
}
AvatarDefinition decode_definition(std::string_view skeleton_xml,std::string_view appearance_xml) {
    AvatarDefinition out; out.skeleton=decode_skeleton(skeleton_xml); const auto root=xml(appearance_xml);
    require(root.name=="linden_avatar" && root.attr("version")=="2.0","Unsupported appearance definition");
    appearance_nodes(out,root); link_parameters(out); link_masks(out,root); link_layers(out,root); return out;
}
AvatarShape evaluate_shape(const AvatarDefinition& definition,std::span<const std::uint8_t> values) {
    // Like the reference viewer, a count that differs from the definition applies what it can, in
    // order: missing parameters keep their defaults and extra ones are ignored.
    AvatarShape result; result.weights.reserve(definition.parameters.size()); result.joints.reserve(definition.skeleton.joints.size());
    for (const auto& p:definition.parameters) result.weights.push_back(p.initial);
    for (std::size_t i=0;i<std::min(values.size(),definition.transmitted.size());++i) {
        const auto index=definition.transmitted[i]; const auto& p=definition.parameters[index];
        result.weights[index]=std::lerp(p.minimum,p.maximum,float(values[i])/255.f);
    }
    for (const auto index:definition.driver_order) {
        const auto& p=definition.parameters[index];
        for (const auto& d:p.driven) result.weights[d.target]=driven_weight(result.weights[index],p,definition.parameters[d.target],d);
    }
    const auto male=definition.parameter_ids.find(80);
    result.male=male!=definition.parameter_ids.end() && result.weights[male->second]>.5f;
    for (const auto& j:definition.skeleton.joints) result.joints.push_back(j.rest);
    for (unsigned i=0;i<definition.parameters.size();++i) {
        const auto& p=definition.parameters[i];
        result.weights[i]=std::clamp(result.weights[p.master],p.minimum,p.maximum);
        const auto weight=(p.sex & (result.male ? 2u : 1u)) ? result.weights[i] : p.initial;
        for (const auto& delta:p.deltas) {
            auto& j=result.joints[delta.joint];
            XMStoreFloat3(&j.scale,XMVectorMultiplyAdd(XMLoadFloat3(&delta.scale),XMVectorReplicate(weight),XMLoadFloat3(&j.scale)));
            XMStoreFloat3(&j.position,XMVectorMultiplyAdd(XMLoadFloat3(&delta.offset),XMVectorReplicate(weight),XMLoadFloat3(&j.position)));
        }
    }
    // Combined face sliders (Head Size, Big Eyes, Wide Eyes, ...) can take a face bone's scale to zero
    // or below. The reference viewer keeps such a scale, mirroring past zero. Keep the sign, but hold
    // the size off zero so the joint stays invertible for skinning and its normals.
    constexpr float smallest=1e-3f;
    for (auto& j:result.joints) {
        require(std::isfinite(j.scale.x) && std::isfinite(j.scale.y) && std::isfinite(j.scale.z),"Shape produces non-finite scale");
        for (auto* s:{&j.scale.x,&j.scale.y,&j.scale.z}) if (std::abs(*s)<smallest) *s=std::copysign(smallest,*s);
    }
    return result;
}
}
