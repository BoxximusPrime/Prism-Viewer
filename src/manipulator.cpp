#include "manipulator.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>

namespace prism::build {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
Vec3 operator+(const Vec3& a,const Vec3& b) {return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
Vec3 operator-(const Vec3& a,const Vec3& b) {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
Vec3 operator*(const Vec3& a,float s) {return {a[0]*s,a[1]*s,a[2]*s};}
Vec3 operator-(const Vec3& a) {return {-a[0],-a[1],-a[2]};}
float dot(const Vec3& a,const Vec3& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
Vec3 cross(const Vec3& a,const Vec3& b) {return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
float length(const Vec3& a) {return std::sqrt(dot(a,a));}
Vec3 normalize(const Vec3& a) {const float l=length(a);return l>1e-12f ? a*(1/l) : Vec3{0,0,0};}
Vec3 unit(unsigned axis) {Vec3 v{};v[axis]=1;return v;}
Quat normalize(const Quat& q) {
    const float l=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    return l>1e-12f ? Quat{q[0]/l,q[1]/l,q[2]/l,q[3]/l} : Quat{0,0,0,1};
}
Quat axis_angle(const Vec3& axis,float angle) {
    const auto a=normalize(axis)*std::sin(angle/2);return {a[0],a[1],a[2],std::cos(angle/2)};
}
// The shortest rotation taking direction `from` to `to`.
Quat between(const Vec3& from,const Vec3& to) {
    const auto a=normalize(from),b=normalize(to);const float c=dot(a,b);
    if(c<-.9999f) {
        auto axis=cross(a,{1,0,0});if(length(axis)<.01f)axis=cross(a,{0,1,0});
        return axis_angle(axis,pi);
    }
    const auto v=cross(a,b);return normalize(Quat{v[0],v[1],v[2],1+c});
}
DirectX::XMFLOAT3 prism_point(const Vec3& v) {return {v[0],v[2],-v[1]};}
Vec3 world_point(const DirectX::XMFLOAT3& p) {return {p.x,-p.z,p.y};}

// The camera as these handles need it: screen positions, rays and the size of a pixel.
struct Lens {
    Vec3 eye,forward,right,up;
    float width,height,cot,aspect,dpi;
    bool hud=false;float zoom=1,near_depth=-1;
    explicit Lens(const View& view) : width(float(std::max(1u,view.width))),height(float(std::max(1u,view.height))),
        cot(1/std::tan(pi/6)),dpi(view.dpi>0 && std::isfinite(view.dpi) ? view.dpi : 1.f) {
        aspect=width/height;
        if(view.hud) {
            // Orthographic: every ray runs along X. An eye far back keeps "toward the eye" (and facing) right.
            hud=true;zoom=view.zoom>0 && std::isfinite(view.zoom) ? view.zoom : 1.f;near_depth=std::isfinite(view.near_depth) ? view.near_depth : -1.f;
            forward={1,0,0};right={0,-1,0};up={0,0,1};eye=forward*-1e4f;
            return;
        }
        const auto& c=view.camera;
        const DirectX::XMFLOAT3 f{std::sin(c.yaw)*std::cos(c.pitch),std::sin(c.pitch),std::cos(c.yaw)*std::cos(c.pitch)};
        eye=world_point(c.position);forward=normalize(world_point(f));
        // Screen right is forward x the renderer's up, carried into world coordinates.
        right=normalize(cross(forward,world_point({0,1,0})));up=cross(right,forward);
    }
    std::optional<std::array<float,3>> project(const Vec3& p) const {
        if(hud) {
            const float x=dot(p,right)*2*zoom/aspect,y=dot(p,up)*2*zoom;
            return std::array<float,3>{(x+1)*.5f*width,(1-y)*.5f*height,dot(p,forward)-near_depth+1};
        }
        const auto v=p-eye;const float z=dot(v,forward);
        if(z<.05f)return std::nullopt;
        const float x=dot(v,right)*cot/aspect/z,y=dot(v,up)*cot/z;
        return std::array<float,3>{(x+1)*.5f*width,(1-y)*.5f*height,z};
    }
    // Metres covered by one 96-dpi pixel at the depth of `p`.
    float pixel(const Vec3& p) const {return hud ? dpi/(zoom*height) : 2*std::max(dot(p-eye,forward),.05f)/(cot*height)*dpi;}
    // Where a pointer's ray starts: the eye, or on the HUD the point under the pointer at the near plane.
    Vec3 origin(float x,float y) const {
        if(!hud)return eye;
        return forward*near_depth+right*((x/width-.5f)*aspect/zoom)+up*((.5f-y/height)/zoom);
    }
    Vec3 ray(float x,float y) const {
        if(hud)return forward;
        const float nx=x/width*2-1,ny=1-y/height*2;
        return normalize(forward+right*(nx*aspect/cot)+up*(ny/cot));
    }
    Vec3 toward_eye(const Vec3& p) const {return normalize(eye-p);}
};
struct Ray {Vec3 origin,direction;};
// Parameter along the line (point, axis) closest to the ray; nullopt when they are nearly parallel
// or the closest point is behind the eye or far away.
std::optional<float> line_param(const Ray& ray,const Vec3& point,const Vec3& axis) {
    const auto w=point-ray.origin;const float b=dot(axis,ray.direction);const float denom=1-b*b;
    if(denom<1e-4f)return std::nullopt;
    const float dw=dot(ray.direction,w),aw=dot(axis,w);
    const float t=(dw-b*aw)/denom;
    if(t<.05f || t>2048)return std::nullopt;
    return (b*dw-aw)/denom;
}
std::optional<Vec3> plane_hit(const Ray& ray,const Vec3& point,const Vec3& normal) {
    const float d=dot(ray.direction,normal);
    if(std::abs(d)<.02f)return std::nullopt;
    const float t=dot(point-ray.origin,normal)/d;
    if(t<.05f || t>2048)return std::nullopt;
    return ray.origin+ray.direction*t;
}
float segment_distance(float px,float py,const std::array<float,3>& a,const std::array<float,3>& b) {
    const float dx=b[0]-a[0],dy=b[1]-a[1],l=dx*dx+dy*dy;
    const float t=l>0 ? std::clamp(((px-a[0])*dx+(py-a[1])*dy)/l,0.f,1.f) : 0.f;
    return std::hypot(px-a[0]-dx*t,py-a[1]-dy*t);
}
bool inside(float px,float py,std::span<const std::array<float,3>> polygon) {
    bool in=false;
    for(std::size_t i=0,j=polygon.size()-1;i<polygon.size();j=i++) {
        const auto& a=polygon[i];const auto& b=polygon[j];
        if((a[1]>py)!=(b[1]>py) && px<(b[0]-a[0])*(py-a[1])/(b[1]-a[1])+a[0])in=!in;
    }
    return in;
}

// Handle layout, in 96-dpi pixels at the manipulator's centre.
constexpr float arrow_start=20,arrow_length=112,cone_length=20,cone_radius=6.5f;
constexpr float plane_near=28,plane_far=52,center_half=6;
constexpr float ring_radius=96,view_ring_radius=114;
constexpr float face_half=5.5f,corner_half=4.5f,tolerance=7;
constexpr float snap_pixels=12;
// The reference viewer refuses moves of more than 48 m from where a drag began.
constexpr float max_drag=48;
constexpr std::uint32_t rgba(unsigned r,unsigned g,unsigned b,unsigned a=255) {return r|(g<<8)|(b<<16)|(a<<24);}
constexpr std::uint32_t axis_colors[3]{rgba(229,83,75),rgba(87,196,110),rgba(74,143,240)};
constexpr std::uint32_t white=rgba(236,238,236),box_color=rgba(220,224,220,150);
std::uint32_t with_alpha(std::uint32_t c,float alpha) {return (c&0xffffffu)|(std::uint32_t(std::clamp(alpha,0.f,1.f)*255+.5f)<<24);}
std::uint32_t scaled(std::uint32_t c,float s) {
    const auto channel=[&](unsigned shift){return std::min(255u,unsigned(float((c>>shift)&255)*s+.5f));};
    return channel(0)|(channel(8)<<8)|(channel(16)<<16)|(c&0xff000000u);
}
std::uint32_t highlight(std::uint32_t c) {
    const auto mix=[&](unsigned shift,unsigned to){return unsigned(float((c>>shift)&255)*.4f+float(to)*.6f+.5f);};
    return mix(0,255)|(mix(8,236)<<8)|(mix(16,128)<<16)|(c&0xff000000u);
}

struct Frame {Vec3 axes[3];};
Frame handle_frame(const Target& target,bool local) {
    Frame frame;for(unsigned i=0;i<3;++i)frame.axes[i]=local ? rotate(target.rotation,unit(i)) : unit(i);
    return frame;
}
Vec3 box_point(const Target& target,const Vec3& local) {return target.position+rotate(target.rotation,local);}
Vec3 corner_local(const Target& target,unsigned bits) {
    Vec3 local=target.box_center;
    for(unsigned i=0;i<3;++i)local[i]+=(bits>>i&1 ? 1.f : -1.f)*target.box_half[i];
    return local;
}
// An arrow points along its axis on whichever side faces the eye.
Vec3 facing(const Vec3& axis,const Vec3& center,const Lens& lens) {return dot(axis,lens.eye-center)>=0 ? axis : -axis;}
Vec3 ring_point(const Vec3& center,const Vec3& axis,float radius,float angle) {
    auto u=cross(axis,{0,0,1});if(length(u)<.1f)u=cross(axis,{1,0,0});
    u=normalize(u);const auto v=cross(axis,u);
    return center+(u*std::cos(angle)+v*std::sin(angle))*radius;
}
constexpr unsigned ring_segments=72;

struct Mesh {
    std::vector<OverlayVertex>& out;
    const Lens& lens;
    void triangle(const Vec3& a,const Vec3& b,const Vec3& c,std::uint32_t color) {
        for(const auto* p:{&a,&b,&c})out.push_back({prism_point(*p),color});
    }
    void quad(const Vec3& a,const Vec3& b,const Vec3& c,const Vec3& d,std::uint32_t color) {triangle(a,b,c,color);triangle(a,c,d,color);}
    // A screen-facing strip `width` 96-dpi pixels wide.
    void line(const Vec3& a,const Vec3& b,float width,std::uint32_t color) {
        const auto mid=(a+b)*.5f;auto side=cross(b-a,lens.eye-mid);
        if(length(side)<1e-9f)return;
        side=normalize(side);
        const auto sa=side*(lens.pixel(a)*width*.5f),sb=side*(lens.pixel(b)*width*.5f);
        quad(a-sa,b-sb,b+sb,a+sa,color);
    }
    void cone(const Vec3& base,const Vec3& tip,float radius,std::uint32_t color) {
        const auto axis=normalize(tip-base);auto u=cross(axis,{0,0,1});if(length(u)<.1f)u=cross(axis,{1,0,0});
        u=normalize(u);const auto v=cross(axis,u);
        constexpr unsigned sides=16;
        for(unsigned i=0;i<sides;++i) {
            const float a0=2*pi*float(i)/sides,a1=2*pi*float(i+1)/sides;
            const auto r0=u*std::cos(a0)+v*std::sin(a0),r1=u*std::cos(a1)+v*std::sin(a1);
            const auto p0=base+r0*radius,p1=base+r1*radius;
            const auto normal=normalize(r0+r1+axis*.35f);
            const float light=.55f+.45f*std::max(0.f,dot(normal,lens.toward_eye(base)));
            triangle(p0,p1,tip,scaled(color,light));
            triangle(p1,p0,base,scaled(color,.5f));
        }
    }
    void box(const Vec3& center,const Vec3 (&axes)[3],float half,std::uint32_t color) {
        for(unsigned i=0;i<3;++i)for(const float s:{-1.f,1.f}) {
            const auto n=axes[i]*s,a=axes[(i+1)%3]*half,b=axes[(i+2)%3]*half,c=center+n*half;
            const float light=.55f+.45f*std::max(0.f,dot(n,lens.toward_eye(center)));
            quad(c-a-b,c+a-b,c+a+b,c-a+b,scaled(color,light));
        }
    }
    void disc(const Vec3& center,const Vec3& axis,float radius,std::uint32_t color) {
        for(unsigned i=0;i<ring_segments;++i)
            triangle(center,ring_point(center,axis,radius,2*pi*float(i)/ring_segments),
                     ring_point(center,axis,radius,2*pi*float(i+1)/ring_segments),color);
    }
    // The front half of a ring, or all of it with the back half faint.
    void ring(const Vec3& center,const Vec3& axis,float radius,float width,std::uint32_t color,bool whole) {
        const auto toward=lens.toward_eye(center);
        for(unsigned i=0;i<ring_segments;++i) {
            const auto a=ring_point(center,axis,radius,2*pi*float(i)/ring_segments);
            const auto b=ring_point(center,axis,radius,2*pi*float(i+1)/ring_segments);
            const bool front=dot((a+b)*.5f-center,toward)>=-.02f*radius;
            if(front)line(a,b,width,color);
            else if(whole)line(a,b,width*.75f,with_alpha(color,.3f));
        }
    }
};

// Snapping step for a length on screen at `pixel` metres per pixel: the grid unit halved or doubled
// until one step is a comfortable distance on screen.
float snap_step(float grid,float pixel) {
    float step=grid>0 && std::isfinite(grid) ? grid : 1.f;
    for(unsigned i=0;i<10 && step/pixel<snap_pixels;++i)step*=2;
    for(unsigned i=0;i<10 && step*.5f/pixel>=snap_pixels;++i)step*=.5f;
    return step;
}
float snapped(float value,float step) {return std::round(value/step)*step;}
}

Quat multiply(const Quat& a,const Quat& b) {
    return {a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1],a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0],
            a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3],a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]};
}
Vec3 rotate(const Quat& q,const Vec3& v) {
    const Vec3 u{q[0],q[1],q[2]};const auto t=cross(u,v)*2;
    return v+t*q[3]+cross(u,t);
}
Vec3 euler(const Quat& q) {
    const float x=q[0],y=q[1],z=q[2],w=q[3];
    return {std::atan2(2*(w*x+y*z),1-2*(x*x+y*y)),std::asin(std::clamp(2*(w*y-z*x),-1.f,1.f)),std::atan2(2*(w*z+x*y),1-2*(y*y+z*z))};
}

