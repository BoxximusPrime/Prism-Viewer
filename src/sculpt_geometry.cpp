#include "sculpt_geometry.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace prism::world {
namespace {
using DirectX::XMFLOAT3;
XMFLOAT3 subtract(const XMFLOAT3& a,const XMFLOAT3& b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
XMFLOAT3 cross(const XMFLOAT3& a,const XMFLOAT3& b) {
    return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
}
std::optional<MeshData> make_sculpt(const texture::Image& image,std::uint8_t flags) {
    const auto type=flags&7; const bool invert=(flags&0x40)!=0, mirror=(flags&0x80)!=0;
    if (type<1 || type>4 || (flags&~std::uint8_t(0xc7)) || !image.width || !image.height ||
        image.width>2048 || image.height>2048 || image.rgba.size()!=std::uint64_t(image.width)*image.height*4) return std::nullopt;
    const auto budget=std::min<std::uint32_t>(1024,std::max<std::uint32_t>(16,image.width*image.height/4));
    const auto aspect=float(image.width)/float(image.height);
    auto rows=std::max(4u,unsigned(std::sqrt(float(budget)/aspect)));
    const auto columns=std::max(4u,budget/rows); rows=std::max(4u,budget/columns);
    const auto stride=columns+1;
    const auto count=std::size_t(rows+1)*stride;
    MeshData mesh; mesh.name="sculpt map"; mesh.vertices.resize(count);
    const bool reverse=invert!=mirror;
    for (unsigned row=0;row<=rows;++row) for (unsigned column=0;column<=columns;++column) {
        const auto input_column=reverse ? columns-column : column;
        auto x=unsigned(std::uint64_t(input_column)*image.width/columns);
        auto y=unsigned(std::uint64_t(row)*image.height/rows);
        if (type==1 && (y==0 || y==image.height)) x=image.width/2;
        if (y==image.height) y=type==2 ? 0 : image.height-1;
        if (x==image.width) x=(type==1 || type==2 || type==4) ? 0 : image.width-1;
        const auto at=(std::size_t(image.height-1-y)*image.width+x)*4;
        float px=image.rgba[at]/255.f-.5f, py=image.rgba[at+1]/255.f-.5f, pz=image.rgba[at+2]/255.f-.5f;
        if (mirror) px=-px;
        mesh.vertices[std::size_t(row)*stride+column]={{px,pz,-py},{0,1,0},
            {float(input_column)/columns,float(row)/rows}};
    }
    mesh.indices.reserve(std::size_t(rows)*columns*6);
    for (unsigned y=0;y<rows;++y) for (unsigned x=0;x<columns;++x) {
        const auto a=y*stride+x, b=a+1, c=a+stride, d=c+1;
        mesh.indices.insert(mesh.indices.end(),{a,d,c,a,b,d});
    }
    // Join only topological seams and poles. Distinct coincident surfaces
    // should not acquire each other's normals.
    std::vector<std::uint32_t> parents(count); std::iota(parents.begin(),parents.end(),0);
    const auto root=[&](std::uint32_t index) {
        while (parents[index]!=index) { parents[index]=parents[parents[index]]; index=parents[index]; }
        return index;
    };
    const auto join=[&](std::uint32_t a,std::uint32_t b) { a=root(a); b=root(b); if (a!=b) parents[b]=a; };
    if (type==1 || type==2 || type==4) for (unsigned y=0;y<=rows;++y) join(y*stride,y*stride+columns);
    if (type==2) for (unsigned x=0;x<=columns;++x) join(x,rows*stride+x);
    if (type==1) for (unsigned x=1;x<=columns;++x) { join(0,x); join(rows*stride,rows*stride+x); }
    std::vector<XMFLOAT3> sums(count); bool has_area=false;
    for (std::size_t i=0;i<mesh.indices.size();i+=3) {
        const auto a=mesh.indices[i], b=mesh.indices[i+1], c=mesh.indices[i+2];
        const auto n=cross(subtract(mesh.vertices[b].position,mesh.vertices[a].position),
                           subtract(mesh.vertices[c].position,mesh.vertices[a].position));
        if (n.x*n.x+n.y*n.y+n.z*n.z>1e-16f) has_area=true;
        for (auto index:{a,b,c}) { auto& sum=sums[root(index)]; sum.x+=n.x; sum.y+=n.y; sum.z+=n.z; }
    }
    if (!has_area) return std::nullopt;
    for (std::size_t i=0;i<count;++i) {
        const auto n=sums[root(std::uint32_t(i))]; const auto length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if (length>1e-12f) mesh.vertices[i].normal={n.x/length,n.y/length,n.z/length};
    }
    mesh.sections.push_back({0,std::uint32_t(mesh.vertices.size()),0,std::uint32_t(mesh.indices.size())});
    return mesh;
}
}
