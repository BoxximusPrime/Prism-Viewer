#include "shoe_height.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace prism::avatar {
namespace {
using namespace DirectX;
// English footwear words; a localized name that is not here is still listed, just not first.
constexpr std::string_view footwear_words[]{
    "shoe","shoes","footwear","boot","boots","bootie","booties","bootee","bootees",
    "heel","heels","stiletto","stilettos","pump","pumps","wedge","wedges",
    "sneaker","sneakers","trainer","trainers","runner","runners","tennis",
    "sandal","sandals","slipper","slippers","slide","slides","mule","mules",
    "clog","clogs","flat","flats","platform","platforms","flatform","flatforms",
    "loafer","loafers","moccasin","moccasins","espadrille","espadrilles",
    "brogue","brogues","oxford","oxfords","derby","derbies","monkstrap","monkstraps",
    "slingback","slingbacks","peep toe","peep toes","peeptoe","peeptoes",
    "mary jane","mary janes","maryjane","maryjanes","flip flop","flip flops","flipflop","flipflops",
    "high top","high tops","hightop","hightops","low top","low tops","lowtop","lowtops",
    "ankleboot","ankleboots","kneeboot","kneeboots","snowboot","snowboots","rainboot","rainboots",
    "gumboot","gumboots","wellington","wellingtons","wellies","galosh","galoshes",
    "chukka","chukkas","sabatons","sabot","sabots","cleat","cleats","ballet","ballerina",
    "jellyshoe","jellyshoes","huarache","huaraches","alpargata","alpargatas",
    "geta","zori","jutti","juttis","mojari","mojaris"};
// Faces as the mesh's sections, or the whole mesh as face 0.
template<class Visit> bool visible_vertices(const MeshData& mesh,std::span<const unsigned char> hidden,Visit visit) {
    const auto shown=[&](std::size_t face){return face>=hidden.size() || !hidden[face];};
    if(mesh.sections.empty()) {
        if(shown(0))for(std::uint32_t i=0;i<mesh.vertices.size();++i)if(!visit(i))return false;
        return true;
    }
    for(std::size_t face=0;face<mesh.sections.size();++face)if(shown(face)) {
        const auto& s=mesh.sections[face];
        if(s.first_vertex>mesh.vertices.size() || s.vertex_count>mesh.vertices.size()-s.first_vertex)return false;
        for(std::uint32_t i=s.first_vertex;i<s.first_vertex+s.vertex_count;++i)if(!visit(i))return false;
    }
    return true;
}
}
bool likely_footwear(std::string_view name) {
    std::string words=" ";
    for(const char c:name) {
        const char lower=c>='A' && c<='Z' ? char(c-'A'+'a') : c;
        if(lower>='a' && lower<='z')words+=lower;else if(words.back()!=' ')words+=' ';
    }
    if(words.back()!=' ')words+=' ';
    return std::any_of(std::begin(footwear_words),std::end(footwear_words),[&](std::string_view word) {
        return words.find(" "+std::string(word)+" ")!=std::string::npos;
    });
}
std::optional<float> support_height(const std::array<float,4>& plane,float x,float y) {
    const float length=std::sqrt(plane[0]*plane[0]+plane[1]*plane[1]+plane[2]*plane[2]);
    if(!std::isfinite(length) || length<1e-6f || plane[2]/length<.7f || !std::isfinite(plane[3]))return {};
    const float height=(plane[3]-plane[0]*x-plane[1]*y)/plane[2];
    return std::isfinite(height) ? std::optional(height) : std::nullopt;
}
bool lowest_rigid(const MeshData& mesh,std::span<const unsigned char> hidden,const XMFLOAT4X4& placement,float& lowest) {
    const auto transform=XMLoadFloat4x4(&placement);
    return visible_vertices(mesh,hidden,[&](std::uint32_t i) {
        const float height=XMVectorGetY(XMVector3TransformCoord(XMLoadFloat3(&mesh.vertices[i].position),transform));
        if(!std::isfinite(height))return false;
        lowest=std::min(lowest,height);return true;
    });
}
bool lowest_skinned(const MeshData& mesh,std::span<const mesh::Influence> influences,std::span<const unsigned char> hidden,
                    std::span<const XMFLOAT4X4> palette,float& lowest) {
    if(influences.size()!=mesh.vertices.size())return false;
    return visible_vertices(mesh,hidden,[&](std::uint32_t i) {
        const auto& influence=influences[i];auto blended=XMVectorZero();float total=0;
        for(unsigned k=0;k<4;++k)if(influence.weights[k]>0) {
            if(influence.joints[k]>=palette.size())return false;
            blended+=XMVector3TransformCoord(XMLoadFloat3(&mesh.vertices[i].position),XMLoadFloat4x4(&palette[influence.joints[k]]))*influence.weights[k];
            total+=influence.weights[k];
        }
        if(!(total>0))return true;
        const float height=XMVectorGetY(blended)/total;
        if(!std::isfinite(height))return false;
        lowest=std::min(lowest,height);return true;
    });
}
}
