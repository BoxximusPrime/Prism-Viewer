#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "asset_bundle.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace prism::capture {
namespace {
constexpr std::size_t entry_limit=16384, file_limit=21*1024*1024;
constexpr std::uint64_t bundle_limit=8ull*1024*1024*1024, failure_limit=64ull*1024*1024;
constexpr std::size_t failure_count_limit=32;
constexpr std::uint64_t pbr_failure_limit=16ull*1024*1024;
constexpr std::size_t pbr_failure_count_limit=32, pbr_failure_body_limit=2*1024*1024;
using Bytes=std::vector<std::uint8_t>;
void u32(Bytes& out,std::uint32_t value) { for (unsigned n=0;n<4;++n) out.push_back(std::uint8_t(value>>(n*8))); }
void f32(Bytes& out,float value) { u32(out,std::bit_cast<std::uint32_t>(value)); }
std::array<std::uint8_t,32> hash(std::span<const std::uint8_t> data) {
    BCRYPT_ALG_HANDLE algorithm=nullptr; std::array<std::uint8_t,32> digest{};
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw std::runtime_error("bundle hash unavailable");
    const auto result=BCryptHash(algorithm,nullptr,0,const_cast<PUCHAR>(data.data()),ULONG(data.size()),digest.data(),ULONG(digest.size()));
    BCryptCloseAlgorithmProvider(algorithm,0);
    if (result<0) throw std::runtime_error("bundle hash failed"); return digest;
}
std::string hex(std::span<const std::uint8_t> bytes) {
    constexpr char digits[]="0123456789abcdef"; std::string result; result.reserve(bytes.size()*2);
    for (const auto b:bytes) { result.push_back(digits[b>>4]); result.push_back(digits[b&15]); } return result;
}
Bytes mesh_bytes(const MeshData& mesh,unsigned lod,const mesh::Skin* skin,const std::vector<mesh::Influence>* influences) {
    if (lod>3 || mesh.vertices.empty() || mesh.indices.empty() || mesh.sections.size()>45 ||
        mesh.vertices.size()>UINT32_MAX || mesh.indices.size()>UINT32_MAX ||
        mesh.vertices.size()*sizeof(Vertex)+mesh.indices.size()*4>max_mesh_geometry_bytes) throw std::runtime_error("bundle mesh invalid");
    if (mesh.uv_fallback_mask && (mesh.sections.empty() || mesh.sections.size()>32 ||
        (mesh.sections.size()<32 && (mesh.uv_fallback_mask>>mesh.sections.size())))) throw std::runtime_error("bundle UV fallback mask invalid");
    if (skin && (!influences || influences->size()!=mesh.vertices.size() ||
        mesh.vertices.size()*sizeof(Vertex)+mesh.indices.size()*4+influences->size()*sizeof(mesh::Influence)>max_mesh_geometry_bytes))
        throw std::runtime_error("bundle weighted geometry invalid");
    Bytes out{'P','R','M','E','S','H','0',std::uint8_t(skin ? '3' : '2')};
    u32(out,unsigned(mesh.vertices.size())); u32(out,unsigned(mesh.indices.size())); u32(out,unsigned(mesh.sections.size())); u32(out,lod);
    u32(out,mesh.uv_fallback_mask);
    for (const auto& v:mesh.vertices) {
        for (float x:{v.position.x,v.position.y,v.position.z,v.normal.x,v.normal.y,v.normal.z,v.texcoord.x,v.texcoord.y}) {
            if (!std::isfinite(x)) throw std::runtime_error("bundle mesh nonfinite"); f32(out,x);
        }
    }
    for (const auto index:mesh.indices) { if (index>=mesh.vertices.size()) throw std::runtime_error("bundle index invalid"); u32(out,index); }
    for (const auto& section:mesh.sections) {
        if (section.first_vertex>mesh.vertices.size() || section.vertex_count>mesh.vertices.size()-section.first_vertex ||
            section.first_index>mesh.indices.size() || section.index_count>mesh.indices.size()-section.first_index)
            throw std::runtime_error("bundle section invalid");
        u32(out,section.first_vertex); u32(out,section.vertex_count); u32(out,section.first_index); u32(out,section.index_count);
    }
    if (skin) {const auto captured=mesh::capture_skin(*skin,*influences); out.insert(out.end(),captured.begin(),captured.end());}
    return out;
}
Bytes texture_bytes(const texture::Image& image) {
    if (!image.width || !image.height || image.width>2048 || image.height>2048 ||
        image.rgba.size()!=std::uint64_t(image.width)*image.height*4 ||
        (!image.morph_mask.empty() && image.morph_mask.size()!=std::uint64_t(image.width)*image.height)) throw std::runtime_error("bundle image invalid");
    Bytes out{'P','R','T','E','X','0','0','1'}; u32(out,image.width); u32(out,image.height);
    if(!image.morph_mask.empty()) out[7]='2';
    out.insert(out.end(),image.rgba.begin(),image.rgba.end());out.insert(out.end(),image.morph_mask.begin(),image.morph_mask.end());return out;
}
bool valid_failure(const mesh::DecodeFailure& failure) {
    if ((failure.stage!=1 && failure.stage!=2) || failure.lod>3 || failure.error==mesh::DecodeError::none ||
        failure.error==mesh::DecodeError::cancelled || !failure.received_prefix_bytes || failure.received_prefix_bytes>65536 ||
        failure.header_bytes>65536 || failure.lod_offset>64*1024*1024 || failure.lod_data.size()>8*1024*1024) return false;
    if (failure.stage==1) return !failure.header_bytes && !failure.lod_offset && !failure.lod_size && failure.lod_data.empty();
    return failure.header_bytes && failure.lod_size && failure.lod_size==failure.lod_data.size() &&
           failure.lod_size<=64*1024*1024-failure.lod_offset;
}
Bytes failure_bytes(const mesh::DecodeFailure& failure) {
    if (!valid_failure(failure)) throw std::runtime_error("bundle diagnostic invalid");
    Bytes out{'P','R','F','A','I','L','0','2'};
    u32(out,failure.stage); u32(out,unsigned(failure.error)); u32(out,failure.lod);
    u32(out,failure.header_bytes); u32(out,failure.lod_offset); u32(out,failure.lod_size);
    u32(out,failure.received_prefix_bytes); u32(out,unsigned(failure.lod_data.size()));
    out.insert(out.end(),failure.lod_data.begin(),failure.lod_data.end()); return out;
}
bool safe_pbr_diagnostic(std::span<const std::uint8_t> body,const material::ParseDiagnostics& info) {
    // Opaque compressed payloads cannot be inspected. Known URL and secret
    // markers are rejected rather than copied into local diagnostics.
    if (body.empty() || body.size()>pbr_failure_body_limit || info.body_bytes!=body.size() ||
        (info.encoding==material::AssetEncoding::gzip || info.encoding==material::AssetEncoding::zlib) || info.asset==material::AssetFailure::none ||
        unsigned(info.encoding)>=unsigned(material::AssetEncoding::count) || unsigned(info.asset)>=unsigned(material::AssetFailure::count) ||
        unsigned(info.gltf)>=unsigned(material::GltfFailure::count) || unsigned(info.texture)>=unsigned(material::TextureFailure::count) ||
        unsigned(info.uri)>=unsigned(material::UriShape::count)) return false;
    constexpr std::array<std::string_view,16> forbidden={"://","http:","https:","http%3a","https%3a","data:","password","passwd",
        "authorization","credential","session","token","cookie","secret","bearer ","capability"};
    const auto lower=[](std::uint8_t c) { return char(c>='A' && c<='Z' ? c+('a'-'A') : c); };
    for (std::size_t i=0;i<body.size();++i) {
        const auto first=lower(body[i]);
        if (first!=':' && first!='h' && first!='d' && first!='p' && first!='a' && first!='c' &&
            first!='s' && first!='t' && first!='b') continue;
        for (const auto word:forbidden) {
            if (first!=word.front() || word.size()>body.size()-i) continue;
            std::size_t j=1; while (j<word.size() && lower(body[i+j])==word[j]) ++j;
            if (j==word.size()) return false;
        }
    }
    return true;
}
Bytes pbr_failure_bytes(std::span<const std::uint8_t> body,const material::ParseDiagnostics& info) {
    if (!safe_pbr_diagnostic(body,info)) throw std::runtime_error("bundle material diagnostic invalid");
    Bytes out{'P','R','P','B','F','0','0','1'};
    for (auto value:{unsigned(info.encoding),unsigned(info.asset),unsigned(info.gltf),unsigned(info.texture),unsigned(info.uri),
                     info.body_bytes,info.json_bytes,unsigned(body.size())}) u32(out,value);
    out.insert(out.end(),body.begin(),body.end()); return out;
}
std::optional<std::uint32_t> number(const session::Uuid& id) {
    for (std::size_t i=4;i<id.size();++i) if (id[i]) return std::nullopt;
    std::uint32_t result=0; for (unsigned i=0;i<4;++i) result|=std::uint32_t(id[i])<<(i*8);
    return result ? std::optional(result) : std::nullopt;
}
bool valid_pbr(const material::Pbr& value) {
    const auto bounded=[](float x,float lo,float hi) { return std::isfinite(x) && x>=lo && x<=hi; };
    for (float x:value.base_color) if (!bounded(x,0,1)) return false;
    for (float x:value.emissive) if (!bounded(x,0,1)) return false;
    if (!bounded(value.metallic,0,1) || !bounded(value.roughness,0,1) || !bounded(value.alpha_cutoff,0,1) ||
        !bounded(value.normal_scale,-1.e6f,1.e6f) || !bounded(value.occlusion_strength,0,1) ||
        !bounded(value.emissive_strength,0,1.e6f) || unsigned(value.alpha)>unsigned(material::Alpha::blend)) return false;
    for (const auto& texture:value.textures) {
        if (texture.image && !number(*texture.image)) return false;
        for (float x:texture.transform.offset) if (!bounded(x,-1.e6f,1.e6f)) return false;
        for (float x:texture.transform.scale) if (!bounded(x,-1.e6f,1.e6f)) return false;
        if (!bounded(texture.transform.rotation,-1.e6f,1.e6f)) return false;
    }
    return true;
}
Bytes pbr_bytes(const material::Pbr& value) {
    if (!valid_pbr(value)) throw std::runtime_error("bundle material invalid");
    Bytes out{'P','R','P','B','R','0','0','1'};
    for (const auto& texture:value.textures) {
        u32(out,texture.image ? *number(*texture.image) : 0);
        for (float x:texture.transform.offset) f32(out,x);
        for (float x:texture.transform.scale) f32(out,x);
        f32(out,texture.transform.rotation);
    }
    for (float x:value.base_color) f32(out,x);
    for (float x:value.emissive) f32(out,x);
    for (float x:{value.metallic,value.roughness,value.alpha_cutoff,value.normal_scale,value.occlusion_strength,value.emissive_strength}) f32(out,x);
    u32(out,unsigned(value.alpha)); u32(out,unsigned(value.double_sided)); return out;
}
Bytes legacy_bytes(const legacy::Material& value) {
    if (!legacy::valid_material(value)) throw std::runtime_error("bundle legacy material invalid");
    Bytes out{'P','R','L','E','G','0','0','1'};
    for (const auto* texture:{&value.normal,&value.specular}) {
        if (texture->image && !number(*texture->image)) throw std::runtime_error("bundle legacy identity invalid");
        u32(out,texture->image ? *number(*texture->image) : 0);
        for (float x:texture->transform.offset) f32(out,x);
        for (float x:texture->transform.scale) f32(out,x);
        f32(out,texture->transform.rotation);
    }
    for (auto x:value.specular_color) u32(out,x);
    for (auto x:{value.exponent,value.environment,value.alpha_mode,value.alpha_cutoff}) u32(out,x);
    return out;
}
std::filesystem::path filename(const std::filesystem::path& dir,Kind kind,std::uint32_t pseudo) {
    return dir/((kind==Kind::mesh ? L"mesh-" : kind==Kind::texture ? L"texture-" :
                 kind==Kind::legacy_material ? L"legacy-material-" : kind==Kind::animation ? L"animation-" : L"pbr-material-")+std::to_wstring(pseudo)+L".bin");
}
std::filesystem::path failure_filename(const std::filesystem::path& dir,std::uint32_t pseudo) {
    return dir/(L"mesh-failure-"+std::to_wstring(pseudo)+L".bin");
}
std::filesystem::path pbr_failure_filename(const std::filesystem::path& dir,std::uint32_t pseudo) {
    return dir/(L"pbr-failure-"+std::to_wstring(pseudo)+L".bin");
}
std::optional<Bytes> read(const std::filesystem::path& path) {
    std::error_code ec; const auto size=std::filesystem::file_size(path,ec);
    if (ec || size<40 || size>file_limit) return std::nullopt;
    std::ifstream input(path,std::ios::binary); if (!input) return std::nullopt;
    Bytes bytes(std::size_t(size),0); input.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
    if (!input) return std::nullopt;
    const auto body=std::span(bytes).first(bytes.size()-32); const auto digest=hash(body);
    if (!std::equal(digest.begin(),digest.end(),bytes.end()-32)) return std::nullopt;
    bytes.resize(bytes.size()-32); return bytes;
}
struct Reader {
    std::span<const std::uint8_t> data; std::size_t at=0; bool valid=true;
    std::uint32_t u32() {
        if (!valid || data.size()-at<4) { valid=false; return 0; }
        std::uint32_t value=0; for (unsigned i=0;i<4;++i) value|=std::uint32_t(data[at++])<<(8*i); return value;
    }
    float f32() { return std::bit_cast<float>(u32()); }
};
}