Quat from_euler(const Vec3& a) {
    // Rz(yaw) * Ry(pitch) * Rx(roll), the inverse of euler().
    return normalize(multiply(axis_angle({0,0,1},a[2]),multiply(axis_angle({0,1,0},a[1]),axis_angle({1,0,0},a[0]))));
}

Placement apply(const Transform& t,const Target& start,const Placement& part) {
    Placement out=part;
    if(t.scale!=Vec3{1,1,1}) {
        const auto inverse=conjugate(start.rotation);
        const auto local=rotate(inverse,part.position-start.position);
        Vec3 moved;for(unsigned i=0;i<3;++i)moved[i]=t.anchor[i]+t.scale[i]*(local[i]-t.anchor[i]);
        out.position=start.position+rotate(start.rotation,moved);
        // Each of the part's own axes stretches by how much the target's frame stretches along it.
        const auto relative=multiply(inverse,part.rotation);
        for(unsigned k=0;k<3;++k) {
            const auto axis=rotate(relative,unit(k));
            out.scale[k]=part.scale[k]*length(Vec3{axis[0]*t.scale[0],axis[1]*t.scale[1],axis[2]*t.scale[2]});
        }
    }
    if(t.rotation!=Quat{0,0,0,1}) {
        out.position=t.pivot+rotate(t.rotation,out.position-t.pivot);
        out.rotation=normalize(multiply(t.rotation,out.rotation));
    }
    out.position=out.position+t.translation;
    return out;
}

