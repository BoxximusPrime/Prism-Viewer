#include "finite.h"
#include "occlusion.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <xmmintrin.h>

namespace prism {
using namespace DirectX;
namespace {
constexpr float depth_margin=1e-4f;
bool finite(XMFLOAT4 p) {return is_finite(p.x) && is_finite(p.y) && is_finite(p.z) && is_finite(p.w);}
float edge(XMFLOAT3 a,XMFLOAT3 b,float x,float y) {return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);}
}

std::vector<OccluderTriangle> occluder_triangles(const MeshData& mesh,std::span<const MeshSection> sections) {
    constexpr std::size_t limit=128;
    std::vector<OccluderTriangle> result;result.reserve(std::min(limit,mesh.indices.size()/3));
    const auto larger=[](const auto& a,const auto& b) {return a.area>b.area;};
    for(std::size_t s=0;s<sections.size();++s) {
        const auto& section=sections[s];
        for(std::uint32_t i=0;i+2<section.index_count;i+=3) {
            OccluderTriangle t; t.section=std::uint32_t(s);
            t.a=mesh.vertices[mesh.indices[section.first_index+i]].position;
            t.b=mesh.vertices[mesh.indices[section.first_index+i+1]].position;
            t.c=mesh.vertices[mesh.indices[section.first_index+i+2]].position;
            t.area=XMVectorGetX(XMVector3LengthSq(XMVector3Cross(XMLoadFloat3(&t.b)-XMLoadFloat3(&t.a),XMLoadFloat3(&t.c)-XMLoadFloat3(&t.a))));
            if(!is_finite(t.area) || t.area<=1e-12f) continue;
            if(result.size()==limit) {
                if(t.area<=result.front().area) continue;
                std::pop_heap(result.begin(),result.end(),larger);result.pop_back();
            }
            result.push_back(t);std::push_heap(result.begin(),result.end(),larger);
        }
    }
    std::sort(result.begin(),result.end(),larger);
    const auto equal=[](XMFLOAT3 a,XMFLOAT3 b) {return a.x==b.x && a.y==b.y && a.z==b.z;};
    // Joining exact shared edges prevents artificial holes along a wall's triangulation.
    for(std::size_t i=0;i<result.size();++i) {
        auto& a=result[i];if(a.quad) continue;
        for(std::size_t j=i+1;j<result.size();++j) {
            const auto b=result[j];if(b.quad || b.section!=a.section) continue;
            const XMFLOAT3 av[]{a.a,a.b,a.c},bv[]{b.a,b.b,b.c};bool joined=false;
            for(unsigned x=0;x<3 && !joined;++x) for(unsigned y=0;y<3 && !joined;++y)
                if(equal(av[x],bv[(y+1)%3]) && equal(av[(x+1)%3],bv[y])) {
                    a.a=av[x];a.b=bv[(y+2)%3];a.c=av[(x+1)%3];a.d=av[(x+2)%3];a.quad=true;
                    result.erase(result.begin()+j);joined=true;
                }
            if(joined) break;
        }
    }
    return result;
}

bool occluder_material(const FaceMaterial& face) {
    if(face.hidden || face.terrain || face.alpha_blend || face.alpha_mask || face.color.w<.999f) return false;
    if(!face.surface) return true;
    const auto& surface=*face.surface;
    if(surface.model==material::SurfaceModel::terrain || surface.pbr_unresolved) return false;
    return surface.alpha==material::SurfaceAlpha::opaque || surface.alpha==material::SurfaceAlpha::automatic;
}
bool occluder_double_sided(const FaceMaterial& face) {return !face.surface || face.surface->double_sided;}