BundleWriter::BundleWriter(std::filesystem::path directory) : directory_(std::move(directory)) {
    std::error_code ec;
    if (directory_.empty() || std::filesystem::exists(directory_,ec) || ec || !std::filesystem::create_directories(directory_,ec) || ec) return;
    try { good_=true; worker_=std::thread([this] { run(); }); } catch (...) { good_=false; }
}
BundleWriter::~BundleWriter() { finish(); if (worker_.joinable()) worker_.join(); }
bool BundleWriter::good() const { std::lock_guard lock(mutex_); return good_; }
bool BundleWriter::finished() const { std::lock_guard lock(mutex_); return finished_; }
BundleStats BundleWriter::stats() const {
    std::lock_guard lock(mutex_); BundleStats result;
    result.queued_bytes=queued_bytes_; result.inflight_bytes=inflight_bytes_; result.reserved_bytes=reserved_bytes_;
    result.rejected=rejected_; result.good=good_; result.finished=finished_;
    for (const auto& [id,entry]:entries_) {
        const auto count=[&](const State& state) {
            if (state.status==Status::saved) ++result.saved;
            else if (state.status==Status::overflow) ++result.overflow;
            else ++result.missing;
        };
        if (entry.kinds&unsigned(Kind::mesh)) count(entry.mesh);
        if (entry.mesh_failure.status==Status::saved) ++result.failed_mesh_saved;
        if (entry.mesh_failure.status==Status::overflow) ++result.failed_mesh_overflow;
        if (entry.pbr_failure.status==Status::saved) ++result.failed_pbr_saved;
        if (entry.pbr_failure.status==Status::overflow) ++result.failed_pbr_overflow;
        if (entry.pbr_failure.status==Status::blocked) ++result.failed_pbr_blocked;
        if (entry.kinds&unsigned(Kind::texture)) count(entry.texture);
        if (entry.kinds&unsigned(Kind::pbr_material)) count(entry.pbr);
        if (entry.kinds&unsigned(Kind::legacy_material)) count(entry.legacy);
        if (entry.kinds&unsigned(Kind::animation)) count(entry.animation);
        if ((entry.kinds&unsigned(Kind::terrain)) && !(entry.kinds&(unsigned(Kind::texture)|unsigned(Kind::pbr_material)))) ++result.missing;
        for (const auto kind:{Kind::unknown})
            if (entry.kinds&unsigned(kind)) ++result.unsupported;
    }
    result.complete=result.finished && result.good && replay_complete_ && !result.rejected && !result.missing && !result.overflow && !result.unsupported;
    return result;
}
void BundleWriter::finish(bool replay_complete) {
    std::lock_guard lock(mutex_); if (!finishing_) { replay_complete_=replay_complete; finishing_=true; }
    changed_.notify_all();
}
void BundleWriter::fail() {
    std::lock_guard lock(mutex_); good_=false; ++rejected_; finishing_=true; changed_.notify_all();
}
void BundleWriter::add_identity(const session::Uuid& id,std::uint32_t pseudo,Kind kind) {
    if (!pseudo) return;
    std::lock_guard lock(mutex_); if (!good_ || finishing_) return;
    if (const auto assigned=assigned_.find(pseudo);assigned!=assigned_.end() && assigned->second!=id) { ++rejected_; return; }
    auto found=entries_.find(id);
    if (found==entries_.end()) {
        if (entries_.size()>=entry_limit) { ++rejected_; return; }
        found=entries_.emplace(id,Entry{}).first; found->second.pseudo=pseudo; assigned_.emplace(pseudo,id);
    }
    if (!found->second.pseudo) { found->second.pseudo=pseudo; assigned_.emplace(pseudo,id); }
    if (found->second.pseudo!=pseudo) { ++rejected_; return; }
    found->second.kinds|=unsigned(kind);
    for (auto& job:queue_) if (job.id==id) job.pseudo=pseudo;
    changed_.notify_all();
}
std::uint32_t BundleWriter::assign_identity(const session::Uuid& id,Kind kind) {
    if (std::none_of(id.begin(),id.end(),[](auto byte){return byte!=0;})) return 0;
    std::lock_guard lock(mutex_); if (!good_ || finishing_) return 0;
    if (const auto found=entries_.find(id);found!=entries_.end() && found->second.pseudo) {
        found->second.kinds|=unsigned(kind); return found->second.pseudo;
    }
    if (!entries_.contains(id) && entries_.size()>=entry_limit) { ++rejected_; return 0; }
    while (next_pseudo_ && assigned_.contains(next_pseudo_)) ++next_pseudo_;
    if (!next_pseudo_) { ++rejected_; return 0; }
    const auto pseudo=next_pseudo_++;
    auto [entry,inserted]=entries_.emplace(id,Entry{}); entry->second.pseudo=pseudo; entry->second.kinds|=unsigned(kind);
    assigned_.emplace(pseudo,id);
    for (auto& job:queue_) if (job.id==id) job.pseudo=pseudo;
    changed_.notify_all(); return pseudo;
}
void BundleWriter::add_mesh(const session::Uuid& id,std::shared_ptr<const MeshData> mesh,unsigned lod,
                            std::shared_ptr<const mesh::Skin> skin,std::shared_ptr<const std::vector<mesh::Influence>> influences) {
    if (!mesh) return;
    if (bool(skin)!=bool(influences)) throw std::runtime_error("bundle incomplete skin");
    auto bytes=mesh->vertices.size()*sizeof(Vertex)+mesh->indices.size()*4+mesh->sections.size()*16+64;
    auto retained=sizeof(MeshData)+mesh->vertices.capacity()*sizeof(Vertex)+mesh->indices.capacity()*4+mesh->sections.capacity()*sizeof(MeshSection)+mesh->name.capacity();
    if (skin) {
        bytes+=86+(skin->inverse_bind.size()+skin->alternate_bind.size())*64+influences->size()*24;
        retained+=sizeof(mesh::Skin)+skin->joints.capacity()*sizeof(std::string)+
            (skin->inverse_bind.capacity()+skin->alternate_bind.capacity())*sizeof(mesh::SkinMatrix)+influences->capacity()*sizeof(mesh::Influence);
        for (const auto& name:skin->joints) {bytes+=name.size()+1; retained+=name.capacity();}
    }
    Job job; job.id=id; job.kind=Kind::mesh; job.lod=lod; job.bytes=bytes; job.retained_bytes=retained;
    job.mesh=std::move(mesh); job.skin=std::move(skin); job.influences=std::move(influences); enqueue(std::move(job));
}
void BundleWriter::add_animation(const session::Uuid& id,std::shared_ptr<const animation::Clip> clip) {
    if (!clip) return;
    Job job; job.id=id; job.kind=Kind::animation; job.bytes=clip->bytes()+64;
    job.animation=std::move(clip); enqueue(std::move(job));
}
void BundleWriter::add_failed_mesh(const session::Uuid& id,std::shared_ptr<const mesh::DecodeFailure> failure) {
    if (!failure) return;
    if (!valid_failure(*failure)) {
        std::lock_guard lock(mutex_); if (good_ && !finishing_) ++rejected_; return;
    }
    Job job; job.id=id; job.kind=Kind::mesh; job.bytes=failure->lod_data.size()+72;
    job.failure=std::move(failure); enqueue(std::move(job));
}
void BundleWriter::add_failed_pbr(const session::Uuid& id,std::span<const std::uint8_t> body,const material::ParseDiagnostics& diagnostics) {
    {
        std::lock_guard lock(mutex_); const auto found=entries_.find(id);
        if (!good_ || finishing_ || found==entries_.end() || !(found->second.kinds&(unsigned(Kind::pbr_material)|unsigned(Kind::terrain))) ||
            (found->second.pbr_failure.status!=Status::missing && found->second.pbr_failure.status!=Status::overflow)) return;
    }
    if (!safe_pbr_diagnostic(body,diagnostics)) {
        std::lock_guard lock(mutex_); const auto found=entries_.find(id);
        if (good_ && !finishing_ && found!=entries_.end()) { found->second.pbr_failure.status=Status::blocked; found->second.pbr_diagnostics=diagnostics; }
        return;
    }
    Job job; job.id=id; job.kind=Kind::pbr_material; job.bytes=body.size()+72;
    job.pbr_failure=std::make_shared<const std::vector<std::uint8_t>>(body.begin(),body.end()); job.pbr_diagnostics=diagnostics;
    enqueue(std::move(job));
}
void BundleWriter::add_texture(const session::Uuid& id,std::shared_ptr<const texture::Image> image) {
    if (!image) return;
    Job job; job.id=id; job.kind=Kind::texture; job.bytes=image->rgba.size()+image->morph_mask.size()+48;
    job.retained_bytes=texture::image_bytes(*image)+48; job.image=std::move(image); enqueue(std::move(job));
}
void BundleWriter::add_pbr(const session::Uuid& id,std::shared_ptr<const material::Pbr> value) {
    if (!value) return;
    {
        std::lock_guard lock(mutex_); const auto found=entries_.find(id);
        if (!good_ || finishing_ || found==entries_.end() || !(found->second.kinds&(unsigned(Kind::pbr_material)|unsigned(Kind::terrain)))) return;
    }
    auto sanitized=std::make_shared<material::Pbr>(*value);
    for (auto& texture:sanitized->textures) if (texture.image) {
        const auto pseudo=assign_identity(*texture.image,Kind::texture); if (!pseudo) return;
        session::Uuid id_value{}; for (unsigned i=0;i<4;++i) id_value[i]=std::uint8_t(pseudo>>(8*i));
        texture.image=id_value;
    }
    Job job; job.id=id; job.kind=Kind::pbr_material; job.bytes=std::max<std::size_t>(220,sizeof(material::Pbr));
    job.pbr=std::move(sanitized); enqueue(std::move(job));
}
void BundleWriter::add_legacy(const session::Uuid& id,std::shared_ptr<const legacy::Material> value) {
    if (!value) return;
    {
        std::lock_guard lock(mutex_); const auto found=entries_.find(id);
        if (!good_ || finishing_ || found==entries_.end() || !(found->second.kinds&unsigned(Kind::legacy_material))) return;
    }
    auto sanitized=std::make_shared<legacy::Material>(*value);
    for (auto* texture:{&sanitized->normal,&sanitized->specular}) if (texture->image) {
        const auto pseudo=assign_identity(*texture->image,Kind::texture); if (!pseudo) return;
        session::Uuid mapped{}; for (unsigned i=0;i<4;++i) mapped[i]=std::uint8_t(pseudo>>(8*i)); texture->image=mapped;
    }
    Job job; job.id=id; job.kind=Kind::legacy_material; job.bytes=std::max<std::size_t>(120,sizeof(legacy::Material));
    job.legacy=std::move(sanitized); enqueue(std::move(job));
}
void BundleWriter::enqueue(Job job) {
    std::lock_guard lock(mutex_); if (!good_ || finishing_) return;
    auto found=entries_.find(job.id);
    // Completions can precede replay identity registration; keep them in the
    // same bounded queue until the identity arrives, without repeating callbacks.
    if (found==entries_.end()) {
        if (entries_.size()>=entry_limit || job.failure || job.pbr_failure) return;
        found=entries_.emplace(job.id,Entry{}).first;
    }
    found->second.kinds|=unsigned(job.kind);
    auto& state=job.failure ? found->second.mesh_failure : job.pbr_failure ? found->second.pbr_failure : job.kind==Kind::mesh ? found->second.mesh :
                job.kind==Kind::texture ? found->second.texture : job.kind==Kind::legacy_material ? found->second.legacy :
                job.kind==Kind::animation ? found->second.animation : found->second.pbr;
    if (state.status!=Status::missing && state.status!=Status::overflow) return;
    if (job.pbr_failure) found->second.pbr_diagnostics=job.pbr_diagnostics;
    if(!job.retained_bytes) job.retained_bytes=job.bytes;
    const auto queue_limit=queue_memory_.limit();
    if (job.bytes>file_limit || queued_bytes_>queue_limit || job.retained_bytes>queue_limit-queued_bytes_ || job.bytes>bundle_limit-reserved_bytes_ || queue_.size()>=entry_limit) {
        state.status=Status::overflow; return;
    }
    if (job.failure && (failures_reserved_>=failure_count_limit || job.bytes>failure_limit-failure_bytes_reserved_)) {
        state.status=Status::overflow; return;
    }
    if (job.pbr_failure && (pbr_failures_reserved_>=pbr_failure_count_limit || job.bytes>pbr_failure_limit-pbr_failure_bytes_reserved_)) {
        state.status=Status::overflow; return;
    }
    if (job.failure) {
        ++failures_reserved_; failure_bytes_reserved_+=job.bytes;
        found->second.failure_stage=job.failure->stage; found->second.failure_error=unsigned(job.failure->error);
        found->second.failure_lod=job.failure->lod;
    }
    if (job.pbr_failure) {
        ++pbr_failures_reserved_; pbr_failure_bytes_reserved_+=job.bytes;
    }
    job.pseudo=found->second.pseudo; state.status=Status::queued;
    queued_bytes_+=job.retained_bytes; reserved_bytes_+=job.bytes; queue_.push_back(std::move(job)); changed_.notify_all();
}
void BundleWriter::run() {
    try {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                const auto registered=[&] { return std::find_if(queue_.begin(),queue_.end(),[](const auto& item){return item.pseudo!=0;}); };
                changed_.wait(lock,[&] { return finishing_ || registered()!=queue_.end(); });
                auto next=registered();
                if (next==queue_.end() && finishing_) {
                    for (const auto& item:queue_) reserved_bytes_-=item.bytes;
                    queue_.clear(); queued_bytes_=0;
                    std::erase_if(entries_,[](const auto& item){return !item.second.pseudo;});
                    break;
                }
                job=std::move(*next); queue_.erase(next); queued_bytes_-=job.retained_bytes; inflight_bytes_=job.retained_bytes;
            }
            bool saved=false; std::uint64_t written=0; std::string digest_text;
            try {
                auto data=job.failure ? failure_bytes(*job.failure) : job.pbr_failure ? pbr_failure_bytes(*job.pbr_failure,job.pbr_diagnostics) :
                          job.kind==Kind::mesh ? mesh_bytes(*job.mesh,job.lod,job.skin.get(),job.influences.get()) :
                          job.kind==Kind::texture ? texture_bytes(*job.image) : job.kind==Kind::legacy_material ? legacy_bytes(*job.legacy) :
                          job.kind==Kind::animation ? animation::capture_clip(*job.animation) : pbr_bytes(*job.pbr);
                const auto digest=hash(data); digest_text=hex(digest); data.insert(data.end(),digest.begin(),digest.end());
                std::ofstream output(job.failure ? failure_filename(directory_,job.pseudo) :
                                     job.pbr_failure ? pbr_failure_filename(directory_,job.pseudo) : filename(directory_,job.kind,job.pseudo),std::ios::binary|std::ios::trunc);
                output.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size())); output.flush();
                saved=bool(output); written=data.size();
            } catch (...) { saved=false; }
            {
                std::lock_guard lock(mutex_); auto found=entries_.find(job.id); if (found==entries_.end()) continue;
                auto& state=job.failure ? found->second.mesh_failure : job.pbr_failure ? found->second.pbr_failure : job.kind==Kind::mesh ? found->second.mesh :
                            job.kind==Kind::texture ? found->second.texture : job.kind==Kind::legacy_material ? found->second.legacy :
                            job.kind==Kind::animation ? found->second.animation : found->second.pbr;
                state.status=saved ? Status::saved : Status::error; state.bytes=saved ? written : 0;
                state.sha256=saved ? std::move(digest_text) : std::string{};
                inflight_bytes_=0;
                if (!saved) {
                    reserved_bytes_-=job.bytes;
                    if (job.failure) { failure_bytes_reserved_-=job.bytes; --failures_reserved_; }
                    if (job.pbr_failure) { pbr_failure_bytes_reserved_-=job.bytes; --pbr_failures_reserved_; }
                }
            }
        }
        std::vector<Entry> entries; std::uint64_t rejected;
        { std::lock_guard lock(mutex_); for (const auto& [id,value]:entries_) entries.push_back(value); rejected=rejected_; }
        std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b) { return a.pseudo<b.pseudo; });
        bool complete=rejected==0 && replay_complete_;
        for (const auto& entry:entries) {
            if ((entry.kinds&unsigned(Kind::mesh)) && entry.mesh.status!=Status::saved) complete=false;
            if ((entry.kinds&unsigned(Kind::texture)) && entry.texture.status!=Status::saved) complete=false;
            if ((entry.kinds&unsigned(Kind::pbr_material)) && entry.pbr.status!=Status::saved) complete=false;
            if ((entry.kinds&unsigned(Kind::legacy_material)) && entry.legacy.status!=Status::saved) complete=false;
            if ((entry.kinds&unsigned(Kind::animation)) && entry.animation.status!=Status::saved) complete=false;
            if (entry.kinds&unsigned(Kind::unknown)) complete=false;
            if ((entry.kinds&unsigned(Kind::terrain)) && !(entry.kinds&(unsigned(Kind::texture)|unsigned(Kind::pbr_material)))) complete=false;
        }
        const auto status=[](Status value) {
            switch(value) { case Status::saved:return "saved"; case Status::queued:return "queued";
                case Status::overflow:return "overflow"; case Status::error:return "error"; case Status::blocked:return "blocked"; default:return "missing"; }
        };
        std::ofstream manifest(directory_/"manifest.json",std::ios::binary|std::ios::trunc);
        manifest << "{\"version\":1,\"complete\":" << (complete ? "true" : "false") << ",\"replay_complete\":"
                 << (replay_complete_ ? "true" : "false") << ",\"rejected\":" << rejected << ",\"assets\":[";
        bool first=true;
        for (const auto& entry:entries) for (const auto kind:{Kind::mesh,Kind::texture,Kind::legacy_material,Kind::pbr_material,Kind::animation,Kind::unknown,Kind::terrain}) {
            if (!(entry.kinds&unsigned(kind))) continue;
            if (kind==Kind::terrain && (entry.kinds&(unsigned(Kind::texture)|unsigned(Kind::pbr_material)))) continue;
            if (!first) manifest << ','; first=false;
            const auto& state=kind==Kind::mesh ? entry.mesh : kind==Kind::texture ? entry.texture :
                              kind==Kind::legacy_material ? entry.legacy : kind==Kind::animation ? entry.animation : entry.pbr;
            const bool unsupported=kind==Kind::unknown;
            const auto* label=kind==Kind::mesh ? "mesh" : kind==Kind::texture ? "texture" :
                              kind==Kind::legacy_material ? "legacy_material" : kind==Kind::pbr_material ? "pbr_material" :
                              kind==Kind::animation ? "animation" : kind==Kind::terrain ? "terrain" : "unknown";
            manifest << "{\"id\":" << entry.pseudo << ",\"kind\":\"" << label
                     << "\",\"status\":\"" << (unsupported ? "unsupported" : status(state.status)) << "\",\"bytes\":"
                     << (unsupported ? 0 : state.bytes) << ",\"payload_sha256\":\"" << (unsupported ? "" : state.sha256) << '"';
            if (kind==Kind::mesh) manifest << ",\"failure_status\":\"" << status(entry.mesh_failure.status)
                << "\",\"failure_bytes\":" << entry.mesh_failure.bytes << ",\"failure_stage\":" << entry.failure_stage
                << ",\"failure_error\":" << entry.failure_error << ",\"failure_lod\":" << entry.failure_lod
                << ",\"failure_payload_sha256\":\"" << entry.mesh_failure.sha256 << '"';
            if (kind==Kind::pbr_material) manifest << ",\"failure_status\":\"" << status(entry.pbr_failure.status)
                << "\",\"failure_bytes\":" << entry.pbr_failure.bytes << ",\"failure_encoding\":" << unsigned(entry.pbr_diagnostics.encoding)
                << ",\"failure_stage\":" << unsigned(entry.pbr_diagnostics.asset) << ",\"failure_gltf\":" << unsigned(entry.pbr_diagnostics.gltf)
                << ",\"failure_texture\":" << unsigned(entry.pbr_diagnostics.texture) << ",\"failure_uri_shape\":" << unsigned(entry.pbr_diagnostics.uri)
                << ",\"failure_body_bytes\":" << entry.pbr_diagnostics.body_bytes << ",\"failure_json_bytes\":" << entry.pbr_diagnostics.json_bytes
                << ",\"failure_payload_sha256\":\"" << entry.pbr_failure.sha256 << '"';
            manifest << '}';
        }
        manifest << "]}\n"; manifest.flush();
        std::lock_guard lock(mutex_); good_=good_ && bool(manifest); finished_=true;
    } catch (...) { std::lock_guard lock(mutex_); good_=false; finished_=true; }
}