Handle Manipulator::hit(const View& view,const Target& target,const Settings& settings,float x,float y) const {
    const Lens lens(view);const auto c=target.position;const float px=lens.pixel(c);
    const auto center=lens.project(c);
    Handle best;float best_score=tolerance;
    const auto consider=[&](Handle handle,float score){if(score<best_score){best_score=score;best=handle;}};
    if(settings.tool==Tool::move) {
        if(!center)return {};
        const auto frame=handle_frame(target,settings.local);
        if(std::abs(x-(*center)[0])<=center_half+3 && std::abs(y-(*center)[1])<=center_half+3)consider({Part::center},-2);
        for(unsigned i=0;i<3;++i) {
            const auto d=facing(frame.axes[i],c,lens);
            const auto a=lens.project(c+d*(arrow_start*px)),b=lens.project(c+d*((arrow_length+cone_length*.5f)*px));
            if(!a || !b || std::hypot((*b)[0]-(*center)[0],(*b)[1]-(*center)[1])<24)continue;
            consider({Part::axis,std::uint8_t(i)},segment_distance(x,y,*a,*b));
        }
        for(unsigned i=0;i<3;++i) {
            if(std::abs(dot(frame.axes[i],lens.toward_eye(c)))<.18f)continue;
            const auto u=facing(frame.axes[(i+1)%3],c,lens),v=facing(frame.axes[(i+2)%3],c,lens);
            std::array<std::array<float,3>,4> corners;bool ok=true;
            const float n=plane_near*px,f=plane_far*px;
            const Vec3 points[4]{c+u*n+v*n,c+u*f+v*n,c+u*f+v*f,c+u*n+v*f};
            for(unsigned k=0;k<4;++k){const auto p=lens.project(points[k]);if(!p){ok=false;break;}corners[k]=*p;}
            if(ok && inside(x,y,corners))consider({Part::plane,std::uint8_t(i)},-1);
        }
    } else if(settings.tool==Tool::rotate) {
        if(!center)return {};
        const auto frame=handle_frame(target,settings.local);
        const auto toward=lens.toward_eye(c);
        const auto ring_distance=[&](const Vec3& axis,float radius,bool front_only) {
            float distance=1e9f;
            for(unsigned k=0;k<ring_segments;++k) {
                const auto a=ring_point(c,axis,radius,2*pi*float(k)/ring_segments),b=ring_point(c,axis,radius,2*pi*float(k+1)/ring_segments);
                if(front_only && dot((a+b)*.5f-c,toward)<-.02f*radius)continue;
                const auto pa=lens.project(a),pb=lens.project(b);
                if(pa && pb)distance=std::min(distance,segment_distance(x,y,*pa,*pb));
            }
            return distance;
        };
        for(unsigned i=0;i<3;++i)consider({Part::ring,std::uint8_t(i)},ring_distance(frame.axes[i],ring_radius*px,true));
        consider({Part::view_ring},ring_distance(toward,view_ring_radius*px,false)+.5f);
        if(!best && std::hypot(x-(*center)[0],y-(*center)[1])<ring_radius*lens.dpi)consider({Part::trackball},tolerance-.01f);
    } else {
        Vec3 axes[3];for(unsigned i=0;i<3;++i)axes[i]=rotate(target.rotation,unit(i));
        float nearest=1e9f;
        const auto handle=[&](Handle candidate,const Vec3& local,float half) {
            const auto p=box_point(target,local);const auto s=lens.project(p);if(!s)return;
            const float d=std::max(std::abs(x-(*s)[0]),std::abs(y-(*s)[1]));
            if(d>half+4)return;
            // Overlapping handles go to the one nearest the eye.
            if((*s)[2]<nearest){nearest=(*s)[2];best=candidate;best_score=0;}
        };
        for(unsigned bits=0;bits<8;++bits)handle({Part::corner,std::uint8_t(bits)},corner_local(target,bits),corner_half);
        if(settings.faces)for(unsigned i=0;i<3;++i)for(const int sign:{-1,1}) {
            auto local=target.box_center;local[i]+=float(sign)*target.box_half[i];
            handle({Part::face,std::uint8_t(i),std::int8_t(sign)},local,face_half);
        }
    }
    return best;
}

