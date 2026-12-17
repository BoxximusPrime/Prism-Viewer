#include "world_replay.h"
#include "world_protocol.h"
#include "avatar_textures.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <set>
#include <stdexcept>

namespace prism::world {
ReplayPlayback::ReplayPlayback(std::span<const session::Event> events):events_(events) {
    std::uint64_t previous=0;
    for (const auto& event:events) {
        const auto time=event.time_us.value_or(0);
        if (time<previous || time>86400000000ull) throw std::invalid_argument("Invalid replay event timeline");
        previous=time;
    }
}
std::span<const session::Event> ReplayPlayback::take(std::uint64_t time,std::size_t budget) {
    if (time<time_ || time>86400000000ull) throw std::invalid_argument("Replay clock moved backwards or exceeded its range");
    time_=time;const auto begin=position_;
    while (budget && position_<events_.size() && events_[position_].time_us.value_or(0)<=time) {++position_;--budget;}
    return events_.subspan(begin,position_-begin);
}
namespace {
bool scalar(float x, float limit) { return std::isfinite(x) && std::abs(x) <= limit; }
bool end(std::istringstream& input) { std::string extra; return !(input >> extra); }
bool u8(int n) { return n >= 0 && n <= 255; }
bool i8(int n) { return n >= -128 && n <= 127; }
bool u16(int n) { return n >= 0 && n <= 65535; }
bool i16(int n) { return n >= -32768 && n <= 32767; }
session::Uuid pseudo_id(std::uint32_t value) {
    session::Uuid result{}; for (unsigned i=0;i<4;++i) result[i]=std::uint8_t(value>>(8*i)); return result;
}
session::Uuid texture_id(std::uint32_t value,bool semantic) {
    const auto index=UINT32_MAX-value;
    if (semantic && index<avatar::special_textures.size()) return avatar::special_textures[index];
    return pseudo_id(value);
}
bool read_appearance(std::istringstream& row,std::optional<TextureEntry>& appearance,bool& invalid,bool semantic) {
    int mode; if (!(row>>mode) || mode<0 || mode>3) return false;
    appearance.reset(); invalid=mode==1 || mode==3;
    if (mode<2) return true;
    auto read_face=[&](TextureFace& face) {
        std::uint64_t texture,material; int r,g,b,a,os,ot,rotation,bump,media,glow;
        if (!(row>>texture>>material>>r>>g>>b>>a>>face.scale_s>>face.scale_t>>os>>ot>>rotation>>bump>>media>>glow) ||
            texture>UINT32_MAX || material>UINT32_MAX || !u8(r) || !u8(g) || !u8(b) || !u8(a) ||
            !scalar(face.scale_s,65536) || !scalar(face.scale_t,65536) || !i16(os) || !i16(ot) || !i16(rotation) ||
            !u8(bump) || !u8(media) || !u8(glow)) return false;
        face.texture=texture_id(std::uint32_t(texture),semantic); face.material=pseudo_id(std::uint32_t(material));
        face.color={std::uint8_t(r),std::uint8_t(g),std::uint8_t(b),std::uint8_t(a)};
        face.offset_s=std::int16_t(os); face.offset_t=std::int16_t(ot); face.rotation=std::int16_t(rotation);
        face.bump=std::uint8_t(bump); face.media=std::uint8_t(media); face.glow=std::uint8_t(glow); return true;
    };
    TextureEntry result; unsigned count;
    if (!read_face(result.base) || !(row>>count) || count>45) return false;
    result.faces.resize(count);
    for (auto& face:result.faces) if (!read_face(face)) return false;
    appearance=std::move(result); return true;
}
bool read_kinematics(std::istringstream& row, std::uint8_t& state, Kinematics& value) {
    unsigned byte,mask;
    if (!(row>>byte>>mask) || byte>255 || mask>31) return false;
    state=std::uint8_t(byte);
    for (auto [bit,target]:{std::pair{1u,&value.velocity}, {2u,&value.acceleration}, {4u,&value.angular_velocity}}) {
        if (mask&bit) { Vec3 v{}; for (auto& x:v) if (!(row>>x)) return false; *target=v; }
    }
    if (mask&8) { Rotation v{}; for (auto& x:v) if (!(row>>x)) return false; value.collision_plane=v; }
    if (mask&16) { float v; if (!(row>>v)) return false; value.dilation=v; } // time dilation; recordings before it have none
    return valid_kinematics(value);
}
void write_kinematics(std::ostream& row, std::uint8_t state, const Kinematics& value) {
    row<<' '<<unsigned(state)<<' '<<(unsigned(bool(value.velocity)) | unsigned(bool(value.acceleration))*2 |
        unsigned(bool(value.angular_velocity))*4 | unsigned(bool(value.collision_plane))*8 | unsigned(bool(value.dilation))*16);
    for (const auto* v:{&value.velocity,&value.acceleration,&value.angular_velocity})
        if (*v) for (auto x:**v) row<<' '<<x;
    if (value.collision_plane) for (auto x:*value.collision_plane) row<<' '<<x;
    if (value.dilation) row<<' '<<*value.dilation;
}
bool read_override(std::istringstream& row,material::OverrideUpdate& update,bool semantic) {
    std::size_t count; if (!(row>>update.local_id>>count) || !update.local_id || count>45) return false;
    for (std::size_t i=0;i<count;++i) {
        unsigned face; if (!(row>>face) || face>=45) return false;
        material::FaceOverride entry; entry.face=std::uint8_t(face); auto& value=entry.value;
        for (auto& texture:value.textures) {
            unsigned mode; if (!(row>>mode) || mode>2) return false;
            if (mode==1) texture.emplace(std::nullopt);
            else if (mode==2) { std::uint32_t id; if (!(row>>id) || !id) return false; texture.emplace(texture_id(id,semantic)); }
        }
        for (auto& transform:value.transforms) {
            unsigned mask; if (!(row>>mask) || mask>7) return false;
            if (mask&1) { std::array<float,2> x{}; if (!(row>>x[0]>>x[1])) return false; transform.offset=x; }
            if (mask&2) { std::array<float,2> x{}; if (!(row>>x[0]>>x[1])) return false; transform.scale=x; }
            if (mask&4) { float x; if (!(row>>x)) return false; transform.rotation=x; }
        }
        unsigned mask; if (!(row>>mask) || mask>1023) return false;
        if (mask&1) { std::array<float,4> x{}; for (auto& v:x) if (!(row>>v)) return false; value.base_color=x; }
        if (mask&2) { std::array<float,3> x{}; for (auto& v:x) if (!(row>>v)) return false; value.emissive=x; }
        const auto read_float=[&](unsigned bit,std::optional<float>& out) { if (!(mask&bit)) return true; float x; if (!(row>>x)) return false; out=x; return true; };
        if (!read_float(4,value.metallic) || !read_float(8,value.roughness) || !read_float(16,value.alpha_cutoff) ||
            !read_float(32,value.normal_scale) || !read_float(64,value.occlusion_strength) || !read_float(128,value.emissive_strength)) return false;
        if (mask&256) { unsigned mode; if (!(row>>mode) || mode>unsigned(material::Alpha::blend)) return false; value.alpha=material::Alpha(mode); }
        if (mask&512) { unsigned sided; if (!(row>>sided) || sided>1) return false; value.double_sided=sided!=0; }
        update.faces.push_back(std::move(entry));
    }
    return material::valid_override(update);
}
}
std::optional<std::vector<session::Event>> load_replay(const std::filesystem::path& path) {
    std::error_code ec; const auto size = std::filesystem::file_size(path,ec);
    if (ec || !size || size > max_replay_bytes) return std::nullopt;
    std::ifstream input(path); if (!input) return std::nullopt; input.imbue(std::locale::classic());
    std::string line; if (!std::getline(input,line) || line.size() > 128) return std::nullopt;
    std::istringstream header(line); header.imbue(std::locale::classic()); std::string magic; unsigned version; std::uint64_t region;
    if (!(header >> magic >> version >> region) || magic != "PRISM_WORLD" || version<1 || version>13 || !end(header)) return std::nullopt;
    std::vector<session::Event> events;
    session::Event start; start.generation=1; start.state=session::State::authenticating; events.push_back(start);
    bool camera = false;
    std::uint64_t last_time=0;
    std::map<std::uint32_t,std::uint32_t> asset_order; std::set<std::uint32_t> ranks;
    while (std::getline(input,line)) {
        if (line.size() > 65535) return std::nullopt;
        std::istringstream row(line); row.imbue(std::locale::classic()); std::string type; if (!(row >> type) || type[0] == '#') continue;
        if (type=="asset_order" && version>=5) {
            std::uint32_t id,rank;
            if (!(row>>id>>rank) || !id || !rank || !end(row) || asset_order.size()>=max_replay_records ||
                !asset_order.emplace(id,rank).second || !ranks.insert(rank).second) return std::nullopt;
            continue;
        }
        if (events.size()-1 >= max_replay_records) return std::nullopt;
        session::Event event; event.generation = 1;
        if (!(row >> event.sequence)) return std::nullopt;
        if (version>=5) {
            std::uint64_t time; if (!(row>>time) || time<last_time || time>86400000000ull) return std::nullopt;
            event.time_us=time; last_time=time;
        }
        if (type == "camera") {
            session::Movement value; value.region_handle=region;
            if (camera || !(row >> value.position[0] >> value.position[1] >> value.position[2] >>
                             value.look_at[0] >> value.look_at[1] >> value.look_at[2]) ||
                !std::all_of(value.position.begin(),value.position.end(),[](float x) { return scalar(x,65536); }) ||
                !std::all_of(value.look_at.begin(),value.look_at.end(),[](float x) { return scalar(x,2); })) return std::nullopt;
            if (version>=5) { std::uint32_t agent; if (!(row>>agent)) return {}; value.agent=pseudo_id(agent); }
            camera = true; event.world = value;
        } else if (type=="terrain_pbr" && version>=9) {
            material::OverrideUpdate update;
            if (!read_override(row,update,true) || update.local_id!=1 || update.faces.size()!=4) return {};
            material::TerrainOverrides value;
            for (unsigned i=0;i<4;++i) {if (update.faces[i].face!=i) return {}; value.layers[i]=std::move(update.faces[i].value);}
            event.world=std::move(value);
        } else if (type=="terrain" && version>=8) {
            session::Region value;
            value.water_height_known=false;
            if (version>=12) {
                unsigned known;
                if (!(row>>known>>value.water_height) || known>1 || !scalar(value.water_height,65536)) return {};
                value.water_height_known=known!=0;
            }
            for (auto& id:value.terrain.textures) {std::uint32_t pseudo; if (!(row>>pseudo)) return {}; id=pseudo_id(pseudo);}
            for (auto& height:value.terrain.start_height) if (!(row>>height)) return {};
            for (auto& range:value.terrain.height_range) if (!(row>>range)) return {};
            if (!session::valid_terrain(value.terrain)) return {};
            event.world=std::move(value);
        } else if (type == "land") {
            unsigned id; if (!(row >> id) || id >= 1024) return std::nullopt;
            TerrainPatch value{std::uint16_t(id),{}};
            for (auto& h : value.heights) if (!(row >> h) || !scalar(h,65536)) return std::nullopt;
            event.world = value;
        } else if (type == "full") {
            FullObject value; value.region=region; value.sequence=event.sequence;
            std::uint32_t pseudo; int pcode, material, path, profile, pb, pe, sx, sy, shx, shy, tw, tb, rad, tx, ty, rev, skew, prb, pre, hollow, sculpt, sculpt_active, flexible;
            if (!(row >> value.local_id >> pseudo >> value.parent_id >> pcode >> material >>
                  value.position[0] >> value.position[1] >> value.position[2] >>
                  value.rotation[0] >> value.rotation[1] >> value.rotation[2] >> value.rotation[3] >>
                  value.scale[0] >> value.scale[1] >> value.scale[2] >> path >> profile >> pb >> pe >> sx >> sy >> shx >> shy >>
                  tw >> tb >> rad >> tx >> ty >> rev >> skew >> prb >> pre >> hollow >> sculpt >> sculpt_active >> flexible) ||
                !pseudo || !u8(pcode) || !u8(material) || !u8(path) || !u8(profile) || !u16(pb) || !u16(pe) || !u8(sx) || !u8(sy) ||
                !i8(shx) || !i8(shy) || !i8(tw) || !i8(tb) || !i8(rad) || !i8(tx) || !i8(ty) || !u8(rev) || !i8(skew) ||
                !u16(prb) || !u16(pre) || !u16(hollow) || !u8(sculpt) || (sculpt_active != 0 && sculpt_active != 1) ||
                (flexible != 0 && flexible != 1)) return std::nullopt;
            for (unsigned i=0;i<4;++i) value.global_id[i]=std::uint8_t(pseudo>>(8*i));
            value.pcode=std::uint8_t(pcode); value.material=std::uint8_t(material); auto& s=value.shape;
            s.path=std::uint8_t(path); s.profile=std::uint8_t(profile); s.path_begin=std::uint16_t(pb); s.path_end=std::uint16_t(pe);
            s.scale_x=std::uint8_t(sx); s.scale_y=std::uint8_t(sy); s.shear_x=std::int8_t(shx); s.shear_y=std::int8_t(shy);
            s.twist=std::int8_t(tw); s.twist_begin=std::int8_t(tb); s.radius=std::int8_t(rad); s.taper_x=std::int8_t(tx);
            s.taper_y=std::int8_t(ty); s.revolutions=std::uint8_t(rev); s.skew=std::int8_t(skew);
            s.profile_begin=std::uint16_t(prb); s.profile_end=std::uint16_t(pre); s.hollow=std::uint16_t(hollow);
            s.sculpt=sculpt_active != 0; s.sculpt_type=std::uint8_t(sculpt); s.flexible=flexible != 0;
            std::string asset_text;
            if (row >> asset_text) {
                std::uint32_t asset=0; const auto parsed=std::from_chars(asset_text.data(),asset_text.data()+asset_text.size(),asset);
                if (parsed.ec!=std::errc{} || parsed.ptr!=asset_text.data()+asset_text.size()) return std::nullopt;
                for (unsigned i=0;i<4;++i) value.asset_id[i]=std::uint8_t(asset>>(8*i));
            } else { if (version>=2) return std::nullopt; row.clear(); }
            if (version>=2 && !read_appearance(row,value.appearance,value.appearance_invalid,version>=5)) return std::nullopt;
            if (version>=3) {
                std::size_t count; if (!(row>>count) || count>45) return std::nullopt;
                for (std::size_t i=0;i<count;++i) {
                    unsigned face; std::uint32_t material;
                    if (!(row>>face>>material) || face>=45 || (i && value.pbr_faces.back().face>=face)) return std::nullopt;
                    value.pbr_faces.push_back({std::uint8_t(face),pseudo_id(material)});
                }
                unsigned has_light,has_projector;
                if (!(row>>has_light) || has_light>1) return std::nullopt;
                if (has_light) {
                    Light light; unsigned color[4];
                    if (!(row>>color[0]>>color[1]>>color[2]>>color[3]>>light.radius>>light.cutoff>>light.falloff) ||
                        std::any_of(std::begin(color),std::end(color),[](unsigned c){return c>255;})) return std::nullopt;
                    for (unsigned i=0;i<4;++i) light.color[i]=std::uint8_t(color[i]); value.light=light;
                }
                if (!(row>>has_projector) || has_projector>1) return std::nullopt;
                if (has_projector) {
                    std::uint32_t texture; Projector projector;
                    if (!(row>>texture>>projector.params[0]>>projector.params[1]>>projector.params[2])) return std::nullopt;
                    projector.texture=texture_id(texture,version>=5); value.projector=projector;
                }
            }
            if (version>=10) {
                unsigned present; if (!(row>>present) || present>1) return {};
                if (present) {ReflectionProbe probe; unsigned flags;
                    if (!(row>>probe.ambiance>>probe.near_clip>>flags) || flags>255 || !valid_probe(probe)) return {};
                    probe.flags=std::uint8_t(flags); value.probe=probe;
                }
            }
            if (version>=5 && !read_kinematics(row,value.state,value.kinematics)) return std::nullopt;
            if (!valid_full(value)) return std::nullopt;
            event.world=std::move(value);
        } else if (type == "motion") {
            Motion value; value.region=region; value.sequence=event.sequence; int avatar;
            if (!(row >> value.local_id >> avatar >> value.position[0] >> value.position[1] >> value.position[2] >>
                  value.rotation[0] >> value.rotation[1] >> value.rotation[2] >> value.rotation[3]) || (avatar != 0 && avatar != 1)) return std::nullopt;
            value.avatar=avatar != 0; if (!valid_motion(value)) return std::nullopt; event.world=value;
            if (version>=2) {
                if (!read_appearance(row,value.appearance,value.appearance_invalid,version>=5)) return std::nullopt;
                if (value.appearance || value.appearance_invalid) {
                    std::uint32_t appearance_sequence; if (!(row>>appearance_sequence)) return std::nullopt;
                    if (appearance_sequence!=value.sequence) value.appearance_sequence=appearance_sequence;
                }
            }
            if (version>=5 && !read_kinematics(row,value.state,value.kinematics)) return std::nullopt;
            event.world=std::move(value);
        } else if (type=="avatar_appearance" && version>=5) {
            avatar::Appearance value; value.region=region; value.sequence=event.sequence;
            std::uint32_t id; bool invalid=false; unsigned count,flag;
            if (!(row>>id) || !id || !read_appearance(row,value.textures,invalid,true) || invalid || !(row>>count) || count>255) return {};
            value.id=pseudo_id(id);
            for (unsigned i=0;i<count;++i) { unsigned x; if (!(row>>x) || x>255) return {}; value.parameters.push_back(std::uint8_t(x)); }
            if (!(row>>flag) || flag>1) return {};
            if (flag) {
                avatar::AppearanceVersion v; unsigned version;
                if (!(row>>version>>v.cof>>v.flags) || version>255) return {};
                v.version=std::uint8_t(version); value.version=v;
            }
            if (!(row>>flag) || flag>1) return {};
            if (flag) { session::Vec3 v{}; for (auto& x:v) if (!(row>>x)) return {}; value.hover=v; }
            if (!(row>>flag) || flag>1) return {};
            if (flag) {
                if (!(row>>count) || count>255) return {};
                value.attachments.emplace();
                for (unsigned i=0;i<count;++i) {
                    unsigned point; if (!(row>>id>>point) || point>255) return {};
                    value.attachments->push_back({pseudo_id(id),std::uint8_t(point)});
                }
            }
            if (!avatar::valid(value)) return {}; event.world=std::move(value);
        } else if (type=="avatar_animations" && version>=5) {
            avatar::Animations value; value.region=region; value.sequence=event.sequence;
            std::uint32_t id; unsigned count;
            if (!(row>>id>>count) || !id || count>255) return {}; value.id=pseudo_id(id);
            for (unsigned i=0;i<count;++i) {
                std::uint32_t seq; if (!(row>>id>>seq) || !id) return {};
                unsigned ground_sit=0;if(version>=6 && (!(row>>ground_sit) || ground_sit>1))return {};
                unsigned expression=0;if(version>=7 && (!(row>>expression) || expression>=avatar::expressions.size()))return {};
                unsigned body=0;if(version>=13 && (!(row>>body) || body>7))return {};
                value.playing.push_back({pseudo_id(id),seq,ground_sit!=0,std::uint8_t(expression),std::uint8_t(body)});
            }
            if (!(row>>count) || count>255) return {};
            for (unsigned i=0;i<count;++i) { if (!(row>>id)) return {}; value.sources.push_back(pseudo_id(id)); }
            if (!(row>>count) || count>255) return {}; value.unsupported_physical_events=std::uint16_t(count);
            if (!avatar::valid(value)) return {}; event.world=std::move(value);
        } else if(type=="avatar_look" && version>=11) {
            avatar::LookAt value;value.region=region;value.sequence=event.sequence;std::uint32_t source,target;unsigned kind;
            if(!(row>>source>>target>>kind>>value.duration) || !source || kind>10)return {};
            value.id=pseudo_id(source);value.target=pseudo_id(target);value.type=std::uint8_t(kind);
            for(auto& x:value.position)if(!(row>>x))return {};
            if(!avatar::valid(value))return {};event.world=value;
        } else if ((type == "override" && version>=3) || (type == "override_eq" && version>=4)) {
            material::OverrideUpdate value; value.region=region; if (type=="override") value.sequence=event.sequence;
            if (!read_override(row,value,version>=5)) return std::nullopt; event.world=std::move(value);
        } else if (type == "remove") {
            session::RemovedObject value; if (!(row >> value.local_id) || !value.local_id) return std::nullopt; event.world=value;
        } else return std::nullopt;
        if (!end(row)) return std::nullopt;
        events.push_back(std::move(event));
    }
    if (!input.eof() || !camera) return std::nullopt;
    if (version>=5) for (auto& event:events) if (event.world) if (auto* full=std::get_if<FullObject>(&*event.world)) {
        const auto& id=full->asset_id;
        const auto number=std::uint32_t(id[0])|(std::uint32_t(id[1])<<8)|(std::uint32_t(id[2])<<16)|(std::uint32_t(id[3])<<24);
        if (number) { const auto found=asset_order.find(number); if (found==asset_order.end()) return {}; full->asset_order=found->second; }
    }
    return events;
}

ReplayRecorder::ReplayRecorder(const std::filesystem::path& path,std::shared_ptr<capture::BundleWriter> bundle) : path_(path),bundle_(std::move(bundle)) {
    std::error_code ec;
    if (path.empty() || std::filesystem::exists(path,ec) || ec) return;
    output_.open(path,std::ios::binary | std::ios::out);
    output_.imbue(std::locale::classic());
    good_ = bool(output_);
    if (good_) good_ = write("PRISM_WORLD 13 42\n");
}
bool ReplayRecorder::write(std::string line) {
    if (!good_ || line.size() > 65536 || line.size() > max_replay_bytes-bytes_) return good_ = false;
    output_ << line; bytes_ += line.size();
    return good_ = bool(output_);
}
bool ReplayRecorder::camera(const session::Movement& value, std::uint32_t sequence, std::optional<std::uint64_t> time_us) {
    if (camera_ || records_ >= max_replay_records) return good_ = false;
    std::ostringstream row; row.imbue(std::locale::classic()); row << std::setprecision(std::numeric_limits<float>::max_digits10) << "camera " << sequence << ' ' << timestamp(time_us);
    for (auto x : value.position) row << ' ' << x;
    for (auto x : value.look_at) row << ' ' << x;
    row << ' ' << object_pseudonym(value.agent);
    row << '\n'; camera_ = true; ++records_; return write(row.str());
}
std::uint32_t ReplayRecorder::object_pseudonym(const session::Uuid& id) {
    if (std::none_of(id.begin(),id.end(),[](auto b){return b!=0;})) return 0;
    if (!pseudonyms_.contains(id) && pseudonyms_.size()>=max_replay_records) { good_=false; return 0; }
    return pseudonyms_.try_emplace(id,std::uint32_t(pseudonyms_.size()+1)).first->second;
}
std::uint64_t ReplayRecorder::timestamp(std::optional<std::uint64_t> time_us) {
    const auto now=time_us.value_or(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (!origin_us_) origin_us_=now;
    if (now<*origin_us_ || now-*origin_us_<last_time_us_ || now-*origin_us_>86400000000ull) { good_=false; return 0; }
    return last_time_us_=now-*origin_us_;
}
std::uint32_t ReplayRecorder::asset_pseudonym(const session::Uuid& id,capture::Kind kind) {
    if (std::none_of(id.begin(),id.end(),[](auto b) { return b!=0; })) return 0;
    if (kind==capture::Kind::texture) if (const auto special=avatar::special_texture(id)) return UINT32_MAX-*special;
    if (!asset_pseudonyms_.contains(id) && asset_pseudonyms_.size()>=max_replay_records) { good_=false; return 0; }
    if (bundle_) {
        try {
            const auto pseudo=bundle_->assign_identity(id,kind); if (!pseudo || pseudo>=UINT32_MAX-avatar::special_textures.size()) { good_=false; return 0; }
            const auto [found,inserted]=asset_pseudonyms_.try_emplace(id,pseudo);
            if (!inserted && found->second!=pseudo) good_=false;
            return pseudo;
        } catch (...) { bundle_->fail(); good_=false; return 0; }
    }
    return asset_pseudonyms_.try_emplace(id,std::uint32_t(asset_pseudonyms_.size()+1)).first->second;
}
bool ReplayRecorder::write_appearance(std::ostream& row,const std::optional<TextureEntry>& appearance,bool invalid,bool hidden) {
    if (!appearance) { row << ' ' << (invalid ? 1 : 0); return true; }
    if (appearance->faces.size()>45) return false;
    row << (invalid ? " 3" : " 2");
    const auto write_face=[&](const TextureFace& face) {
        row << ' ' << asset_pseudonym(face.texture,hidden && !avatar::special_texture(face.texture) ? capture::Kind::identity : capture::Kind::texture) << ' ' << asset_pseudonym(face.material,hidden ? capture::Kind::identity : capture::Kind::legacy_material);
        for (const auto c:face.color) row << ' ' << unsigned(c);
        row << ' ' << face.scale_s << ' ' << face.scale_t << ' ' << face.offset_s << ' ' << face.offset_t << ' '
            << face.rotation << ' ' << unsigned(face.bump) << ' ' << unsigned(face.media) << ' ' << unsigned(face.glow);
    };
    write_face(appearance->base); row << ' ' << appearance->faces.size();
    for (const auto& face:appearance->faces) write_face(face);
    return bool(row);
}
bool ReplayRecorder::write_override(std::ostream& row,const material::OverrideUpdate& update,bool hidden) {
    if (!material::valid_override(update)) return false;
    row << ' ' << update.local_id << ' ' << update.faces.size();
    for (const auto& face:update.faces) {
        const auto& value=face.value; row << ' ' << unsigned(face.face);
        for (const auto& texture:value.textures) {
            if (!texture) row << " 0";
            else if (!*texture) row << " 1";
            else row << " 2 " << asset_pseudonym(**texture,hidden && !avatar::special_texture(**texture) ? capture::Kind::identity : capture::Kind::texture);
        }
        for (const auto& transform:value.transforms) {
            const unsigned mask=unsigned(bool(transform.offset))|unsigned(bool(transform.scale))*2|unsigned(bool(transform.rotation))*4;
            row << ' ' << mask;
            if (transform.offset) for (auto x:*transform.offset) row << ' ' << x;
            if (transform.scale) for (auto x:*transform.scale) row << ' ' << x;
            if (transform.rotation) row << ' ' << *transform.rotation;
        }
        const unsigned mask=unsigned(bool(value.base_color))|unsigned(bool(value.emissive))*2|unsigned(bool(value.metallic))*4|
            unsigned(bool(value.roughness))*8|unsigned(bool(value.alpha_cutoff))*16|unsigned(bool(value.normal_scale))*32|
            unsigned(bool(value.occlusion_strength))*64|unsigned(bool(value.emissive_strength))*128|
            unsigned(bool(value.alpha))*256|unsigned(bool(value.double_sided))*512;
        row << ' ' << mask;
        if (value.base_color) for (auto x:*value.base_color) row << ' ' << x;
        if (value.emissive) for (auto x:*value.emissive) row << ' ' << x;
        for (const auto* x:{&value.metallic,&value.roughness,&value.alpha_cutoff,&value.normal_scale,&value.occlusion_strength,&value.emissive_strength})
            if (*x) row << ' ' << **x;
        if (value.alpha) row << ' ' << unsigned(*value.alpha);
        if (value.double_sided) row << ' ' << unsigned(*value.double_sided);
    }
    return bool(row);
}
bool ReplayRecorder::append(const session::WorldEvent& event, std::uint32_t sequence, std::optional<std::uint64_t> time_us) {
    if (!camera_ || records_ >= max_replay_records) return good_ = false;
    std::ostringstream row; row.imbue(std::locale::classic()); row << std::setprecision(std::numeric_limits<float>::max_digits10);
    const auto time=timestamp(time_us);
    if (const auto* value=std::get_if<material::TerrainOverrides>(&event)) {
        material::OverrideUpdate update; update.local_id=1;
        for (unsigned i=0;i<4;++i) update.faces.push_back({std::uint8_t(i),value->layers[i]});
        row<<"terrain_pbr "<<sequence<<' '<<time;
        if (!write_override(row,update)) return good_=false;
    } else if (const auto* region=std::get_if<session::Region>(&event)) {
        if (!session::valid_terrain(region->terrain) || !scalar(region->water_height,65536)) return good_=false;
        row<<"terrain "<<sequence<<' '<<time<<' '<<unsigned(region->water_height_known)<<' '<<region->water_height;
        for (const auto& id:region->terrain.textures) row<<' '<<asset_pseudonym(id,capture::Kind::terrain);
        for (auto height:region->terrain.start_height) row<<' '<<height;
        for (auto range:region->terrain.height_range) row<<' '<<range;
    } else if (const auto* p = std::get_if<TerrainPatch>(&event)) {
        row << "land " << sequence << ' ' << time << ' ' << p->id;
        for (const auto h : p->heights) row << ' ' << h;
    } else if (const auto* o = std::get_if<FullObject>(&event)) {
        const auto id=object_pseudonym(o->global_id);
        const auto type=o->shape.sculpt_type&7;
        const auto kind=type==5 || type==6 ? capture::Kind::mesh : type>=1 && type<=4 ? capture::Kind::texture : capture::Kind::unknown;
        const auto asset=asset_pseudonym(o->asset_id,o->probe ? capture::Kind::identity : kind);
        if (o->probe) probe_objects_.insert(o->local_id); else probe_objects_.erase(o->local_id);
        const auto& s=o->shape;
        row << "full " << sequence << ' ' << time << ' ' << o->local_id << ' ' << id << ' ' << o->parent_id << ' '
            << unsigned(o->pcode) << ' ' << unsigned(o->material);
        for (auto x : o->position) row << ' ' << x;
        for (auto x : o->rotation) row << ' ' << x;
        for (auto x : o->scale) row << ' ' << x;
        row << ' ' << unsigned(s.path) << ' ' << unsigned(s.profile) << ' ' << s.path_begin << ' ' << s.path_end << ' '
            << unsigned(s.scale_x) << ' ' << unsigned(s.scale_y) << ' ' << int(s.shear_x) << ' ' << int(s.shear_y) << ' '
            << int(s.twist) << ' ' << int(s.twist_begin) << ' ' << int(s.radius) << ' ' << int(s.taper_x) << ' '
            << int(s.taper_y) << ' ' << unsigned(s.revolutions) << ' ' << int(s.skew) << ' ' << s.profile_begin << ' '
            << s.profile_end << ' ' << s.hollow << ' ' << unsigned(s.sculpt_type) << ' ' << s.sculpt << ' ' << s.flexible << ' ' << asset;
        if (!write_appearance(row,o->appearance,o->appearance_invalid,bool(o->probe))) return good_=false;
        if (o->pbr_faces.size()>45) return good_=false;
        row << ' ' << o->pbr_faces.size();
        for (const auto& face:o->pbr_faces) row << ' ' << unsigned(face.face) << ' ' << asset_pseudonym(face.material,o->probe ? capture::Kind::identity : capture::Kind::pbr_material);
        row << ' ' << bool(o->light);
        if (o->light) {
            for (const auto component:o->light->color) row << ' ' << unsigned(component);
            row << ' ' << o->light->radius << ' ' << o->light->cutoff << ' ' << o->light->falloff;
        }
        row << ' ' << bool(o->projector);
        if (o->projector) {
            row << ' ' << asset_pseudonym(o->projector->texture,capture::Kind::texture);
            for (const auto value:o->projector->params) row << ' ' << value;
        }
        row<<' '<<bool(o->probe);
        if (o->probe) row<<' '<<o->probe->ambiance<<' '<<o->probe->near_clip<<' '<<unsigned(o->probe->flags);
        write_kinematics(row,o->state,o->kinematics);
    } else if (const auto* m = std::get_if<Motion>(&event)) {
        row << "motion " << sequence << ' ' << time << ' ' << m->local_id << ' ' << m->avatar;
        for (auto x : m->position) row << ' ' << x;
        for (auto x : m->rotation) row << ' ' << x;
        if (!write_appearance(row,m->appearance,m->appearance_invalid,probe_objects_.contains(m->local_id))) return good_=false;
        if (m->appearance || m->appearance_invalid) row << ' ' << m->appearance_sequence.value_or(m->sequence);
        write_kinematics(row,m->state,m->kinematics);
    } else if (const auto* value=std::get_if<avatar::Appearance>(&event)) {
        if (!avatar::valid(*value)) return good_=false;
        row<<"avatar_appearance "<<sequence<<' '<<time<<' '<<object_pseudonym(value->id);
        if (!write_appearance(row,value->textures,false)) return good_=false;
        row<<' '<<value->parameters.size(); for (auto x:value->parameters) row<<' '<<unsigned(x);
        row<<' '<<bool(value->version);
        if (value->version) row<<' '<<unsigned(value->version->version)<<' '<<value->version->cof<<' '<<value->version->flags;
        row<<' '<<bool(value->hover); if (value->hover) for (auto x:*value->hover) row<<' '<<x;
        row<<' '<<bool(value->attachments);
        if (value->attachments) {
            row<<' '<<value->attachments->size();
            for (const auto& a:*value->attachments) row<<' '<<object_pseudonym(a.id)<<' '<<unsigned(a.point);
        }
    } else if (const auto* value=std::get_if<avatar::Animations>(&event)) {
        // The replay format has no Animesh rows yet; an ObjectAnimation must not
        // replay as an avatar's animation list.
        if (value->object) return good_;
        if (!avatar::valid(*value)) return good_=false;
        row<<"avatar_animations "<<sequence<<' '<<time<<' '<<object_pseudonym(value->id)<<' '<<value->playing.size();
        for (const auto& a:value->playing) {
            const auto expression=a.expression ? a.expression : avatar::expression_id(a.id);
            row<<' '<<asset_pseudonym(a.id,expression ? capture::Kind::identity : capture::Kind::animation)<<' '<<a.sequence<<' '
               <<(a.ground_sit || a.id==avatar::ground_sit_animation)<<' '<<expression<<' '<<unsigned(a.body|avatar::body_role(a.id));
        }
        row<<' '<<value->sources.size(); for (const auto& id:value->sources) row<<' '<<object_pseudonym(id);
        row<<' '<<value->unsupported_physical_events;
    } else if(const auto* value=std::get_if<avatar::LookAt>(&event)) {
        if(!avatar::valid(*value))return good_=false;
        row<<"avatar_look "<<sequence<<' '<<time<<' '<<object_pseudonym(value->id)<<' '<<object_pseudonym(value->target)<<' '
           <<unsigned(value->type)<<' '<<value->duration<<std::setprecision(17);
        for(auto x:value->position)row<<' '<<x;
    } else if (const auto* update=std::get_if<material::OverrideUpdate>(&event)) {
        row << (update->sequence ? "override " : "override_eq ") << sequence << ' ' << time; if (!write_override(row,*update,probe_objects_.contains(update->local_id))) return good_=false;
    } else if (const auto* r = std::get_if<session::RemovedObject>(&event)) {
        probe_objects_.erase(r->local_id); row << "remove " << sequence << ' ' << time << ' ' << r->local_id;
    } else return true;
    row << '\n'; ++records_; return write(row.str());
}
bool ReplayRecorder::finish(const World& live, const Terrain& terrain) {
    std::uint32_t rank=0;
    for (const auto& [id,pseudo]:asset_pseudonyms_) {
        if (!write("asset_order "+std::to_string(pseudo)+" "+std::to_string(++rank)+"\n")) return false;
    }
    output_.flush(); good_ = good_ && bool(output_); output_.close();
    if (!good_ || !camera_) return false;
    const auto events = load_replay(path_); if (!events) return false;
    World replay(1); Terrain replay_terrain; std::uint64_t replay_region=0;
    for (const auto& e : *events) {
        if (!e.world) continue;
        if (const auto* movement = std::get_if<session::Movement>(&*e.world)) {replay.set_region(movement->region_handle);replay_region=movement->region_handle;}
        else if (const auto* patch = std::get_if<TerrainPatch>(&*e.world)) replay_terrain.update(*patch,e.sequence);
        else if (const auto* object = std::get_if<FullObject>(&*e.world)) replay.full(1,*object);
        else if (const auto* motion = std::get_if<Motion>(&*e.world)) replay.motion(1,*motion);
        else if (const auto* removed = std::get_if<session::RemovedObject>(&*e.world)) replay.remove(1,e.sequence,replay_region,removed->local_id);
        else if (const auto* override_value=std::get_if<material::OverrideUpdate>(&*e.world)) replay.material_override(1,*override_value);
        else if (const auto* value=std::get_if<avatar::Appearance>(&*e.world)) replay.avatar_appearance(1,*value);
        else if (const auto* value=std::get_if<avatar::Animations>(&*e.world)) replay.avatar_animations(1,*value);
        else if (const auto* value=std::get_if<avatar::LookAt>(&*e.world)) replay.avatar_look(1,*value,e.time_us.value_or(0));
    }
    if (live.avatars().size()!=replay.avatars().size() || live.objects().size() != replay.objects().size() || live.tombstones() != replay.tombstones() ||
        live.pending_motions().size() != replay.pending_motions().size() ||
        live.pending_overrides().size()!=replay.pending_overrides().size() || terrain.size() != replay_terrain.size()) return false;
    const auto map_id=[&](session::Uuid& id) {
        if (std::none_of(id.begin(),id.end(),[](auto b) { return b!=0; })) return true;
        const auto found=asset_pseudonyms_.find(id); if (found==asset_pseudonyms_.end()) return false;
        id=pseudo_id(found->second); return true;
    };
    const auto map_texture=[&](session::Uuid& id) { return avatar::special_texture(id).has_value() || map_id(id); };
    const auto normalize=[&](std::optional<TextureEntry>& appearance) {
        if (!appearance) return true;
        const auto map_face=[&](TextureFace& face) { return map_texture(face.texture) && map_id(face.material); };
        if (!map_face(appearance->base)) return false;
        for (auto& face:appearance->faces) if (!map_face(face)) return false;
        return true;
    };
    const auto normalize_overrides=[&](std::vector<material::FaceOverride>& overrides) {
        for (auto& face:overrides) for (auto& texture:face.value.textures)
            if (texture && *texture && !map_texture(**texture)) return false;
        return true;
    };
    for (const auto& [id,object] : live.objects()) {
        const auto* other = replay.find(id); const auto pseudo = pseudonyms_.find(object.description.global_id);
        if (!other || pseudo == pseudonyms_.end()) return false;
        session::Uuid expected{}; for (unsigned i=0;i<4;++i) expected[i]=std::uint8_t(pseudo->second>>(8*i));
        session::Uuid expected_asset{};
        if (std::any_of(object.description.asset_id.begin(),object.description.asset_id.end(),[](auto b) { return b!=0; })) {
            const auto asset=asset_pseudonyms_.find(object.description.asset_id); if (asset==asset_pseudonyms_.end()) return false;
            for (unsigned i=0;i<4;++i) expected_asset[i]=std::uint8_t(asset->second>>(8*i));
        }
        auto expected_appearance=object.description.appearance; if (!normalize(expected_appearance)) return false;
        auto expected_pbr=object.description.pbr_faces;
        for (auto& face:expected_pbr) if (!map_id(face.material)) return false;
        auto expected_projector=object.description.projector;
        if (expected_projector && !map_texture(expected_projector->texture)) return false;
        auto expected_overrides=object.overrides; if (!normalize_overrides(expected_overrides)) return false;
        if (other->description.global_id != expected || other->description.parent_id != object.description.parent_id ||
            other->description.asset_id != expected_asset || other->description.state!=object.description.state ||
            other->description.kinematics!=object.description.kinematics || other->state!=object.state || other->kinematics!=object.kinematics ||
            other->description.pcode != object.description.pcode || other->description.material != object.description.material ||
            other->description.pbr_faces != expected_pbr ||
            other->description.probe != object.description.probe || other->description.light != object.description.light || other->description.projector != expected_projector ||
            other->description.appearance != expected_appearance || other->description.appearance_invalid != object.description.appearance_invalid ||
            other->description.shape != object.description.shape || other->description.position != object.description.position ||
            other->description.rotation != object.description.rotation || other->description.scale != object.description.scale || other->local != object.local ||
            other->description_sequence != object.description_sequence || other->motion_sequence != object.motion_sequence ||
            other->appearance_sequence != object.appearance_sequence || other->override_sequence!=object.override_sequence || other->overrides!=expected_overrides ||
            bool(live.pose(id)) != bool(replay.pose(id)) || (live.pose(id) && live.pose(id) != replay.pose(id))) return false;
    }
    const auto map_object=[&](session::Uuid& id) {
        if (std::none_of(id.begin(),id.end(),[](auto b){return b!=0;})) return true;
        const auto found=pseudonyms_.find(id); if (found==pseudonyms_.end()) return false;
        id=pseudo_id(found->second); return true;
    };
    for (const auto& [id,state]:live.avatars()) {
        auto pseudo=id; if (!map_object(pseudo)) return false;
        const auto found=replay.avatars().find(pseudo); if (found==replay.avatars().end()) return false;
        const auto& other=found->second;
        if (state.lifetime!=other.lifetime || state.revision!=other.revision ||
            bool(state.appearance)!=bool(other.appearance) || bool(state.animations)!=bool(other.animations) || bool(state.look)!=bool(other.look)) return false;
        if (state.appearance) {
            auto value=*state.appearance; value.region=42; value.id=pseudo;
            if (!normalize(value.textures)) return false;
            if (value.attachments) for (auto& a:*value.attachments) if (!map_object(a.id)) return false;
            if (value!=*other.appearance) return false;
        }
        if (state.animations) {
            auto value=*state.animations; value.region=42; value.id=pseudo;
            for (auto& a:value.playing) {a.ground_sit|=a.id==avatar::ground_sit_animation;a.body|=avatar::body_role(a.id);
                if(!a.expression)a.expression=std::uint8_t(avatar::expression_id(a.id));if (!map_id(a.id)) return false;}
            for (auto& id:value.sources) if (!map_object(id)) return false;
            if (value!=*other.animations) return false;
        }
        if(state.look) {
            auto value=*state.look;value.region=42;value.id=pseudo;
            if(!map_object(value.target) || value!=*other.look)return false;
        }
    }
    for (const auto& [id,motion] : live.pending_motions()) {
        const auto it = replay.pending_motions().find(id); if (it == replay.pending_motions().end()) return false;
        auto normalized = motion; normalized.region = 42;
        if (!normalize(normalized.appearance) || normalized != it->second) return false;
    }
    for (const auto& [id,update]:live.pending_overrides()) {
        const auto it=replay.pending_overrides().find(id); if (it==replay.pending_overrides().end()) return false;
        auto normalized=update; normalized.region=42;
        if (!normalize_overrides(normalized.faces) || normalized!=it->second) return false;
    }
    for (std::uint16_t id=0; id<1024; ++id) {
        const auto a=terrain.get(id), b=replay_terrain.get(id);
        if (bool(a)!=bool(b) || (a && (a->second!=b->second || a->first.id!=b->first.id || a->first.heights!=b->first.heights))) return false;
    }
    return true;
}
}