void OcclusionBuffer::clear(FXMMATRIX view_projection) {
    XMStoreFloat4x4(&view_projection_,view_projection);depth_.fill(1.f);work_=0;budget_exhausted_=false;
}
OcclusionBuffer::Bounds OcclusionBuffer::project(XMFLOAT4 sphere) const {
    Bounds result;
    if(!finite(sphere) || sphere.w<0) return result;
    const auto vp=XMLoadFloat4x4(&view_projection_);
    const float radius=sphere.w+std::max(.001f,sphere.w*1e-5f);
    float x0=1.f,y0=1.f,x1=-1.f,y1=-1.f,nearest=1.f;
    for(unsigned i=0;i<8;++i) {
        XMFLOAT4 p;XMStoreFloat4(&p,XMVector3Transform(XMVectorSet(sphere.x+(i&1 ? radius:-radius),sphere.y+(i&2 ? radius:-radius),sphere.z+(i&4 ? radius:-radius),1),vp));
        // A near-plane intersection or invalid bound must remain visible.
        if(!finite(p) || p.w<=.001f || p.z<=0) return result;
        const float x=p.x/p.w,y=p.y/p.w,z=p.z/p.w;
        if(!is_finite(x) || !is_finite(y) || !is_finite(z)) return result;
        x0=std::min(x0,x);x1=std::max(x1,x);y0=std::min(y0,y);y1=std::max(y1,y);nearest=std::min(nearest,z);
    }
    if(x1<-1 || x0>1 || y1<-1 || y0>1 || nearest>1) return result;
    const auto coordinate=[](float ndc) {return std::clamp((ndc*.5f+.5f)*extent,0.f,float(extent-1));};
    result.x0=std::max(0,int(std::floor(coordinate(x0)))-1);result.x1=std::min(int(extent-1),int(std::ceil(coordinate(x1)))+1);
    result.y0=std::max(0,int(std::floor(coordinate(-y1)))-1);result.y1=std::min(int(extent-1),int(std::ceil(coordinate(-y0)))+1);
    result.depth=nearest-depth_margin;result.valid=true;return result;
}
bool OcclusionBuffer::rasterize(const OccluderTriangle& triangle,FXMMATRIX world_clip,bool double_sided) {
    XMFLOAT3 p[4];const XMFLOAT3 input[]{triangle.a,triangle.b,triangle.c,triangle.d};
    const unsigned count=triangle.quad ? 4:3;
    for(unsigned i=0;i<count;++i) {
        XMFLOAT4 v;XMStoreFloat4(&v,XMVector3Transform(XMLoadFloat3(&input[i]),world_clip));
        // Skipping clipped triangles is conservative and bounds raster setup work.
        if(!finite(v) || v.w<=.001f || v.z<=0 || v.z>=v.w) return false;
        p[i]={(v.x/v.w*.5f+.5f)*extent,(-v.y/v.w*.5f+.5f)*extent,v.z/v.w};
        if(!is_finite(p[i].x) || !is_finite(p[i].y)) return false;
    }
    float area=edge(p[0],p[1],p[2].x,p[2].y);
    if(!is_finite(area) || std::abs(area)<1e-5f || (!double_sided && area>=0)) return false;
    if(area<0) {std::swap(p[1],p[count-1]);area=-area;}
    if(triangle.quad) for(unsigned i=0;i<4;++i) if(edge(p[i],p[(i+1)%4],p[(i+2)%4].x,p[(i+2)%4].y)<=1e-5f) {
        auto a=triangle,b=triangle;a.quad=b.quad=false;b.b=triangle.c;b.c=triangle.d;
        const bool first=rasterize(a,world_clip,double_sided),second=rasterize(b,world_clip,double_sided);return first || second;
    }
    const auto lower=[](float x) {return int(std::floor(std::clamp(x,0.f,float(extent))));};
    const auto upper=[](float x) {return int(std::ceil(std::clamp(x,0.f,float(extent))))-1;};
    float min_x=p[0].x,max_x=p[0].x,min_y=p[0].y,max_y=p[0].y,farthest=p[0].z;
    for(unsigned i=1;i<count;++i) {min_x=std::min(min_x,p[i].x);max_x=std::max(max_x,p[i].x);min_y=std::min(min_y,p[i].y);max_y=std::max(max_y,p[i].y);farthest=std::max(farthest,p[i].z);}
    const int x0=lower(min_x),x1=upper(max_x),y0=lower(min_y),y1=upper(max_y);
    if(x0>x1 || y0>y1) return false;
    const unsigned cells=unsigned((x1-x0+1)*(y1-y0+1));
    if(cells>cell_budget-work_) {budget_exhausted_=true;return false;}
    work_+=cells;
    const float bias=std::max(.001f,area*1e-6f);
    float starts[4]{0,0,0,std::numeric_limits<float>::infinity()},steps_x[4]{},steps_y[4]{};
    for(unsigned i=0;i<count;++i) {
        const auto a=p[i],b=p[(i+1)%count];steps_x[i]=a.y-b.y;steps_y[i]=b.x-a.x;
        starts[i]=edge(a,b,float(x0),float(y0))+std::min(0.f,steps_x[i])+std::min(0.f,steps_y[i]);
    }
    const auto start=_mm_loadu_ps(starts),dx=_mm_loadu_ps(steps_x),dy=_mm_loadu_ps(steps_y),threshold=_mm_set1_ps(bias);
    bool written=false;
    for(int y=y0;y<=y1;++y) {
      const auto row=_mm_add_ps(start,_mm_mul_ps(dy,_mm_set1_ps(float(y-y0))));
      for(int x=x0;x<=x1;++x) {
        const auto minimum=_mm_add_ps(row,_mm_mul_ps(dx,_mm_set1_ps(float(x-x0))));
        const bool covered=_mm_movemask_ps(_mm_cmpgt_ps(minimum,threshold))==15;
        // Full-cell coverage and farthest depth keep holes and silhouettes visible.
        if(covered) {auto& depth=depth_[y*extent+x];depth=std::min(depth,farthest+depth_margin);written=true;}
      }
    }
    return written;
}
void OcclusionBuffer::build() {
    for(unsigned level=1;level<levels;++level) {
        const unsigned size=extent>>level,previous=size*2;
        if(size==1) {
            const auto p=offsets[level-1];depth_[offsets[level]]=std::max({depth_[p],depth_[p+1],depth_[p+2],depth_[p+3]});continue;
        }
        for(unsigned y=0;y<size;++y) for(unsigned x=0;x<size;x+=2) {
            const unsigned p=offsets[level-1]+y*2*previous+x*2;
            const auto columns=_mm_max_ps(_mm_loadu_ps(depth_.data()+p),_mm_loadu_ps(depth_.data()+p+previous));
            const auto pairs=_mm_max_ps(columns,_mm_shuffle_ps(columns,columns,_MM_SHUFFLE(2,3,0,1)));
            depth_[offsets[level]+y*size+x]=_mm_cvtss_f32(pairs);
            depth_[offsets[level]+y*size+x+1]=_mm_cvtss_f32(_mm_shuffle_ps(pairs,pairs,_MM_SHUFFLE(2,2,2,2)));
        }
    }
}
bool OcclusionBuffer::occluded(const Bounds& bounds) const {
    if(!bounds.valid) return false;
    unsigned level=0;
    while(level+1<levels && ((bounds.x1>>level)-(bounds.x0>>level)>3 || (bounds.y1>>level)-(bounds.y0>>level)>3)) ++level;
    const unsigned size=extent>>level;
    for(int y=bounds.y0>>level;y<=bounds.y1>>level;++y) for(int x=bounds.x0>>level;x<=bounds.x1>>level;++x)
        if(bounds.depth<=depth_[offsets[level]+y*size+x]) return false;
    return true;
}
}