void Manipulator::draw(std::vector<OverlayVertex>& out,const View& view,const Target& target,const Settings& settings,Handle hover) const {
    const Lens lens(view);Mesh mesh{out,lens};
    const auto c=target.position;const float px=lens.pixel(c);
    if(!lens.project(c) && settings.tool!=Tool::stretch)return;
    const auto shown=[&](Handle handle){return !active_ || active_==handle;};
    const auto tint=[&](Handle handle,std::uint32_t color){return handle==hover || handle==active_ ? highlight(color) : color;};
    if(settings.tool==Tool::move) {
        const auto frame=handle_frame(target,settings.local);
        if(active_.part==Part::axis) {
            const auto& axis=frame.axes[active_.axis];
            mesh.line(c-axis*(arrow_length*px*6),c+axis*(arrow_length*px*6),1.5f,with_alpha(axis_colors[active_.axis],.55f));
        }
        if(active_.part==Part::plane)for(unsigned k=1;k<3;++k) {
            const auto& axis=frame.axes[(active_.axis+k)%3];
            mesh.line(c-axis*(arrow_length*px*6),c+axis*(arrow_length*px*6),1.5f,with_alpha(axis_colors[(active_.axis+k)%3],.55f));
        }
        for(unsigned i=0;i<3;++i) {
            const Handle handle{Part::plane,std::uint8_t(i)};
            if(!shown(handle) || std::abs(dot(frame.axes[i],lens.toward_eye(c)))<.18f)continue;
            const auto u=facing(frame.axes[(i+1)%3],c,lens),v=facing(frame.axes[(i+2)%3],c,lens);
            const float n=plane_near*px,f=plane_far*px;
            const auto color=tint(handle,axis_colors[i]);
            mesh.quad(c+u*n+v*n,c+u*f+v*n,c+u*f+v*f,c+u*n+v*f,with_alpha(color,handle==hover || handle==active_ ? .6f : .32f));
            const Vec3 edge[4]{c+u*n+v*n,c+u*f+v*n,c+u*f+v*f,c+u*n+v*f};
            for(unsigned k=0;k<4;++k)mesh.line(edge[k],edge[(k+1)%4],1.25f,color);
        }
        for(unsigned i=0;i<3;++i) {
            const Handle handle{Part::axis,std::uint8_t(i)};
            if(!shown(handle))continue;
            const auto d=facing(frame.axes[i],c,lens);
            const auto center=lens.project(c),tip=lens.project(c+d*((arrow_length+cone_length)*px));
            if(!active_ && center && tip && std::hypot((*tip)[0]-(*center)[0],(*tip)[1]-(*center)[1])<24)continue;
            const auto color=tint(handle,axis_colors[i]);const bool lit=handle==hover || handle==active_;
            mesh.line(c+d*(arrow_start*px),c+d*(arrow_length*px),lit ? 4.f : 2.75f,color);
            mesh.cone(c+d*(arrow_length*px),c+d*((arrow_length+cone_length)*px),cone_radius*px*(lit ? 1.2f : 1.f),color);
        }
        const Handle middle{Part::center};
        if(shown(middle)) {
            const auto toward=lens.toward_eye(c);const auto u=normalize(cross(toward,lens.up)),v=cross(u,toward);
            const float h=center_half*px;const auto color=tint(middle,white);
            mesh.quad(c-u*h-v*h,c+u*h-v*h,c+u*h+v*h,c-u*h+v*h,with_alpha(color,middle==hover || middle==active_ ? .85f : .55f));
        }
    } else if(settings.tool==Tool::rotate) {
        const auto frame=handle_frame(target,settings.local);
        const auto toward=lens.toward_eye(c);
        const Handle ball{Part::trackball};
        if(shown(ball))mesh.disc(c,toward,ring_radius*px,with_alpha(white,ball==hover || ball==active_ ? .16f : .07f));
        const Handle view_ring{Part::view_ring};
        if(shown(view_ring))mesh.ring(c,toward,view_ring_radius*px,view_ring==hover || view_ring==active_ ? 4.f : 2.5f,tint(view_ring,with_alpha(white,.85f)),false);
        for(unsigned i=0;i<3;++i) {
            const Handle handle{Part::ring,std::uint8_t(i)};
            if(!shown(handle))continue;
            const bool lit=handle==hover || handle==active_;
            mesh.ring(c,frame.axes[i],ring_radius*px,lit ? 4.f : 2.75f,tint(handle,axis_colors[i]),handle==active_);
        }
        if(active_.part==Part::ring || active_.part==Part::view_ring) {
            // The swept angle, as a faint wedge from where the drag began.
            const auto from=normalize(grab_-start_.position);
            const float radius=(active_.part==Part::view_ring ? view_ring_radius : ring_radius)*px;
            const auto color=active_.part==Part::view_ring ? white : axis_colors[active_.axis];
            const unsigned steps=std::max(1u,unsigned(std::abs(angle_)/(2*pi)*ring_segments));
            for(unsigned k=0;k<steps;++k) {
                const auto a=rotate(axis_angle(axis_,angle_*float(k)/float(steps)),from)*radius;
                const auto b=rotate(axis_angle(axis_,angle_*float(k+1)/float(steps)),from)*radius;
                mesh.triangle(c,c+a,c+b,with_alpha(color,.22f));
            }
            mesh.line(c,c+from*radius,1.5f,with_alpha(color,.8f));
            mesh.line(c,c+rotate(axis_angle(axis_,angle_),from)*radius,2.f,color);
        }
    } else {
        Vec3 axes[3];for(unsigned i=0;i<3;++i)axes[i]=rotate(target.rotation,unit(i));
        Vec3 corners[8];for(unsigned bits=0;bits<8;++bits)corners[bits]=box_point(target,corner_local(target,bits));
        for(unsigned bits=0;bits<8;++bits)for(unsigned i=0;i<3;++i)
            if(!(bits>>i&1))mesh.line(corners[bits],corners[bits|1u<<i],1.25f,box_color);
        for(unsigned bits=0;bits<8;++bits) {
            const Handle handle{Part::corner,std::uint8_t(bits)};
            if(!shown(handle))continue;
            mesh.box(corners[bits],axes,corner_half*lens.pixel(corners[bits])*(handle==hover || handle==active_ ? 1.3f : 1.f),tint(handle,white));
        }
        if(settings.faces)for(unsigned i=0;i<3;++i)for(const int sign:{-1,1}) {
            const Handle handle{Part::face,std::uint8_t(i),std::int8_t(sign)};
            if(!shown(handle))continue;
            auto local=target.box_center;local[i]+=float(sign)*target.box_half[i];
            const auto p=box_point(target,local);
            mesh.box(p,axes,face_half*lens.pixel(p)*(handle==hover || handle==active_ ? 1.3f : 1.f),tint(handle,axis_colors[i]));
        }
    }
}

