#include "skin_thickness.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace prism::mesh {
namespace {
struct Vec {float x=0,y=0,z=0;};
Vec operator-(Vec a,Vec b) {return {a.x-b.x,a.y-b.y,a.z-b.z};}
Vec operator+(Vec a,Vec b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
Vec operator*(Vec a,float s) {return {a.x*s,a.y*s,a.z*s};}
float dot(Vec a,Vec b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
Vec cross(Vec a,Vec b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
Vec lower(Vec a,Vec b) {return {std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)};}
Vec upper(Vec a,Vec b) {return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)};}
float axis(Vec v,unsigned i) {return i==0 ? v.x : i==1 ? v.y : v.z;}
Vec point(const DirectX::XMFLOAT3& p) {return {p.x,p.y,p.z};}

// `normal` is the face's own, pointing out of the mesh, and not of unit length.
struct Triangle {Vec a,ab,ac,normal;};
// A leaf holds `count` triangles from `first`; an inner node has none and its children are `first` and `first+1`.
struct Node {Vec lo,hi;std::uint32_t first=0,count=0;};
struct Tree {
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;
};
// Empty when `stop` is requested part way: an outfit's tree is the longest single step of measuring it
// (avatar_outfit_depth.cpp), and a measurement that is cancelled should not finish it first.
Tree build(const MeshData& mesh,std::stop_token stop={}) {
    Tree tree;
    struct Item {Vec lo,hi,centre;Triangle triangle;};
    std::vector<Item> items;items.reserve(mesh.indices.size()/3);
    for(std::size_t i=0;i+2<mesh.indices.size();i+=3) {
        const auto a=point(mesh.vertices[mesh.indices[i]].position),b=point(mesh.vertices[mesh.indices[i+1]].position),
            c=point(mesh.vertices[mesh.indices[i+2]].position);
        auto normal=cross(b-a,c-a);
        // A sliver has no reliable plane: a line would seem to cross it almost anywhere.
        if(!(dot(normal,normal)>1e-10f*dot(b-a,b-a)*dot(c-a,c-a)))continue;
        // Outward is the way the vertices' normals point, whichever way the face is wound.
        const auto outward=point(mesh.vertices[mesh.indices[i]].normal)+point(mesh.vertices[mesh.indices[i+1]].normal)+
            point(mesh.vertices[mesh.indices[i+2]].normal);
        if(dot(normal,outward)<0)normal=normal*-1;
        items.push_back({lower(a,lower(b,c)),upper(a,upper(b,c)),(a+b+c)*(1.f/3),{a,b-a,c-a,normal}});
    }
    if(items.empty())return tree;
    struct Range {std::uint32_t node,begin,end;};
    std::vector<Range> pending{{0,0,std::uint32_t(items.size())}};
    tree.nodes.emplace_back();
    unsigned turns=0;
    while(!pending.empty()) {
        if(!(++turns&255) && stop.stop_requested())return {};
        const auto range=pending.back();pending.pop_back();
        Vec lo=items[range.begin].lo,hi=items[range.begin].hi,centre_lo=items[range.begin].centre,centre_hi=centre_lo;
        for(auto i=range.begin+1;i<range.end;++i) {
            lo=lower(lo,items[i].lo);hi=upper(hi,items[i].hi);
            centre_lo=lower(centre_lo,items[i].centre);centre_hi=upper(centre_hi,items[i].centre);
        }
        tree.nodes[range.node].lo=lo;tree.nodes[range.node].hi=hi;
        const auto extent=centre_hi-centre_lo;
        const unsigned split=extent.x>=extent.y && extent.x>=extent.z ? 0 : extent.y>=extent.z ? 1 : 2;
        if(range.end-range.begin<=4 || !(axis(extent,split)>0)) {
            tree.nodes[range.node].first=range.begin;tree.nodes[range.node].count=range.end-range.begin;continue;
        }
        const auto middle=range.begin+(range.end-range.begin)/2;
        std::nth_element(items.begin()+range.begin,items.begin()+middle,items.begin()+range.end,
            [&](const Item& a,const Item& b){return axis(a.centre,split)<axis(b.centre,split);});
        const auto child=std::uint32_t(tree.nodes.size());
        tree.nodes[range.node].first=child;tree.nodes.emplace_back();tree.nodes.emplace_back();
        pending.push_back({child,range.begin,middle});pending.push_back({child+1,middle,range.end});
    }
    tree.triangles.reserve(items.size());
    for(const auto& item:items)tree.triangles.push_back(item.triangle);
    return tree;
}
// Where a line through the mesh crosses a face, and whether it leaves the mesh there.
struct Crossing {float distance;bool leaves;};
// The length of the parts of the mesh the segment from `origin` along `direction` passes through.
// It starts inside, and each face it crosses takes it out of or into another layer of the mesh.
// `left` is where it first leaves the mesh altogether, `reach` if it does not.
float inside(const Tree& tree,Vec origin,Vec direction,float nearest,float reach,float& left) {
    std::array<Crossing,24> crossings;unsigned found=0;
    const Vec inverse{1/direction.x,1/direction.y,1/direction.z};
    std::array<std::uint32_t,64> stack;unsigned depth=0;stack[depth++]=0;
    while(depth) {
        const auto& node=tree.nodes[stack[--depth]];
        float enter=0,leave=reach;
        for(unsigned i=0;i<3;++i) {
            if(axis(direction,i)==0) {
                // Along this axis the line stays where it starts.
                if(axis(origin,i)<axis(node.lo,i) || axis(origin,i)>axis(node.hi,i)) {enter=1;leave=0;break;}
                continue;
            }
            float a=(axis(node.lo,i)-axis(origin,i))*axis(inverse,i),b=(axis(node.hi,i)-axis(origin,i))*axis(inverse,i);
            if(a>b)std::swap(a,b);
            if(a>enter)enter=a;
            if(b<leave)leave=b;
        }
        if(enter>leave)continue;
        if(!node.count) {
            if(depth+2<=stack.size()) {stack[depth++]=node.first;stack[depth++]=node.first+1;}
            continue;
        }
        for(auto i=node.first;i<node.first+node.count;++i) {
            const auto& t=tree.triangles[i];
            const auto p=cross(direction,t.ac);
            const float determinant=dot(t.ab,p);
            if(std::abs(determinant)<1e-20f)continue;
            const auto s=origin-t.a;
            // A little past each edge counts, so a line through an edge or a corner is not lost
            // between the faces that share it. The same crossing found twice is merged below.
            const float edge=1e-4f;
            const float u=dot(s,p)/determinant;
            if(!(u>=-edge && u<=1+edge))continue;
            const auto q=cross(s,t.ab);
            const float v=dot(direction,q)/determinant;
            if(!(v>=-edge && u+v<=1+edge))continue;
            const float distance=dot(t.ac,q)/determinant;
            if(!(distance>nearest && distance<reach) || found==crossings.size())continue;
            crossings[found++]={distance,dot(t.normal,direction)>0};
        }
    }
    std::sort(crossings.begin(),crossings.begin()+found,[](const Crossing& a,const Crossing& b){return a.distance<b.distance;});
    float total=0,entered=0,last[2]{-reach,-reach};int layers=1;
    left=reach;
    for(unsigned i=0;i<found;++i) {
        auto& previous=last[crossings[i].leaves];
        const bool repeated=crossings[i].distance-previous<nearest;
        previous=crossings[i].distance;
        if(repeated)continue;
        if(crossings[i].leaves) {
            if(layers>0 && --layers==0) {
                total+=crossings[i].distance-entered;
                if(left==reach)left=crossings[i].distance;
            }
        } else if(layers++==0)entered=crossings[i].distance;
    }
    if(layers>0)total+=reach-entered;
    return total;
}
// Whether the segment from `origin` along `direction`, from `nearest` to `reach`, meets any face.
bool meets(const Tree& tree,Vec origin,Vec direction,float nearest,float reach) {
    const Vec inverse{1/direction.x,1/direction.y,1/direction.z};
    std::array<std::uint32_t,64> stack;unsigned depth=0;stack[depth++]=0;
    while(depth) {
        const auto& node=tree.nodes[stack[--depth]];
        float enter=0,leave=reach;
        for(unsigned i=0;i<3;++i) {
            if(axis(direction,i)==0) {
                if(axis(origin,i)<axis(node.lo,i) || axis(origin,i)>axis(node.hi,i)) {enter=1;leave=0;break;}
                continue;
            }
            float a=(axis(node.lo,i)-axis(origin,i))*axis(inverse,i),b=(axis(node.hi,i)-axis(origin,i))*axis(inverse,i);
            if(a>b)std::swap(a,b);
            if(a>enter)enter=a;
            if(b<leave)leave=b;
        }
        if(enter>leave)continue;
        if(!node.count) {
            if(depth+2<=stack.size()) {stack[depth++]=node.first;stack[depth++]=node.first+1;}
            continue;
        }
        for(auto i=node.first;i<node.first+node.count;++i) {
            const auto& t=tree.triangles[i];
            const auto p=cross(direction,t.ac);
            const float determinant=dot(t.ab,p);
            if(std::abs(determinant)<1e-20f)continue;
            const auto s=origin-t.a;
            const float u=dot(s,p)/determinant;
            if(!(u>=0 && u<=1))continue;
            const auto q=cross(s,t.ab);
            const float v=dot(direction,q)/determinant;
            if(!(v>=0 && u+v<=1))continue;
            const float distance=dot(t.ac,q)/determinant;
            if(distance>nearest && distance<reach)return true;
        }
    }
    return false;
}
// Two directions at right angles to a unit vector and to each other.
void frame(Vec normal,Vec& across,Vec& along) {
    const auto side=std::abs(normal.x)<.6f ? Vec{1,0,0} : Vec{0,1,0};
    across=cross(normal,side);across=across*(1/std::sqrt(dot(across,across)));
    along=cross(normal,across);
}
}

