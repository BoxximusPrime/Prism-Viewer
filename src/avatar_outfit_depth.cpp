#include "avatar_outfit_depth.h"
#include "skin_thickness.h"
#include <algorithm>
#include <cmath>

namespace prism::avatar {
using namespace DirectX;
namespace {
struct V3 {float x,y,z;};
V3 operator+(V3 a,V3 b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
V3 operator-(V3 a,V3 b) {return {a.x-b.x,a.y-b.y,a.z-b.z};}
V3 operator*(V3 a,float s) {return {a.x*s,a.y*s,a.z*s};}
float dot(V3 a,V3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
V3 cross(V3 a,V3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
// The point of triangle abc nearest p (Ericson, Real-Time Collision Detection, 5.1.5).
V3 nearest(V3 p,V3 a,V3 b,V3 c) {
    const V3 ab=b-a,ac=c-a,ap=p-a;const float d1=dot(ab,ap),d2=dot(ac,ap);
    if(d1<=0 && d2<=0)return a;
    const V3 bp=p-b;const float d3=dot(ab,bp),d4=dot(ac,bp);
    if(d3>=0 && d4<=d3)return b;
    const float vc=d1*d4-d3*d2;
    if(vc<=0 && d1>=0 && d3<=0)return a+ab*(d1/(d1-d3));
    const V3 cp=p-c;const float d5=dot(ab,cp),d6=dot(ac,cp);
    if(d6>=0 && d5<=d6)return c;
    const float vb=d5*d2-d1*d6;
    if(vb<=0 && d2>=0 && d6<=0)return a+ac*(d2/(d2-d6));
    const float va=d3*d6-d5*d4;
    if(va<=0 && d4-d3>=0 && d5-d6>=0)return b+(c-b)*((d4-d3)/((d4-d3)+(d5-d6)));
    const float scale=1/(va+vb+vc);return a+ab*(vb*scale)+ac*(vc*scale);
}
// A rigged mesh placed one vertex at a time by the rest pose's palette for it, as outfit_depth
// places whole meshes: finding layers needs only a few hundred vertices of most faces.
struct RestVertices {
    const MeshData* mesh=nullptr;
    const std::vector<XMFLOAT4X4>* palette=nullptr;
    const std::vector<mesh::Influence>* influences=nullptr;
    explicit operator bool() const {return mesh;}
    bool place(std::uint32_t v,V3& position,V3& normal) const {
        if(v>=mesh->vertices.size())return false;
        const auto& influence=(*influences)[v];
        XMMATRIX blended=XMMatrixSet(0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0);
        for(unsigned k=0;k<4;++k)if(influence.weights[k]>0) {
            if(influence.joints[k]>=palette->size())return false;
            blended+=XMLoadFloat4x4(&(*palette)[influence.joints[k]])*influence.weights[k];
        }
        const auto& vertex=mesh->vertices[v];XMFLOAT3 p,n;
        XMStoreFloat3(&p,XMVector3Transform(XMLoadFloat3(&vertex.position),blended));
        XMStoreFloat3(&n,XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&vertex.normal),blended)));
        position={p.x,p.y,p.z};normal={n.x,n.y,n.z};
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(n.x);
    }
};
RestVertices rest_vertices(const EvaluatedPose& rest,const OutfitMesh& item) {
    if(!item.mesh || item.geometry==UINT_MAX || item.geometry>=rest.skins.size() || !rest.skins[item.geometry] ||
       !rest.skins[item.geometry]->palette || !item.influences || item.influences->size()!=item.mesh->vertices.size())return {};
    return {item.mesh.get(),rest.skins[item.geometry]->palette.get(),item.influences.get()};
}
// Faces painted over the head's skin (OutfitDepth::layers). A layer is a copy of part of the skin
// lifted a little off it, so nearly every vertex of one lies within skin_layer_reach of the head's
// skin, on its outer side, with a normal that faces the same way. Teeth, eyes and lashes come close
// in places but not all over, or face elsewhere.
std::vector<std::uint32_t> skin_layers(const EvaluatedPose& rest,std::span<const OutfitMesh> meshes,std::stop_token stop) {
    std::vector<std::uint32_t> result(meshes.size());
    std::vector<RestVertices> placed(meshes.size());
    for(std::size_t i=0;i<meshes.size();++i)placed[i]=rest_vertices(rest,meshes[i]);
    // The head's skin, every vertex of its meshes placed.
    struct Triangle {V3 a,b,c,n;};
    std::vector<Triangle> skin;V3 low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};
    std::vector<V3> positions,normals;std::vector<unsigned char> valid;
    for(std::size_t i=0;i<meshes.size();++i) {
        const auto& kinds=meshes[i].skin_faces;
        if(!placed[i] || std::find(kinds.begin(),kinds.end(),std::uint8_t(2))==kinds.end())continue;
        if(stop.stop_requested())return result;
        const auto& m=*placed[i].mesh;
        positions.resize(m.vertices.size());normals.resize(m.vertices.size());valid.assign(m.vertices.size(),0);
        for(std::uint32_t v=0;v<m.vertices.size();++v)valid[v]=placed[i].place(v,positions[v],normals[v]);
        for(std::size_t face=0;face<m.sections.size() && face<kinds.size();++face) if(kinds[face]==2) {
            const auto& section=m.sections[face];
            const auto end=std::min<std::size_t>(std::size_t(section.first_index)+section.index_count,m.indices.size());
            for(std::size_t k=section.first_index;k+2<end;k+=3) {
                const auto i0=m.indices[k],i1=m.indices[k+1],i2=m.indices[k+2];
                if(i0>=valid.size() || i1>=valid.size() || i2>=valid.size() || !valid[i0] || !valid[i1] || !valid[i2])continue;
                Triangle t{positions[i0],positions[i1],positions[i2]};
                V3 n=cross(t.b-t.a,t.c-t.a);const float length=std::sqrt(dot(n,n));
                if(!(length>1e-12f))continue;
                // Outward as the skin's own normals say, whatever the winding.
                n=n*(1/length);if(dot(n,normals[i0]+normals[i1]+normals[i2])<0)n=n*-1.f;
                t.n=n;skin.push_back(t);
                for(const auto& p:{t.a,t.b,t.c}) {
                    low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};high={std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
                }
            }
        }
    }
    if(skin.empty())return result;
    // Each triangle under every grid cell its bounds, widened by the reach, overlap: a vertex within
    // reach of a triangle lies in one of them.
    constexpr float cell=.01f,reach=skin_layer_reach,inside=.001f;
    low=low-V3{reach,reach,reach};high=high+V3{reach,reach,reach};
    const auto at=[](float v){return int(std::floor(v/cell));};
    const auto key=[](int x,int y,int z){
        return (std::uint64_t(std::uint32_t(x+(1<<20))&0x1fffff)<<42)|(std::uint64_t(std::uint32_t(y+(1<<20))&0x1fffff)<<21)|
            std::uint64_t(std::uint32_t(z+(1<<20))&0x1fffff);
    };
    std::vector<std::pair<std::uint64_t,std::uint32_t>> cells;
    for(std::uint32_t t=0;t<skin.size();++t) {
        const auto& s=skin[t];
        const int x0=at(std::min({s.a.x,s.b.x,s.c.x})-reach),x1=at(std::max({s.a.x,s.b.x,s.c.x})+reach);
        const int y0=at(std::min({s.a.y,s.b.y,s.c.y})-reach),y1=at(std::max({s.a.y,s.b.y,s.c.y})+reach);
        const int z0=at(std::min({s.a.z,s.b.z,s.c.z})-reach),z1=at(std::max({s.a.z,s.b.z,s.c.z})+reach);
        // No skin triangle of a head is this large; one is broken or stretched.
        if(x1-x0>16 || y1-y0>16 || z1-z0>16)continue;
        for(int x=x0;x<=x1;++x)for(int y=y0;y<=y1;++y)for(int z=z0;z<=z1;++z)cells.push_back({key(x,y,z),t});
    }
    if(stop.stop_requested())return result;
    std::sort(cells.begin(),cells.end());
    const auto on_skin=[&](const RestVertices& source,std::uint32_t v) {
        V3 p,n;if(!source.place(v,p,n))return false;
        // Most of an outfit is nowhere near the head.
        if(p.x<low.x || p.y<low.y || p.z<low.z || p.x>high.x || p.y>high.y || p.z>high.z)return false;
        const auto k=key(at(p.x),at(p.y),at(p.z));
        for(auto it=std::lower_bound(cells.begin(),cells.end(),std::pair<std::uint64_t,std::uint32_t>{k,0});it!=cells.end() && it->first==k;++it) {
            const auto& t=skin[it->second];
            if(dot(n,t.n)<.5f || dot(p-t.a,t.n)<-inside)continue;
            const V3 d=p-nearest(p,t.a,t.b,t.c);
            if(dot(d,d)<=reach*reach)return true;
        }
        return false;
    };
    for(std::size_t i=0;i<meshes.size();++i) {
        if(!placed[i])continue;
        const auto& m=*placed[i].mesh;const auto& kinds=meshes[i].skin_faces;
        for(std::size_t face=0;face<m.sections.size() && face<32;++face) {
            if(face<kinds.size() && kinds[face])continue;
            if(stop.stop_requested())return result;
            const auto& section=m.sections[face];
            const auto first=std::size_t(section.first_index),end=std::min<std::size_t>(first+section.index_count,m.indices.size());
            if(end<first+3)continue;
            // Up to 512 of its corners, spread over it; one in twenty may stray, at a seam or an edge.
            const std::size_t count=end-first,stride=std::max<std::size_t>(1,count/512),tested=(count+stride-1)/stride,allowed=tested/20;
            std::size_t missed=0;
            for(std::size_t k=first;k<end && missed<=allowed;k+=stride)if(!on_skin(placed[i],m.indices[k]))++missed;
            if(missed<=allowed)result[i]|=1u<<face;
        }
    }
    return result;
}
}
OutfitDepth outfit_depth(const EvaluatedPose& rest,std::span<const OutfitMesh> meshes,bool openness,std::stop_token stop) {
    OutfitDepth result;result.open.resize(meshes.size());result.layers.resize(meshes.size());
    if(std::none_of(meshes.begin(),meshes.end(),[](const OutfitMesh& m){return m.skin;}))return result;
    if(!openness) {result.layers=skin_layers(rest,meshes,stop);return result;}
    // Every mesh in the rest pose, in the root's space and Prism axes, and all of their visible faces together.
    std::vector<MeshData> posed(meshes.size());
    std::vector<unsigned char> placed(meshes.size());
    MeshData everything;
    for(std::size_t i=0;i<meshes.size();++i) {
        if(stop.stop_requested())return result;
        const auto& item=meshes[i];if(!item.mesh)continue;
        const auto& source=*item.mesh;auto& out=posed[i];
        out.vertices=source.vertices;out.indices=source.indices;out.sections=source.sections;
        if(item.geometry!=UINT_MAX) {
            if(item.geometry>=rest.skins.size() || !rest.skins[item.geometry] || !rest.skins[item.geometry]->palette ||
               !item.influences || item.influences->size()!=source.vertices.size())continue;
            const auto& palette=*rest.skins[item.geometry]->palette;
            bool valid=true;
            for(std::size_t v=0;v<out.vertices.size() && valid;++v) {
                const auto& influence=(*item.influences)[v];
                XMMATRIX blended=XMMatrixSet(0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0);
                for(unsigned k=0;k<4;++k)if(influence.weights[k]>0) {
                    if(influence.joints[k]>=palette.size()) {valid=false;break;}
                    blended+=XMLoadFloat4x4(&palette[influence.joints[k]])*influence.weights[k];
                }
                auto& vertex=out.vertices[v];
                XMStoreFloat3(&vertex.position,XMVector3Transform(XMLoadFloat3(&vertex.position),blended));
                XMStoreFloat3(&vertex.normal,XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&vertex.normal),blended)));
            }
            if(!valid)continue;
        } else {
            const auto placement=XMLoadFloat4x4(&item.placement);
            const auto normals=XMMatrixTranspose(XMMatrixInverse(nullptr,placement));
            for(auto& vertex:out.vertices) {
                XMStoreFloat3(&vertex.position,XMVector3Transform(XMLoadFloat3(&vertex.position),placement));
                XMStoreFloat3(&vertex.normal,XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&vertex.normal),normals)));
            }
        }
        bool finite=true;
        for(const auto& vertex:out.vertices)finite=finite && std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) && std::isfinite(vertex.position.z);
        if(!finite)continue;
        placed[i]=1;
        const auto base=std::uint32_t(everything.vertices.size());
        everything.vertices.insert(everything.vertices.end(),out.vertices.begin(),out.vertices.end());
        const auto add=[&](std::uint32_t first,std::uint32_t count) {
            for(std::uint32_t k=first;k<first+count && k<out.indices.size();++k)everything.indices.push_back(base+out.indices[k]);
        };
        if(out.sections.empty())add(0,std::uint32_t(out.indices.size()));
        else for(std::size_t face=0;face<out.sections.size();++face)
            if(face>=item.hidden.size() || !item.hidden[face])add(out.sections[face].first_index,out.sections[face].index_count);
    }
    if(stop.stop_requested())return result;
    const auto surroundings=mesh::skin_surroundings(everything,stop);
    if(!surroundings)return result;
    for(std::size_t i=0;i<meshes.size();++i) {
        if(!meshes[i].skin || !placed[i])continue;
        if(stop.stop_requested())return result;
        const auto depth=mesh::skin_depth(posed[i],mesh::skin_reach_metres,surroundings.get(),stop);
        if(depth.open.size()!=posed[i].vertices.size())continue;
        auto values=std::make_shared<SkinOpenness>((depth.open.size()+3)/4*4,std::uint8_t(255));
        for(std::size_t v=0;v<depth.open.size();++v)(*values)[v]=std::uint8_t(std::lround(std::clamp(depth.open[v],0.f,1.f)*255.f));
        result.open[i]=std::move(values);
    }
    return result;
}
}