bool Manipulator::begin(const View& view,const Target& target,const Settings& settings,Handle handle,float x,float y) {
    active_={};transform_={};
    if(!handle)return false;
    const Lens lens(view);const Ray ray{lens.origin(x,y),lens.ray(x,y)};
    const auto c=target.position;const float px=lens.pixel(c);
    start_=target;settings_=settings;pointer_={x,y};angle_=0;accumulated_={0,0,0,1};aim_from_.reset();
    const auto frame=handle_frame(target,settings.local);
    switch(handle.part) {
    case Part::axis: {
        axis_=frame.axes[handle.axis];
        const auto s=line_param(ray,c,axis_);if(!s)return false;
        grab_param_=*s;break;
    }
    case Part::plane: case Part::center: {
        axis_=handle.part==Part::plane ? frame.axes[handle.axis] : lens.forward;
        const auto hit=plane_hit(ray,c,axis_);if(!hit)return false;
        grab_=*hit;break;
    }
    case Part::ring: case Part::view_ring: {
        axis_=handle.part==Part::ring ? frame.axes[handle.axis] : -lens.toward_eye(c);
        const float radius=(handle.part==Part::ring ? ring_radius : view_ring_radius)*px;
        // The point of the ring nearest the pointer is where the drag holds it.
        float nearest=1e9f;const auto toward=lens.toward_eye(c);
        for(unsigned k=0;k<ring_segments;++k) {
            const auto p=ring_point(c,axis_,radius,2*pi*float(k)/ring_segments);
            if(handle.part==Part::ring && dot(p-c,toward)<-.02f*radius)continue;
            if(const auto s=lens.project(p)) {
                const float d=std::hypot((*s)[0]-x,(*s)[1]-y);
                if(d<nearest){nearest=d;grab_=p;}
            }
        }
        if(nearest>1e8f)return false;
        screen_ring_=std::abs(dot(ray.direction,axis_))<.25f;
        if(screen_ring_) {
            const auto tangent=normalize(cross(axis_,grab_-c));
            const auto a=lens.project(grab_),b=lens.project(grab_+tangent*(px*10));
            if(!a || !b)return false;
            const float dx=(*b)[0]-(*a)[0],dy=(*b)[1]-(*a)[1],l=std::hypot(dx,dy);
            if(l<1)return false;
            tangent_={dx/l,dy/l};ring_pixels_=radius/px*lens.dpi;
        } else {
            const auto hit=plane_hit(ray,c,axis_);if(!hit)return false;
            previous_=*hit-c;
        }
        break;
    }
    case Part::trackball: {
        const auto center=lens.project(c);if(!center)return false;
        ring_pixels_=ring_radius*lens.dpi;
        const float sx=(x-(*center)[0])/ring_pixels_,sy=((*center)[1]-y)/ring_pixels_,r=sx*sx+sy*sy;
        previous_=r<1 ? Vec3{sx,sy,std::sqrt(1-r)} : normalize(Vec3{sx,sy,0});
        break;
    }
    case Part::face: case Part::corner: {
        Vec3 local=target.box_center,outward{};
        if(handle.part==Part::face) {
            local[handle.axis]+=float(handle.sign)*target.box_half[handle.axis];
            outward[handle.axis]=float(handle.sign);extent_=target.box_half[handle.axis];
        } else {
            for(unsigned i=0;i<3;++i)outward[i]=(handle.axis>>i&1 ? 1.f : -1.f)*target.box_half[i];
            extent_=length(outward);
        }
        if(extent_<1e-5f)return false;
        axis_=normalize(rotate(target.rotation,outward));grab_=box_point(target,local);
        const auto s=line_param(ray,grab_,axis_);if(!s)return false;
        grab_param_=*s;break;
    }
    default: return false;
    }
    active_=handle;
    return true;
}