struct SkinSurroundings {Tree tree;};
std::shared_ptr<const SkinSurroundings> skin_surroundings(const MeshData& faces,std::stop_token stop) {
    for(const auto index:faces.indices)if(index>=faces.vertices.size())return {};
    auto result=std::make_shared<SkinSurroundings>();result->tree=build(faces,stop);
    if(stop.stop_requested())return {};
    return result;
}

std::vector<float> skin_thickness(const MeshData& mesh,float reach) {return skin_depth(mesh,reach).thickness;}

SkinDepth skin_depth(const MeshData& mesh,float reach,const SkinSurroundings* surroundings,std::stop_token stop) {
    if(!(reach>0) || !std::isfinite(reach) || mesh.vertices.empty())return {};
    for(const auto index:mesh.indices)if(index>=mesh.vertices.size())return {};
    const auto tree=build(mesh,stop);
    if(tree.triangles.empty())return {};
    // What the openness lines test: the mesh itself, or the faces around it.
    const auto& blockers=surroundings ? surroundings->tree : tree;
    // `slab`: how soon a line must be out of the mesh for the mesh to count as thin along it.
    const float nearest=reach*1e-3f,slab=reach*.4f;
    // Vertices at one position form a group, found by sorting vertices by position: texture
    // seams split a surface into vertices that still belong together.
    Vec lo=tree.nodes[0].lo,hi=tree.nodes[0].hi;
    const float span=std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z,1e-12f});
    struct Key {std::uint64_t cell;std::uint32_t vertex;};
    std::vector<Key> keys(mesh.vertices.size());
    for(std::size_t i=0;i<keys.size();++i) {
        const auto p=point(mesh.vertices[i].position)-lo;
        const auto cell=[&](float value){return std::uint64_t(std::clamp(value/span,0.f,1.f)*1048575.f+.5f);};
        keys[i]={cell(p.x)<<42|cell(p.y)<<21|cell(p.z),std::uint32_t(i)};
    }
    std::sort(keys.begin(),keys.end(),[](const Key& a,const Key& b){return a.cell<b.cell;});
    std::vector<std::uint32_t> group(keys.size());std::uint32_t groups=0;
    for(std::size_t i=0;i<keys.size();++i) {
        if(!i || keys[i].cell!=keys[i-1].cell)++groups;
        group[keys[i].vertex]=groups-1;
    }
    // Straight in from every vertex: what a light squarely behind the surface has to cross,
    // whatever it is. `thin` marks the groups where that line was soon out the other side.
    std::vector<float> values(mesh.vertices.size(),reach);
    std::vector<Vec> normals(mesh.vertices.size());
    std::vector<unsigned char> known(mesh.vertices.size()),thin(groups);
    // Where the line that gave each value came out of the mesh, and its direction; none (zero) when it did not.
    struct Exit {Vec at,direction;bool found=false;};
    std::vector<Exit> exits(mesh.vertices.size());
    for(std::size_t i=0;i<mesh.vertices.size();++i) {
        if(!(i&255) && stop.stop_requested())return {};
        const auto normal=point(mesh.vertices[i].normal);
        const float length=std::sqrt(dot(normal,normal));
        if(!(length>1e-6f) || !std::isfinite(length))continue;
        normals[i]=normal*(1/length);
        float left;
        const auto position=point(mesh.vertices[i].position);
        values[i]=inside(tree,position,normals[i]*-1,nearest,reach,left);
        if(left<reach)exits[i]={position+normals[i]*-left,normals[i]*-1,true};
        if(left<slab)thin[group[i]]=1;else known[i]=1;
    }
    // Where the line was not soon out, the mesh is thick, or this is the rim of something thin
    // and the line runs along it. Only vertices a few edges from a thin part can be a rim.
    for(unsigned ring=0;ring<4;++ring) {
        auto next=thin;
        for(std::size_t i=0;i+2<mesh.indices.size();i+=3) {
            const std::uint32_t corners[3]{group[mesh.indices[i]],group[mesh.indices[i+1]],group[mesh.indices[i+2]]};
            if(thin[corners[0]] || thin[corners[1]] || thin[corners[2]])next[corners[0]]=next[corners[1]]=next[corners[2]]=1;
        }
        thin.swap(next);
    }
    // Four lines leaning 30 degrees away from straight in tell a rim from a thick part: across a
    // rim they are soon out.
    for(std::size_t i=0;i<mesh.vertices.size();++i)if(known[i] && thin[group[i]]) {
        const auto normal=normals[i];
        Vec across,along;frame(normal,across,along);
        const auto position=point(mesh.vertices[i].position);
        for(unsigned lean=0;lean<4;++lean) {
            const auto direction=normal*-.8660254f+(lean&1 ? along : across)*(lean&2 ? -.5f : .5f);
            float left;
            const float length=inside(tree,position,direction,nearest,slab,left);
            if(length<slab*.999f && length<values[i]) {
                values[i]=length;
                exits[i]={position+direction*left,direction,left<slab};
            }
        }
    }
    // How open the far side of each thin part is: twelve lines spread over the half of all
    // directions facing away from it, more of them near its middle, as light arriving there would
    // be weighted. A line counts as open when it meets nothing of the mesh (or of its surroundings)
    // within five times the reach: the inside of a head is a closed space a mouth or a nostril
    // opens into, and hair lies over an ear.
    const float far=reach*5,clear=reach*.02f;
    std::array<Vec,12> spread;
    for(unsigned k=0;k<spread.size();++k) {
        const float radius=std::sqrt((k+.5f)/spread.size()),turn=2.39996323f*k;
        spread[k]={radius*std::cos(turn),radius*std::sin(turn),std::sqrt(std::max(0.f,1-radius*radius))};
    }
    std::vector<float> opens(mesh.vertices.size(),1);
    std::vector<unsigned char> measured(mesh.vertices.size());
    // Vertices at one position share one measurement.
    std::vector<std::int32_t> measured_by(groups,-1);
    for(std::size_t i=0;i<mesh.vertices.size();++i) {
        if(!(i&255) && stop.stop_requested())return {};
        // Thicker than this lets through too little light for its far side to matter.
        if(!exits[i].found || values[i]>=reach*.6f)continue;
        if(const auto by=measured_by[group[i]];by>=0) {opens[i]=opens[by];measured[i]=1;continue;}
        measured_by[group[i]]=std::int32_t(i);
        const auto& exit=exits[i];
        Vec across,along;frame(exit.direction,across,along);
        const auto origin=exit.at+exit.direction*clear;
        unsigned open=0;
        for(const auto& d:spread)
            open+=blockers.nodes.empty() || !meets(blockers,origin,across*d.x+along*d.y+exit.direction*d.z,nearest,far);
        opens[i]=float(open)/spread.size();measured[i]=1;
    }
    // One value for each group, averaged with the groups joined to it by an edge.
    std::vector<float> shared(groups),sum(groups);std::vector<std::uint32_t> count(groups);
    for(std::size_t i=0;i<values.size();++i) {shared[group[i]]+=values[i];++count[group[i]];}
    for(std::size_t i=0;i<shared.size();++i)shared[i]/=float(count[i]);
    for(unsigned pass=0;pass<2;++pass) {
        std::fill(sum.begin(),sum.end(),0.f);std::fill(count.begin(),count.end(),0u);
        for(std::size_t i=0;i+2<mesh.indices.size();i+=3) {
            const std::uint32_t corners[3]{group[mesh.indices[i]],group[mesh.indices[i+1]],group[mesh.indices[i+2]]};
            for(unsigned c=0;c<3;++c) {
                sum[corners[c]]+=shared[corners[(c+1)%3]]+shared[corners[(c+2)%3]];count[corners[c]]+=2;
            }
        }
        for(std::size_t i=0;i<shared.size();++i)if(count[i])shared[i]=.5f*shared[i]+.5f*sum[i]/float(count[i]);
    }
    for(std::size_t i=0;i<values.size();++i)values[i]=std::clamp(shared[group[i]],nearest,reach);
    // Openness the same way, among measured vertices only: the rest stay open.
    std::vector<float> open_shared(groups),open_sum(groups),open_count(groups);
    std::fill(count.begin(),count.end(),0u);
    for(std::size_t i=0;i<values.size();++i)if(measured[i]) {open_shared[group[i]]+=opens[i];++count[group[i]];}
    std::vector<unsigned char> group_measured(groups);
    for(std::size_t g=0;g<groups;++g)if(count[g]) {open_shared[g]/=float(count[g]);group_measured[g]=1;}
    for(unsigned pass=0;pass<2;++pass) {
        std::fill(open_sum.begin(),open_sum.end(),0.f);std::fill(open_count.begin(),open_count.end(),0.f);
        for(std::size_t i=0;i+2<mesh.indices.size();i+=3) {
            const std::uint32_t corners[3]{group[mesh.indices[i]],group[mesh.indices[i+1]],group[mesh.indices[i+2]]};
            for(unsigned c=0;c<3;++c)for(unsigned o=1;o<3;++o) {
                const auto other=corners[(c+o)%3];
                if(group_measured[corners[c]] && group_measured[other]) {open_sum[corners[c]]+=open_shared[other];open_count[corners[c]]+=1;}
            }
        }
        for(std::size_t g=0;g<groups;++g)if(open_count[g]>0)open_shared[g]=.5f*open_shared[g]+.5f*open_sum[g]/open_count[g];
    }
    SkinDepth result;result.thickness=std::move(values);result.open.resize(result.thickness.size());
    for(std::size_t i=0;i<result.open.size();++i)result.open[i]=group_measured[group[i]] ? std::clamp(open_shared[group[i]],0.f,1.f) : 1.f;
    return result;
}
}