std::optional<Mesh> read_mesh(const std::filesystem::path& directory,const session::Uuid& id) {
    const auto pseudo=number(id); if (!pseudo) return std::nullopt;
    try {
        auto data=read(filename(directory,Kind::mesh,*pseudo));
        if (!data || data->size()<24) return std::nullopt;
        const bool version1=std::equal(data->begin(),data->begin()+8,"PRMESH01");
        const bool version2=std::equal(data->begin(),data->begin()+8,"PRMESH02");
        const bool version3=std::equal(data->begin(),data->begin()+8,"PRMESH03");
        if (!version1 && !version2 && !version3) return std::nullopt;
        Reader r{*data,8}; const auto vertices=r.u32(), indices=r.u32(), sections=r.u32(), lod=r.u32();
        const auto uv_fallback_mask=(version2 || version3) ? r.u32() : 0;
        const auto geometry=std::uint64_t(vertices)*32+std::uint64_t(indices)*4;
        const auto total=geometry+std::uint64_t(sections)*16;
        if (!r.valid || !vertices || !indices || sections>45 || lod>3 || geometry>max_mesh_geometry_bytes ||
            total>data->size()-r.at || (!version3 && total!=data->size()-r.at) ||
            (version3 && geometry+std::uint64_t(vertices)*sizeof(mesh::Influence)>max_mesh_geometry_bytes) || (uv_fallback_mask && (!sections || sections>32 ||
            (sections<32 && (uv_fallback_mask>>sections))))) return std::nullopt;
        auto mesh=std::make_shared<MeshData>(); mesh->name="captured mesh"; mesh->vertices.resize(vertices); mesh->indices.resize(indices); mesh->sections.resize(sections);
        mesh->uv_fallback_mask=uv_fallback_mask;
        for (auto& v:mesh->vertices) {
            v.position={r.f32(),r.f32(),r.f32()}; v.normal={r.f32(),r.f32(),r.f32()}; v.texcoord={r.f32(),r.f32()};
            for (float x:{v.position.x,v.position.y,v.position.z,v.normal.x,v.normal.y,v.normal.z,v.texcoord.x,v.texcoord.y})
                if (!std::isfinite(x) || std::abs(x)>65536.f) return std::nullopt;
        }
        for (auto& index:mesh->indices) { index=r.u32(); if (index>=vertices) return std::nullopt; }
        for (auto& section:mesh->sections) {
            section={r.u32(),r.u32(),r.u32(),r.u32()};
            if (section.first_vertex>vertices || section.vertex_count>vertices-section.first_vertex ||
                section.first_index>indices || section.index_count>indices-section.first_index) return std::nullopt;
        }
        if (!r.valid) return std::nullopt;
        Mesh result{lod,std::move(mesh)};
        if (version3) {
            auto captured=mesh::read_captured_skin(std::span(*data).subspan(r.at),vertices); if (!captured) return std::nullopt;
            result.skin=std::make_shared<mesh::Skin>(std::move(captured->skin));
            result.influences=std::make_shared<std::vector<mesh::Influence>>(std::move(captured->influences)); r.at=data->size();
        }
        if (r.at!=data->size()) return std::nullopt; return result;
    } catch (...) { return std::nullopt; }
}
std::shared_ptr<const texture::Image> read_texture(const std::filesystem::path& directory,const session::Uuid& id) {
    const auto pseudo=number(id); if (!pseudo) return {};
    try {
        auto data=read(filename(directory,Kind::texture,*pseudo));
        if (!data || data->size()<16 || !std::equal(data->begin(),data->begin()+7,"PRTEX00") || ((*data)[7]!='1' && (*data)[7]!='2')) return {};
        const bool mask=(*data)[7]=='2';
        Reader r{*data,8}; const auto width=r.u32(),height=r.u32();
        if (!r.valid || !width || !height || width>2048 || height>2048 || std::uint64_t(width)*height*(mask?5:4)!=data->size()-r.at) return {};
        auto image=std::make_shared<texture::Image>(); image->width=width; image->height=height;
        const auto split=data->begin()+r.at+std::size_t(width)*height*4;
        image->rgba.assign(data->begin()+r.at,split);if(mask) image->morph_mask.assign(split,data->end());
        for (std::size_t i=3;i<image->rgba.size();i+=4) image->opaque &= image->rgba[i]==255;
        if (!image->opaque) image->alpha_mask=texture::alpha_is_mask(image->rgba,width,height);
        return image;
    } catch (...) { return {}; }
}
std::shared_ptr<const animation::Clip> read_animation(const std::filesystem::path& directory,const session::Uuid& id) {
    const auto pseudo=number(id); if (!pseudo) return {};
    try {
        auto data=read(filename(directory,Kind::animation,*pseudo)); if (!data) return {};
        auto clip=animation::read_captured_clip(*data);
        return clip ? std::make_shared<animation::Clip>(std::move(*clip)) : nullptr;
    } catch (...) { return {}; }
}
std::shared_ptr<const material::Pbr> read_pbr(const std::filesystem::path& directory,const session::Uuid& id) {
    const auto pseudo=number(id); if (!pseudo) return {};
    try {
        auto data=read(filename(directory,Kind::pbr_material,*pseudo));
        if (!data || data->size()!=188 || !std::equal(data->begin(),data->begin()+8,"PRPBR001")) return {};
        Reader r{*data,8}; auto value=std::make_shared<material::Pbr>();
        for (auto& texture:value->textures) {
            const auto image=r.u32();
            if (image) { session::Uuid mapped{}; for (unsigned i=0;i<4;++i) mapped[i]=std::uint8_t(image>>(8*i)); texture.image=mapped; }
            for (auto& x:texture.transform.offset) x=r.f32();
            for (auto& x:texture.transform.scale) x=r.f32();
            texture.transform.rotation=r.f32();
        }
        for (auto& x:value->base_color) x=r.f32();
        for (auto& x:value->emissive) x=r.f32();
        value->metallic=r.f32(); value->roughness=r.f32(); value->alpha_cutoff=r.f32(); value->normal_scale=r.f32();
        value->occlusion_strength=r.f32(); value->emissive_strength=r.f32();
        const auto alpha=r.u32(),sided=r.u32();
        if (!r.valid || r.at!=data->size() || alpha>unsigned(material::Alpha::blend) || sided>1) return {};
        value->alpha=material::Alpha(alpha); value->double_sided=sided!=0;
        return valid_pbr(*value) ? value : nullptr;
    } catch (...) { return {}; }
}
std::shared_ptr<const legacy::Material> read_legacy(const std::filesystem::path& directory,const session::Uuid& id) {
    const auto pseudo=number(id); if (!pseudo) return {};
    try {
        auto data=read(filename(directory,Kind::legacy_material,*pseudo));
        if (!data || data->size()!=88 || !std::equal(data->begin(),data->begin()+8,"PRLEG001")) return {};
        Reader r{*data,8}; auto value=std::make_shared<legacy::Material>();
        for (auto* texture:{&value->normal,&value->specular}) {
            const auto image=r.u32();
            if (image) { session::Uuid mapped{}; for (unsigned i=0;i<4;++i) mapped[i]=std::uint8_t(image>>(8*i)); texture->image=mapped; }
            for (auto& x:texture->transform.offset) x=r.f32();
            for (auto& x:texture->transform.scale) x=r.f32();
            texture->transform.rotation=r.f32();
        }
        for (auto& x:value->specular_color) { const auto v=r.u32(); if (v>255) return {}; x=std::uint8_t(v); }
        const auto exponent=r.u32(), environment=r.u32(), alpha=r.u32(), cutoff=r.u32();
        if (!r.valid || r.at!=data->size() || exponent>255 || environment>255 || alpha>3 || cutoff>255) return {};
        value->exponent=std::uint8_t(exponent); value->environment=std::uint8_t(environment);
        value->alpha_mode=std::uint8_t(alpha); value->alpha_cutoff=std::uint8_t(cutoff);
        return legacy::valid_material(*value) ? value : nullptr;
    } catch (...) { return {}; }
}
}