bool Manipulator::update(const View& view,float x,float y) {
    if(!active_)return false;
    const Lens lens(view);const Ray ray{lens.origin(x,y),lens.ray(x,y)};
    const auto c=start_.position;const float px=lens.pixel(c);
    auto next=Transform{};next.pivot=c;
    const auto snap_position=[&](Vec3 position,std::initializer_list<Vec3> axes) {
        if(!settings_.snap)return position;
        const float step=snap_step(settings_.grid,px);
        for(const auto& axis:axes) {
            // World axes snap to whole region coordinates; an object's own axes snap the distance moved.
            const float value=settings_.local ? dot(position-c,axis) : dot(position-settings_.grid_origin,axis);
            position=position+axis*(snapped(value,step)-value);
        }
        return position;
    };
    const auto frame=handle_frame(start_,settings_.local);
    switch(active_.part) {
    case Part::axis: {
        const auto s=line_param(ray,c,axis_);if(!s)return false;
        const float delta=std::clamp(*s-grab_param_,-max_drag,max_drag);
        next.translation=snap_position(c+axis_*delta,{axis_})-c;
        break;
    }
    case Part::plane: case Part::center: {
        const auto hit=plane_hit(ray,c,axis_);if(!hit)return false;
        auto moved=*hit-grab_;
        if(length(moved)>max_drag)moved=normalize(moved)*max_drag;
        if(active_.part==Part::plane)next.translation=snap_position(c+moved,{frame.axes[(active_.axis+1)%3],frame.axes[(active_.axis+2)%3]})-c;
        else next.translation=snap_position(c+moved,{frame.axes[0],frame.axes[1],frame.axes[2]})-c;
        break;
    }
    case Part::ring: case Part::view_ring: {
        if(screen_ring_) angle_=((x-pointer_[0])*tangent_[0]+(y-pointer_[1])*tangent_[1])/ring_pixels_;
        else {
            const auto hit=plane_hit(ray,c,axis_);if(!hit)return false;
            auto current=*hit-c;current=current-axis_*dot(current,axis_);
            auto from=previous_-axis_*dot(previous_,axis_);
            if(length(current)<1e-4f || length(from)<1e-4f)return false;
            angle_+=std::atan2(dot(cross(from,current),axis_),dot(from,current));
            previous_=current;
        }
        float angle=angle_;
        if(settings_.snap) {
            // Beyond the ring, rotation snaps to 15 degree steps; inside it, it is free.
            const auto center=lens.project(c);
            const float radius=(active_.part==Part::view_ring ? view_ring_radius : ring_radius)*lens.dpi;
            if(center && std::hypot(x-(*center)[0],y-(*center)[1])>radius+snap_pixels)angle=snapped(angle,pi/12);
        }
        next.rotation=axis_angle(axis_,angle);
        break;
    }
    case Part::trackball: {
        const auto center=lens.project(c);if(!center)return false;
        const float sx=(x-(*center)[0])/ring_pixels_,sy=((*center)[1]-y)/ring_pixels_,r=sx*sx+sy*sy;
        const Vec3 current=r<1 ? Vec3{sx,sy,std::sqrt(1-r)} : normalize(Vec3{sx,sy,0});
        const auto world=[&](const Vec3& v){return lens.right*v[0]+lens.up*v[1]-lens.forward*v[2];};
        accumulated_=normalize(multiply(between(world(previous_),world(current)),accumulated_));
        previous_=current;
        next.rotation=accumulated_;
        break;
    }
    case Part::face: case Part::corner: {
        const auto s=line_param(ray,grab_,axis_);if(!s)return false;
        const float moved=*s-grab_param_;
        const bool both=settings_.both_sides;
        float factor=both ? (extent_+moved)/extent_ : (2*extent_+moved)/(2*extent_);
        if(settings_.snap && active_.part==Part::face) {
            const float step=snap_step(settings_.grid,px);
            const float size=std::max(step,snapped(2*extent_*factor,step));
            factor=size/(2*extent_);
        }
        float low=0,high=1e9f;
        for(unsigned i=0;i<3;++i) if(active_.part==Part::corner || i==active_.axis) {
            low=std::max(low,min_prim_size/std::max(start_.scale[i],1e-6f));
            high=std::min(high,max_prim_size/std::max(start_.scale[i],1e-6f));
        }
        factor=std::clamp(factor,low,std::max(low,high));
        next.anchor=start_.box_center;
        if(active_.part==Part::face) {
            next.scale[active_.axis]=factor;
            if(!both)next.anchor[active_.axis]-=float(active_.sign)*start_.box_half[active_.axis];
        } else {
            next.scale={factor,factor,factor};
            if(!both)for(unsigned i=0;i<3;++i)next.anchor[i]-=(active_.axis>>i&1 ? 1.f : -1.f)*start_.box_half[i];
        }
        break;
    }
    default: return false;
    }
    const bool changed=next.translation!=transform_.translation || next.rotation!=transform_.rotation || next.scale!=transform_.scale;
    transform_=next;
    return changed;
}

