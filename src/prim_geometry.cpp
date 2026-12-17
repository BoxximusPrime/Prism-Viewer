#include "prim_geometry.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace prism::world {
namespace {
constexpr float pi = std::numbers::pi_v<float>;
struct P2 { float x, y; };
struct P3 { float x, y, z; };
P3 subtract(P3 a, P3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
P3 cross(P3 a, P3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
P3 render(P3 p) { return {p.x,p.z,-p.y}; }
P2 lerp(P2 a, P2 b, float t) { return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t}; }
float mix(float a, float b, float t) { return a+(b-a)*t; }

// A profile is a regular polygon. Interpolation along its edges preserves the
// cut location and the square/triangle corners; round profiles use 32 sides.
P2 profile_point(unsigned type, float t, float offset_override = 99.f) {
    const unsigned sides = type == 1 ? 4 : (type >= 2 && type <= 4 ? 3 : (type == 5 ? 16 : 32));
    const float offset = offset_override == 99.f ? (type == 1 ? -.375f : (type == 5 ? .5f : 0.f)) : offset_override;
    const float arc = type == 5 ? .5f : 1.f;
    const float radius = type == 1 ? std::sqrt(.5f) : .5f;
    const float index = std::clamp(t,0.f,1.f)*sides;
    const auto edge = std::min(unsigned(index),sides-1);
    const auto point = [&](unsigned i) {
        const float angle = 2.f*pi*(offset+arc*float(i)/sides);
        return P2{std::cos(angle)*radius,std::sin(angle)*radius};
    };
    return lerp(point(edge),point(edge+1),index-float(edge));
}

void triangle(MeshData& mesh, P3 a, P3 b, P3 c, P2 ua, P2 ub, P2 uc) {
    a = render(a); b = render(b); c = render(c);
    const auto n = cross(subtract(b,a),subtract(c,a));
    const float length = std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
    if (!(length > 1e-9f)) return;
    const DirectX::XMFLOAT3 normal{n.x/length,n.y/length,n.z/length};
    const auto i = std::uint32_t(mesh.vertices.size());
    mesh.vertices.push_back({{a.x,a.y,a.z},normal,{ua.x,ua.y}});
    mesh.vertices.push_back({{b.x,b.y,b.z},normal,{ub.x,ub.y}});
    mesh.vertices.push_back({{c.x,c.y,c.z},normal,{uc.x,uc.y}});
    mesh.indices.insert(mesh.indices.end(),{i,i+1,i+2});
}
void quad(MeshData& mesh, P3 a, P3 b, P3 c, P3 d, P2 ua, P2 ub, P2 uc, P2 ud) {
    triangle(mesh,a,b,c,ua,ub,uc); triangle(mesh,a,c,d,ua,uc,ud);
}
void smooth(MeshData& mesh, unsigned hard_sides=0, float hollow=1.f,
            bool split_start=false, bool split_end=false, float path_start=0, float path_end=1) {
    struct Key {
        std::int64_t x,y,z; unsigned side, angle;
        bool operator==(const Key&) const = default;
    };
    struct Hash { std::size_t operator()(const Key& k) const noexcept {
        auto h=std::hash<std::int64_t>{}(k.x); h^=std::hash<std::int64_t>{}(k.y)+0x9e3779b9+(h<<6)+(h>>2);
        h^=std::hash<std::int64_t>{}(k.z)+0x9e3779b9+(h<<6)+(h>>2);
        h^=std::hash<unsigned>{}(k.side)+0x9e3779b9+(h<<6)+(h>>2);
        return h^(std::hash<unsigned>{}(k.angle)+0x9e3779b9+(h<<6)+(h>>2));
    }};
    const auto key=[&](std::size_t index) {
        const auto& vertex=mesh.vertices[index]; const auto& p=vertex.position; unsigned side=0, angle=0;
        if (hard_sides) {
            const auto first=(index/3)*3;
            const float a=mesh.vertices[first].texcoord.x, b=mesh.vertices[first+1].texcoord.x, c=mesh.vertices[first+2].texcoord.x;
            const float middle=(std::min({a,b,c})+std::max({a,b,c}))*.5f;
            side=std::min(unsigned(std::max(0.f,middle/hollow)*hard_sides),hard_sides-1);
        }
        if ((split_start && std::abs(vertex.texcoord.y-path_start)<1e-6f) ||
            (split_end && std::abs(vertex.texcoord.y-path_end)<1e-6f)) {
            float u=vertex.texcoord.x-std::floor(vertex.texcoord.x);
            if (u>.999999f) u=0;
            angle=1+unsigned(std::lround(u*100000.f));
        }
        return Key{std::llround(p.x*100000.f),std::llround(p.y*100000.f),std::llround(p.z*100000.f),side,angle};
    };
    const auto point=[](const DirectX::XMFLOAT3& p) { return P3{p.x,p.y,p.z}; };
    std::unordered_map<Key,P3,Hash> sums;
    for (std::size_t i=0;i+2<mesh.vertices.size();i+=3) {
        const auto a=point(mesh.vertices[i].position), b=point(mesh.vertices[i+1].position), c=point(mesh.vertices[i+2].position);
        const auto n=cross(subtract(b,a),subtract(c,a));
        for (unsigned j=0;j<3;++j) { auto& sum=sums[key(i+j)]; sum.x+=n.x; sum.y+=n.y; sum.z+=n.z; }
    }
    for (std::size_t i=0;i<mesh.vertices.size();++i) {
        auto& vertex=mesh.vertices[i]; const auto n=sums.at(key(i)); const float length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
        if (length>1e-9f) vertex.normal={n.x/length,n.y/length,n.z/length};
    }
}
}

Geometry make_geometry(const FullObject& object) {
    Geometry output;
    if (object.pcode == 0x2f) { output.kind = GeometryKind::avatar; return output; }
    if (object.pcode != 9) return output;
    const auto& s = object.shape;
    if (s.sculpt) {
        const auto type = s.sculpt_type & 7;
        output.kind = type == 5 || type == 6 ? GeometryKind::mesh : (type >= 1 && type <= 4 ? GeometryKind::sculpt : GeometryKind::unsupported);
        return output;
    }
    const bool flexible = flexible_shape(s);
    const auto& size = object.scale;
    if (flexible && !std::all_of(size.begin(),size.end(),[](float v) { return std::isfinite(v) && v > 0 && v <= 1024; })) return output;
    const auto profile = s.profile & 15, hole = s.profile & 0xf0;
    if ((s.path != 0x10 && s.path != 0x20 && !flexible) || profile > 5 ||
        ((s.path == 0x10 || flexible) && profile == 5) ||
        (s.hollow && (hole > 0x30 || (profile == 5 && hole != 0 && hole != 0x10))) ||
        s.path_begin >= 50000 || s.path_end >= 50000 || unsigned(s.path_begin)+s.path_end >= 49500 ||
        s.profile_begin >= 50000 || s.profile_end >= 50000 || unsigned(s.profile_begin)+s.profile_end >= 49500 ||
        s.hollow > 47500 || s.scale_x > 200 || s.scale_y > 200) return output;

    const float path_begin = flexible ? 0.f : s.path_begin/50000.f, path_end = flexible ? 1.f : 1.f-s.path_end/50000.f;
    const float profile_begin = s.profile_begin/50000.f, profile_end = 1.f-s.profile_end/50000.f;
    const float hollow = s.hollow/50000.f * ((profile >= 2 && profile <= 4) ? .5f : 1.f);
    const auto inner_profile = hole == 0 ? profile : hole == 0x10 ? (profile == 5 ? 5u : 0u) : hole == 0x20 ? 1u : 3u;
    const auto sides = [](unsigned type) { return type == 1 ? 4u : (type >= 2 && type <= 4 ? 3u : (type == 5 ? 16u : 32u)); };
    const unsigned profile_sides = sides(profile), inner_sides = sides(inner_profile);
    std::vector<float> cuts{profile_begin};
    const auto add_cuts = [&](unsigned count) {
        for (unsigned i = 1; i < count; ++i) {
            const float t = float(i)/count;
            if (t > profile_begin && t < profile_end) cuts.push_back(t);
        }
    };
    const unsigned edge_subdivision = (s.twist != s.twist_begin && profile_sides < 16) ? 4u : 1u;
    add_cuts(profile_sides*edge_subdivision);
    if (hollow > 0) add_cuts(inner_sides);
    cuts.push_back(profile_end);
    std::sort(cuts.begin(),cuts.end());
    cuts.erase(std::unique(cuts.begin(),cuts.end(),[](float a,float b) { return std::abs(a-b) < 1e-6f; }),cuts.end());

    const bool circular = s.path == 0x20;
    const bool profile_closed = s.profile_begin == 0 && s.profile_end == 0;
    const bool path_closed = circular && s.path_begin == 0 && s.path_end == 0 &&
                             s.radius == 0 && s.taper_x == 0 && s.taper_y == 0 && s.skew == 0 &&
                             s.twist == s.twist_begin && s.revolutions == 0;
    const unsigned steps = flexible ? flexible_sections : circular ? std::min(128u,32u + unsigned(s.revolutions)*2u) :
                           std::max(1u,unsigned(std::ceil(std::abs(int(s.twist)-int(s.twist_begin))*.32f)));
    const float sx = (200-int(s.scale_x))*.01f, sy = (200-int(s.scale_y))*.01f;
    const auto point = [&](float t, float p, bool inner) {
        const float hole_offset = profile == 1 ? -.375f : profile == 5 ? .5f : 0.f;
        auto v = inner ? profile_point(inner_profile,p,hole_offset) : profile_point(profile,p);
        if (inner) { v.x *= hollow; v.y *= hollow; }
        const float twist = mix(float(s.twist_begin),float(s.twist),t)*.01f*(circular ? 2.f*pi : pi) - (circular ? pi : 0.f);
        const float ct = std::cos(twist), st = std::sin(twist);
        float ax, ay;
        if (!circular) {
            const float x0 = std::min(1.f,2.f-sx), x1 = std::min(1.f,sx);
            const float y0 = std::min(1.f,2.f-sy), y1 = std::min(1.f,sy);
            const float x = v.x*mix(x0,x1,t), y = v.y*mix(y0,y1,t);
            ax = x*ct-y*st; ay = x*st+y*ct;
            // A flexible section is the profile at its size in metres, turned by the twist (LLVolumeImplFlexible's
            // section scale and axis rotation), on a straight line through the prim's centre.
            if (flexible) return P3{ax*size[0],ay*size[1],(t-.5f)*size[2]};
            return P3{ax+float(s.shear_x)*.01f*t,ay+float(s.shear_y)*.01f*t,t-.5f};
        }
        const float taper_x = float(s.taper_x)*.01f, taper_y = float(s.taper_y)*.01f;
        const float x0 = 1.f+std::min(0.f,taper_x), x1 = 1.f-std::max(0.f,taper_x);
        const float y0 = 1.f+std::min(0.f,taper_y), y1 = 1.f-std::max(0.f,taper_y);
        const float x = v.x*sx*(1.f-std::abs(float(s.skew)*.01f))*mix(x0,x1,t);
        const float y = v.y*sy*mix(y0,y1,t);
        ax = x*ct-y*st; ay = x*st+y*ct;
        const float radius0 = .5f*(1.f-sy);
        const float offset = float(s.radius)*.01f;
        const float radius = mix(radius0*(1.f+std::min(0.f,offset)),radius0*(1.f-std::max(0.f,offset)),t);
        const float angle = 2.f*pi*(1.f+float(s.revolutions)*.015f)*t;
        const float c = std::cos(angle), z = std::sin(angle);
        return P3{ax+float(s.shear_x)*.01f*z*radius + float(s.skew)*.01f*(t-.5f),
                  c*radius+float(s.shear_y)*.01f*z*radius+ay*c,
                  z*radius+ay*z};
    };
    // Stable SL face order: top, outer sides, hollow, bottom, profile cuts.
    // Polygon edges are separate faces; round profiles share one face.
    const bool polygon = profile >= 1 && profile <= 4;
    const unsigned first_side=std::min(unsigned(profile_begin*profile_sides),profile_sides-1);
    const unsigned last_side=std::min(unsigned(std::nextafter(profile_end,0.f)*profile_sides),profile_sides-1);
    const unsigned outer_count=polygon ? last_side-first_side+1 : 1;
    const unsigned top=0, outer=path_closed ? 0 : 1, inner=outer+outer_count;
    const unsigned bottom=inner+(hollow>0 ? 1 : 0), cuts_face=bottom+(path_closed ? 0 : 1);
    std::vector<MeshData> faces(cuts_face+(profile_closed ? 0 : 2));
    const auto cap_uv=[&](float p,bool is_inner,bool is_top) {
        const float hole_offset = profile == 1 ? -.375f : profile == 5 ? .5f : 0.f;
        auto v=is_inner ? profile_point(inner_profile,p,hole_offset) : profile_point(profile,p);
        if (is_inner) { v.x*=hollow; v.y*=hollow; }
        return P2{v.x+.5f,is_top ? v.y+.5f : .5f-v.y};
    };
    for (unsigned path_index = 0; path_index < steps; ++path_index) {
        const float a = mix(path_begin,path_end,float(path_index)/steps), b = mix(path_begin,path_end,float(path_index+1)/steps);
        for (std::size_t i = 0; i+1 < cuts.size(); ++i) {
            const float p = cuts[i], q = cuts[i+1];
            const unsigned side=polygon ? std::min(unsigned((p+q)*.5f*profile_sides),profile_sides-1) : first_side;
            const float u0=polygon ? p*profile_sides-side : p, u1=polygon ? q*profile_sides-side : q;
            quad(faces[outer+(polygon ? side-first_side : 0)],point(a,p,false),point(a,q,false),point(b,q,false),point(b,p,false),
                 {u0,a},{u1,a},{u1,b},{u0,b});
            if (hollow > 0) quad(faces[inner],point(a,q,true),point(a,p,true),point(b,p,true),point(b,q,true),
                                 {q*hollow,a},{p*hollow,a},{p*hollow,b},{q*hollow,b});
        }
        if (!profile_closed) {
            const float p = cuts.front(), q = cuts.back();
            quad(faces[cuts_face],point(a,p,true),point(a,p,false),point(b,p,false),point(b,p,true),{0,a},{1,a},{1,b},{0,b});
            quad(faces[cuts_face+1],point(a,q,false),point(a,q,true),point(b,q,true),point(b,q,false),{0,a},{1,a},{1,b},{0,b});
        }
    }
    if (!path_closed) {
        for (std::size_t i = 0; i+1 < cuts.size(); ++i) {
            const float p = cuts[i], q = cuts[i+1];
            quad(faces[bottom],point(path_begin,p,true),point(path_begin,q,true),point(path_begin,q,false),point(path_begin,p,false),
                 cap_uv(p,true,false),cap_uv(q,true,false),cap_uv(q,false,false),cap_uv(p,false,false));
            quad(faces[top],point(path_end,p,true),point(path_end,p,false),point(path_end,q,false),point(path_end,q,true),
                 cap_uv(p,true,true),cap_uv(p,false,true),cap_uv(q,false,true),cap_uv(q,true,true));
        }
    }
    const auto collapsed=[&](float t) {
        const auto a=point(t,0,false), b=point(t,.25f,false), c=point(t,.5f,false);
        const auto distance=[](P3 x,P3 y) { const auto d=subtract(x,y); return d.x*d.x+d.y*d.y+d.z*d.z; };
        return distance(a,b)<1e-12f && distance(a,c)<1e-12f;
    };
    const bool split_start=!circular && !polygon && collapsed(path_begin), split_end=!circular && !polygon && collapsed(path_end);
    auto& mesh = output.mesh; mesh.name = "procedural prim";
    for (std::size_t face_index=0;face_index<faces.size();++face_index) {
        auto& face=faces[face_index];
        const bool hard_inner=hollow>0 && face_index==inner && inner_profile>=1 && inner_profile<=4;
        smooth(face,hard_inner ? inner_sides : 0,hollow,face_index==outer && split_start,face_index==outer && split_end,path_begin,path_end);
        const auto vertex=std::uint32_t(mesh.vertices.size()), index=std::uint32_t(mesh.indices.size());
        mesh.sections.push_back({vertex,std::uint32_t(face.vertices.size()),index,std::uint32_t(face.indices.size())});
        mesh.vertices.insert(mesh.vertices.end(),face.vertices.begin(),face.vertices.end());
        for (const auto i:face.indices) mesh.indices.push_back(vertex+i);
    }
    if (mesh.indices.empty() || mesh.vertices.size()*sizeof(Vertex) + mesh.indices.size()*sizeof(std::uint32_t) > max_mesh_geometry_bytes) {
        mesh = {}; return output;
    }
    output.kind = flexible ? GeometryKind::flexible : GeometryKind::prim; return output;
}
}