bool Manipulator::aim(const Vec3& point) {
    if(active_.part!=Part::trackball)return false;
    const auto toward=point-start_.position;
    if(length(toward)<1e-3f)return false;
    if(!aim_from_)aim_from_=accumulated_;
    const auto down=rotate(multiply(*aim_from_,start_.rotation),{0,0,-1});
    accumulated_=normalize(multiply(between(down,toward),*aim_from_));
    if(accumulated_==transform_.rotation)return false;
    transform_.rotation=accumulated_;transform_.pivot=start_.position;
    return true;
}
void Manipulator::end_aim(const View& view,float x,float y) {
    if(!aim_from_)return;
    aim_from_.reset();
    const Lens lens(view);const auto center=lens.project(start_.position);
    if(!center || ring_pixels_<=0)return;
    const float sx=(x-(*center)[0])/ring_pixels_,sy=((*center)[1]-y)/ring_pixels_,r=sx*sx+sy*sy;
    previous_=r<1 ? Vec3{sx,sy,std::sqrt(1-r)} : normalize(Vec3{sx,sy,0});
}

std::optional<std::array<float,3>> screen_point(const View& view,const Vec3& point) {return Lens(view).project(point);}
PointerRay pointer_ray(const View& view,float x,float y) {const Lens lens(view);return {lens.origin(x,y),lens.ray(x,y)};}
float pixel_slope(const View& view) {const Lens lens(view);return lens.pixel(lens.eye+lens.forward);}
void draw_point_marker(std::vector<OverlayVertex>& out,const View& view,const Vec3& point,std::uint32_t color,bool filled,float size) {
    const Lens lens(view);Mesh mesh{out,lens};
    const auto toward=lens.toward_eye(point);const auto u=normalize(cross(toward,lens.up)),v=cross(u,toward);
    const float h=size*.5f*lens.pixel(point);
    const auto corner=[&](float a,float b){return point+u*(a*h)+v*(b*h);};
    if(filled) {mesh.quad(corner(-1,-1),corner(1,-1),corner(1,1),corner(-1,1),color);return;}
    const Vec3 corners[4]{corner(-1,-1),corner(1,-1),corner(1,1),corner(-1,1)};
    for(unsigned i=0;i<4;++i)mesh.line(corners[i],corners[(i+1)%4],2.5f,color);
    const float d=.22f;mesh.quad(corner(-d,-d),corner(d,-d),corner(d,d),corner(-d,d),color);
}

void draw_lines(std::vector<OverlayVertex>& out,const View& view,const std::vector<std::array<Vec3,2>>& lines,float width,std::uint32_t color) {
    const Lens lens(view);Mesh mesh{out,lens};
    for(const auto& [a,b]:lines)mesh.line(a,b,width,color);
}
void draw_dotted_line(std::vector<OverlayVertex>& out,const View& view,const Vec3& from,const Vec3& to,std::uint32_t color) {
    const Lens lens(view);Mesh mesh{out,lens};
    const auto span=to-from;
    // Dots a steady distance apart in the world, 10 pixels where the line starts, fewer when that would be a great many.
    const float step=std::max(10*lens.pixel(from),1e-4f);
    const unsigned dots=unsigned(std::clamp(std::ceil(length(span)/step),1.f,256.f));
    for(unsigned i=0;i<dots;++i)mesh.line(from+span*(float(i)/float(dots)),from+span*((float(i)+.45f)/float(dots)),2.5f,color);
}
void draw_source_icon(std::vector<OverlayVertex>& out,const View& view,const DirectX::XMFLOAT3& position,SourceIcon icon) {
    const Lens lens(view);Mesh mesh{out,lens};
    const auto c=world_point(position);const auto at=lens.project(c);
    const float margin=source_icon_size*lens.dpi;
    if(!at || (*at)[0]<-margin || (*at)[1]<-margin || (*at)[0]>lens.width+margin || (*at)[1]>lens.height+margin)return;
    // Drawn 24 units across the badge, x right and y up.
    const auto toward=lens.toward_eye(c);const auto u=normalize(cross(lens.up,toward)),v=cross(toward,u);
    const float unit=source_icon_size/24*lens.pixel(c);
    const auto point=[&](float x,float y){return c+u*(x*unit)+v*(y*unit);};
    const auto disc=[&](float x,float y,float radius,unsigned sides,std::uint32_t color) {
        for(unsigned i=0;i<sides;++i) {
            const float a=2*pi*float(i)/float(sides),b=2*pi*float(i+1)/float(sides);
            mesh.triangle(point(x,y),point(x+radius*std::cos(a),y+radius*std::sin(a)),point(x+radius*std::cos(b),y+radius*std::sin(b)),color);
        }
    };
    const auto oval=[&](float rx,float ry,float width,std::uint32_t color) {
        constexpr unsigned sides=24;
        for(unsigned i=0;i<sides;++i) {
            const float a=2*pi*float(i)/sides,b=2*pi*float(i+1)/sides;const float h=width/2;
            const auto edge=[&](float t,float by){return point((rx+by)*std::cos(t),(ry+by)*std::sin(t));};
            mesh.quad(edge(a,-h),edge(a,h),edge(b,h),edge(b,-h),color);
        }
    };
    constexpr std::uint32_t badge=0xd01c1814u,bulb=0xff4dd2ffu,probe=0xffffb347u; // RGBA8, red in the low byte
    disc(0,0,12,24,badge);
    if(icon==SourceIcon::light) {
        const auto bar=[&](float half,float top,float bottom){mesh.quad(point(-half,bottom),point(half,bottom),point(half,top),point(-half,top),bulb);};
        disc(0,2,5.5f,20,bulb);
        mesh.quad(point(-2.6f,-4.2f),point(2.6f,-4.2f),point(4,-1.4f),point(-4,-1.4f),bulb);
        bar(2.6f,-5.2f,-6.4f);bar(1.6f,-7.2f,-8.4f);
    } else {oval(7.5f,7.5f,1.6f,probe);oval(7.5f,2.6f,1.2f,probe);oval(2.6f,7.5f,1.2f,probe);}
}

void draw_rez_marker(std::vector<OverlayVertex>& out,const DirectX::XMFLOAT3& point,const DirectX::XMFLOAT3& eye,bool allowed,float seconds) {
    const auto rgba=[](unsigned r,unsigned g,unsigned b,float a){return std::uint32_t(r)|(std::uint32_t(g)<<8)|(std::uint32_t(b)<<16)|(std::uint32_t(std::clamp(a,0.f,1.f)*255.f+.5f)<<24);};
    const unsigned r=allowed ? 0x5c : 0xe0,g=allowed ? 0xd6 : 0x5a,b=allowed ? 0x7e : 0x5a;
    const float dx=point.x-eye.x,dy=point.y-eye.y,dz=point.z-eye.z;
    const float distance=std::sqrt(dx*dx+dy*dy+dz*dz);
    const float radius=std::clamp(distance*.03f,.15f,3.f);
    const float y=point.y+radius*.04f+.02f; // just above the surface
    const auto at=[&](float angle,float scale){return DirectX::XMFLOAT3{point.x+std::cos(angle)*scale,y,point.z+std::sin(angle)*scale};};
    constexpr unsigned segments=48;
    constexpr float tau=6.28318531f;
    const auto ring=[&](float inner,float outer,std::uint32_t color) {
        for(unsigned i=0;i<segments;++i) {
            const float a0=tau*float(i)/segments,a1=tau*float(i+1)/segments;
            const auto p0=at(a0,inner),p1=at(a0,outer),p2=at(a1,outer),p3=at(a1,inner);
            out.push_back({p0,color});out.push_back({p1,color});out.push_back({p2,color});
            out.push_back({p0,color});out.push_back({p2,color});out.push_back({p3,color});
        }
    };
    // A soft disc, the target ring, a dot in the middle and four ticks pointing in.
    ring(0,radius,rgba(r,g,b,.12f));
    ring(radius*.84f,radius,rgba(r,g,b,.9f));
    ring(0,radius*.12f,rgba(r,g,b,.95f));
    for(unsigned i=0;i<4;++i) {
        const float angle=tau*float(i)/4.f,half=.06f;
        const auto a=at(angle-half,radius*.82f),c=at(angle+half,radius*.82f),tip=at(angle,radius*.5f);
        const auto color=rgba(r,g,b,.9f);
        out.push_back({a,color});out.push_back({c,color});out.push_back({tip,color});
    }
    // The pulse: a thin ring growing out from the target and fading, once a second.
    const float phase=seconds-std::floor(seconds);
    ring(radius*(1.f+phase*.6f),radius*(1.06f+phase*.6f),rgba(r,g,b,.7f*(1.f-phase)));
}

}
