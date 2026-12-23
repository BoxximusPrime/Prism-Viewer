#include "pose_studio.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <numbers>
#include <sstream>

namespace prism::pose {
namespace {
constexpr float pi=std::numbers::pi_v<float>;
Vec3 operator+(const Vec3& a,const Vec3& b) {return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
Vec3 operator-(const Vec3& a,const Vec3& b) {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
Vec3 operator*(const Vec3& a,float s) {return {a[0]*s,a[1]*s,a[2]*s};}
float dot(const Vec3& a,const Vec3& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
Vec3 cross(const Vec3& a,const Vec3& b) {return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
float length(const Vec3& a) {return std::sqrt(dot(a,a));}
float normalize(Vec3& a) {const float l=length(a);if(l>1e-12f)a=a*(1/l);return l;}
bool finite(const Vec3& v) {return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);}
Quat unit(const Quat& q) {
    const float l=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    return l>1e-12f && std::isfinite(l) ? Quat{q[0]/l,q[1]/l,q[2]/l,q[3]/l} : Quat{0,0,0,1};
}
Quat axis_angle(Vec3 axis,float angle) {normalize(axis);const auto a=axis*std::sin(angle/2);return {a[0],a[1],a[2],std::cos(angle/2)};}
// The shortest turn taking direction `from` to `to`.
Quat between(Vec3 from,Vec3 to) {
    normalize(from);normalize(to);const float c=dot(from,to);
    if(c<-.9999f) {auto axis=cross(from,{1,0,0});if(length(axis)<.01f)axis=cross(from,{0,1,0});return axis_angle(axis,pi);}
    const auto v=cross(from,to);return unit({v[0],v[1],v[2],1+c});
}
// `v` with its part along `direction` taken out, made unit; any perpendicular when nothing is left.
Vec3 perpendicular(Vec3 v,const Vec3& direction) {
    v=v-direction*dot(v,direction);
    if(normalize(v)<.001f){v=cross(std::abs(direction[2])<.9f ? Vec3{0,0,1} : Vec3{0,1,0},direction);normalize(v);}
    return v;
}
Vec3 vec(const DirectX::XMFLOAT3& v) {return {v.x,v.y,v.z};}
Quat quat(const DirectX::XMFLOAT4& q) {return {q.x,q.y,q.z,q.w};}
DirectX::XMFLOAT3 xm(const Vec3& v) {return {v[0],v[1],v[2]};}
DirectX::XMFLOAT4 xm(const Quat& q) {return {q[0],q[1],q[2],q[3]};}
Vec3 degrees_of(const Quat& q) {const auto e=build::euler(q);return {e[0]*180/pi,e[1]*180/pi,e[2]*180/pi};}

// Pose files are the old viewer's: LLSD XML, a map with format "PrismPose", version 1 and joints, each joint a map
// of position (3 reals) and rotation (4 reals, x y z w). A small reader for just what LLSD XML can hold.
struct Llsd {
    enum class Kind : std::uint8_t {undefined,map,array,scalar} kind=Kind::undefined;
    std::string text;
    std::vector<std::pair<std::string,Llsd>> map;
    std::vector<Llsd> array;
    const Llsd* find(std::string_view key) const {for(const auto& [k,v]:map)if(k==key)return &v;return nullptr;}
};
class LlsdReader {
public:
    explicit LlsdReader(std::string_view text) : s_(text) {}
    std::optional<Llsd> document() {
        std::string tag;bool closing=false,empty=false;
        while(next_tag(tag,closing,empty))if(tag=="llsd" && !closing) {
            if(empty)return Llsd{};
            Llsd value;if(!next_tag(tag,closing,empty) || closing || !element(tag,empty,value))return std::nullopt;
            return value;
        }
        return std::nullopt;
    }
private:
    static std::string decode(std::string_view raw) {
        std::string out;
        for(std::size_t i=0;i<raw.size();++i) {
            if(raw[i]!='&'){out+=raw[i];continue;}
            const auto end=raw.find(';',i);if(end==std::string_view::npos){out+=raw[i];continue;}
            const auto name=raw.substr(i+1,end-i-1);
            if(name=="amp")out+='&';else if(name=="lt")out+='<';else if(name=="gt")out+='>';else if(name=="quot")out+='"';else if(name=="apos")out+='\'';
            else out.append(raw.substr(i,end-i+1));
            i=end;
        }
        return out;
    }
    // The next element tag after any text, skipping the declaration and comments.
    bool next_tag(std::string& name,bool& closing,bool& empty) {
        for(;;) {
            const auto open=s_.find('<',at_);if(open==std::string_view::npos)return false;
            if(s_.substr(open,4)=="<!--"){const auto end=s_.find("-->",open);if(end==std::string_view::npos)return false;at_=end+3;continue;}
            const auto close=s_.find('>',open);if(close==std::string_view::npos)return false;
            text_start_=at_;text_end_=open;at_=close+1;
            if(s_[open+1]=='?' || s_[open+1]=='!')continue;
            auto inner=s_.substr(open+1,close-open-1);
            closing=!inner.empty() && inner.front()=='/';if(closing)inner.remove_prefix(1);
            empty=!inner.empty() && inner.back()=='/';if(empty)inner.remove_suffix(1);
            const auto space=inner.find_first_of(" \t\r\n");
            name=std::string(inner.substr(0,space));
            return !name.empty();
        }
    }
    bool element(const std::string& tag,bool empty,Llsd& out) {
        if(++depth_>64)return false;
        struct Leave {int& d;~Leave(){--d;}} leave{depth_};
        std::string name;bool closing=false,inner_empty=false;
        if(tag=="map") {
            out.kind=Llsd::Kind::map;if(empty)return true;
            for(;;) {
                if(!next_tag(name,closing,inner_empty))return false;
                if(closing)return name=="map";
                if(name!="key")return false;
                std::string key;
                if(!inner_empty) {if(!next_tag(name,closing,inner_empty) || !closing || name!="key")return false;key=decode(s_.substr(text_start_,text_end_-text_start_));}
                if(!next_tag(name,closing,inner_empty) || closing)return false;
                Llsd value;if(!element(name,inner_empty,value))return false;
                out.map.emplace_back(std::move(key),std::move(value));
            }
        }
        if(tag=="array") {
            out.kind=Llsd::Kind::array;if(empty)return true;
            for(;;) {
                if(!next_tag(name,closing,inner_empty))return false;
                if(closing)return name=="array";
                Llsd value;if(!element(name,inner_empty,value))return false;
                out.array.push_back(std::move(value));
            }
        }
        if(tag=="undef"){if(empty)return true;return next_tag(name,closing,inner_empty) && closing && name==tag;}
        out.kind=Llsd::Kind::scalar;if(empty)return true;
        if(!next_tag(name,closing,inner_empty) || !closing || name!=tag)return false;
        out.text=decode(s_.substr(text_start_,text_end_-text_start_));
        return true;
    }
    std::string_view s_;
    std::size_t at_=0,text_start_=0,text_end_=0;
    int depth_=0;
};
bool numbers(const Llsd* node,float* out,unsigned count) {
    if(!node || node->kind!=Llsd::Kind::array || node->array.size()!=count)return false;
    for(unsigned i=0;i<count;++i) {
        const auto& item=node->array[i];if(item.kind!=Llsd::Kind::scalar)return false;
        try {std::size_t used=0;const double v=std::stod(item.text,&used);if(!std::isfinite(v) || std::abs(v)>1e6)return false;out[i]=float(v);}
        catch(...) {return false;}
    }
    return true;
}
std::string escape(std::string_view s) {
    std::string out;
    for(const char c:s){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else out+=c;}
    return out;
}
}

unsigned joint_group(std::string_view name) {
    const auto starts=[&](std::string_view prefix){return name.starts_with(prefix);};
    const bool left=name.find("Left")!=std::string_view::npos;
    if(starts("mHand"))return left ? 5 : 6;
    if(starts("mFace") || starts("mEye"))return 7;
    if(starts("mWing"))return 8;
    if(starts("mTail"))return 9;
    if(starts("mHind"))return 10;
    if(starts("mCollar") || starts("mShoulder") || starts("mElbow") || starts("mWrist"))return left ? 1 : 2;
    if(starts("mHip") || starts("mKnee") || starts("mAnkle") || starts("mFoot") || starts("mToe"))return left ? 3 : 4;
    if(starts("mPelvis") || starts("mSpine") || starts("mTorso") || starts("mChest") || starts("mNeck") || starts("mHead") || starts("mSkull"))return 0;
    return 11;
}
std::string joint_label(std::string_view name) {
    // The group already says face or hand: the rest of the name, split into words.
    const std::size_t start=name.starts_with("mFace") || name.starts_with("mHand") ? 5 : name.starts_with("m") ? 1 : 0;
    std::string label;
    for(std::size_t i=start;i<name.size();++i) {
        const auto c=static_cast<unsigned char>(name[i]);
        if(i>start && (std::isupper(c) || (std::isdigit(c) && !std::isdigit(static_cast<unsigned char>(name[i-1])))))label+=' ';
        label+=char(c);
    }
    return label;
}

void Studio::start(bool linked) {
    if(active())return;
    linked_=linked;starting_=true;ended_=Ended::none;missing_=0;
}
void Studio::stop(Ended why) {
    if(!active() && !starting_)return;
    definition_.reset();joints_.clear();hold_.reset();starting_=linked_=false;ended_=why;limb_.reset();world_.clear();solved_=false;
    undo_.clear();redo_.clear();remembered_key_=0;
    ++session_;++revision_;
}
void Studio::apply_link(const std::vector<Linked>& pose) {
    if(!active() || !linked_)return;
    for(const auto& p:pose) {
        if(p.joint>=joints_.size())continue;
        auto t=joints_[p.joint].captured;t.rotation=xm(p.rotation);if(p.position)t.position=xm(*p.position);
        set_local(p.joint,t);
    }
    changed();
}
void Studio::update(const std::shared_ptr<const avatar::SelfSkeleton>& skeleton) {
    if(!wants_skeleton())return;
    if(!skeleton || !skeleton->definition) {
        // The avatar left, or is not evaluated any more (logged out, still loading): give up after a few seconds.
        if(++missing_>240)stop(Ended::lost);
        return;
    }
    missing_=0;
    const auto& pose=skeleton->root;
    const Placement root{{pose.position[0],pose.position[1],pose.position[2]},unit({pose.rotation[0],pose.rotation[1],pose.rotation[2],pose.rotation[3]})};
    if(starting_) {
        if(skeleton->held || skeleton->locals.size()!=skeleton->definition->skeleton.joints.size())return;
        definition_=skeleton->definition;joints_.clear();joints_.reserve(skeleton->locals.size());
        for(auto local:skeleton->locals){local.rotation=xm(unit(quat(local.rotation)));joints_.push_back({local,local});}
        starting_=false;++session_;root_=root;undo_.clear();redo_.clear();remembered_key_=0;
        if(selected_>=joints_.size() || !listed(selected_))selected_=find("mPelvis");
        changed();return;
    }
    if(skeleton->definition!=definition_ || skeleton->locals.size()!=joints_.size()){stop(Ended::skeleton);return;}
    if(root.position!=root_.position || root.rotation!=root_.rotation){root_=root;solved_=false;}
}
bool Studio::listed(unsigned joint) const {
    if(!definition_ || joint>=definition_->skeleton.joints.size())return false;
    const auto& j=definition_->skeleton.joints[joint];return !j.volume && !j.synthetic && !j.name.empty();
}
unsigned Studio::find(std::string_view name) const {return definition_ ? definition_->skeleton.find(name) : avatar::no_joint;}
bool Studio::edited(unsigned joint) const {
    if(joint>=joints_.size())return false;
    const auto& j=joints_[joint];
    return std::abs(j.offset[0])+std::abs(j.offset[1])+std::abs(j.offset[2])>1e-5f ||
        std::abs(dot({j.captured.rotation.x,j.captured.rotation.y,j.captured.rotation.z},{j.held.rotation.x,j.held.rotation.y,j.held.rotation.z})+
                 j.captured.rotation.w*j.held.rotation.w)<.999999f;
}
bool Studio::set_degrees(unsigned joint,const Vec3& degrees) {
    if(joint>=joints_.size() || !finite(degrees))return false;
    auto& j=joints_[joint];
    j.held.rotation=xm(unit(build::multiply(quat(j.captured.rotation),build::from_euler(degrees*(pi/180)))));j.degrees=degrees;
    changed();return true;
}
bool Studio::set_offset(unsigned joint,const Vec3& offset) {
    if(joint>=joints_.size() || !finite(offset))return false;
    auto& j=joints_[joint];j.offset=offset;j.held.position=xm(vec(j.captured.position)+offset);
    changed();return true;
}
void Studio::reset_joint(unsigned joint) {
    if(joint>=joints_.size() || !edited(joint))return;
    remember();
    auto& j=joints_[joint];j.held=j.captured;j.degrees={};j.offset={};changed();
}
void Studio::reset_all() {
    if(joints_.empty())return;
    remember();
    for(auto& j:joints_){j.held=j.captured;j.degrees={};j.offset={};}
    changed();
}
std::vector<avatar::LocalTransform> Studio::snapshot() const {
    std::vector<avatar::LocalTransform> out;out.reserve(joints_.size());
    for(const auto& j:joints_)out.push_back(j.held);
    return out;
}
void Studio::restore(const std::vector<avatar::LocalTransform>& locals) {
    if(locals.size()!=joints_.size())return;
    for(std::size_t i=0;i<locals.size();++i)set_local(unsigned(i),locals[i]);
    changed();
}
namespace {
bool same(const std::vector<avatar::LocalTransform>& a,const std::vector<avatar::LocalTransform>& b) {
    static_assert(sizeof(avatar::LocalTransform)==10*sizeof(float));
    return a.size()==b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(a[0])));
}
}
void Studio::push_undo(Locals before) {
    constexpr std::size_t limit=200;
    if(undo_.size()>=limit)undo_.erase(undo_.begin());
    undo_.push_back(std::move(before));redo_.clear();
}
void Studio::remember(std::uint64_t key) {
    if(!active())return;
    const auto now=std::chrono::steady_clock::now();
    const bool same_edit=key && key==remembered_key_ && now-remembered_at_<std::chrono::seconds(1);
    remembered_key_=key;remembered_at_=now;
    if(!same_edit)push_undo(snapshot());
}
void Studio::remember(std::vector<avatar::LocalTransform> before) {
    if(!active() || before.size()!=joints_.size() || same(before,snapshot()))return;
    remembered_key_=0;push_undo(std::move(before));
}
bool Studio::undo() {
    if(!active() || undo_.empty())return false;
    redo_.push_back(snapshot());restore(undo_.back());undo_.pop_back();remembered_key_=0;
    return true;
}
bool Studio::redo() {
    if(!active() || redo_.empty())return false;
    undo_.push_back(snapshot());restore(redo_.back());redo_.pop_back();remembered_key_=0;
    return true;
}
void Studio::set_local(unsigned joint,const avatar::LocalTransform& local) {
    auto& j=joints_[joint];
    j.held.position=local.position;j.held.rotation=xm(unit(quat(local.rotation)));
    j.offset=vec(j.held.position)-vec(j.captured.position);
    j.degrees=degrees_of(build::multiply(build::conjugate(quat(j.captured.rotation)),quat(j.held.rotation)));
}
void Studio::select(unsigned joint,std::optional<unsigned> limb) {
    if(joint==selected_ && limb==limb_)return;
    selected_=joint;limb_=limb;++revision_;
}
void Studio::changed() {
    solved_=false;++revision_;
    if(!definition_){hold_.reset();return;}
    auto hold=std::make_shared<avatar::PoseHold>();hold->definition=definition_;hold->locals.reserve(joints_.size());
    for(const auto& j:joints_)hold->locals.push_back(j.held);
    hold_=std::move(hold);
}
void Studio::solve() const {
    if(solved_)return;
    world_.assign(joints_.size(),{});
    std::vector<Placement> local(joints_.size());
    for(unsigned i=0;i<joints_.size();++i) {
        const auto& held=joints_[i].held;const auto parent=definition_->skeleton.joints[i].parent;
        auto& out=local[i];
        if(parent==avatar::no_joint || parent>=i){out.position=vec(held.position);out.rotation=quat(held.rotation);}
        else {
            const auto& p=local[parent];const auto scale=vec(joints_[parent].held.scale);const auto offset=vec(held.position);
            out.position=p.position+build::rotate(p.rotation,{offset[0]*scale[0],offset[1]*scale[1],offset[2]*scale[2]});
            out.rotation=unit(build::multiply(p.rotation,quat(held.rotation)));
        }
        world_[i]={root_.position+build::rotate(root_.rotation,out.position),unit(build::multiply(root_.rotation,out.rotation))};
    }
    solved_=true;
}
Placement Studio::world(unsigned joint) const {
    if(joint>=joints_.size())return root_;
    solve();return world_[joint];
}
Quat Studio::parent_rotation(unsigned joint) const {
    const auto parent=definition_->skeleton.joints[joint].parent;
    return parent==avatar::no_joint || parent>=joints_.size() ? root_.rotation : world(parent).rotation;
}
bool Studio::set_world_position(unsigned joint,const Vec3& position) {
    if(joint>=joints_.size() || !finite(position))return false;
    const auto parent=definition_->skeleton.joints[joint].parent;
    Vec3 local;
    if(parent==avatar::no_joint || parent>=joints_.size())local=build::rotate(build::conjugate(root_.rotation),position-root_.position);
    else {
        const auto p=world(parent);const auto scale=vec(joints_[parent].held.scale);
        local=build::rotate(build::conjugate(p.rotation),position-p.position);
        for(unsigned i=0;i<3;++i){if(std::abs(scale[i])<1e-6f)return false;local[i]/=scale[i];}
    }
    if(!finite(local))return false;
    auto& j=joints_[joint];j.held.position=xm(local);j.offset=local-vec(j.captured.position);
    changed();return true;
}
bool Studio::set_world_rotation(unsigned joint,const Quat& rotation) {
    if(joint>=joints_.size())return false;
    auto t=joints_[joint].held;t.rotation=xm(unit(build::multiply(build::conjugate(parent_rotation(joint)),unit(rotation))));
    set_local(joint,t);changed();return true;
}
std::optional<unsigned> Studio::limb_end(unsigned limb) const {
    if(limb>=limb_count || !definition_)return std::nullopt;
    unsigned previous=avatar::no_joint;
    for(unsigned i=0;i<3;++i) {
        const auto joint=find(limb_joints[limb][i]);
        if(joint>=joints_.size() || (i>0 && definition_->skeleton.joints[joint].parent!=previous))return std::nullopt;
        previous=joint;
    }
    return previous;
}
bool Studio::reach_limits(unsigned limb,float& nearest,float& farthest) const {
    if(!limb_end(limb))return false;
    const auto a=world(find(limb_joints[limb][0])).position,b=world(find(limb_joints[limb][1])).position,c=world(find(limb_joints[limb][2])).position;
    const float upper=length(b-a),lower=length(c-b);
    if(!(upper>.001f) || !(lower>.001f))return false;
    // A little bend is kept at full stretch, and elbows and knees do not fold through themselves.
    const float most=(limb<2 ? 150.f : 160.f)*pi/180,least=5.f*pi/180;
    nearest=std::sqrt(upper*upper+lower*lower+2*upper*lower*std::cos(most));
    farthest=std::sqrt(upper*upper+lower*lower+2*upper*lower*std::cos(least));
    return std::isfinite(nearest) && std::isfinite(farthest);
}
bool Studio::reach(unsigned limb,const Vec3& target,const Quat& end_rotation) {
    float nearest=0,farthest=0;
    if(!finite(target) || !reach_limits(limb,nearest,farthest))return false;
    const unsigned ids[3]{find(limb_joints[limb][0]),find(limb_joints[limb][1]),find(limb_joints[limb][2])};
    const auto A=world(ids[0]),B=world(ids[1]),C=world(ids[2]);
    auto previous=C.position-A.position;if(normalize(previous)<1e-4f){previous=B.position-A.position;normalize(previous);}
    auto direction=target-A.position;const float distance=normalize(direction);
    if(distance<1e-4f)direction=previous;
    const float d=std::clamp(distance,nearest,farthest);
    // The bend's side: where the elbow or knee points now; near full stretch, the side the limb's own frame prefers.
    auto bend=B.position-A.position;bend=bend-previous*dot(bend,previous);
    if(length(bend)<length(B.position-A.position)*.01f)bend=build::rotate(A.rotation,{limb<2 ? -1.f : 1.f,0,0});
    auto pole=perpendicular(bend,previous);
    // Carried with the limb as it swings, so the elbow does not flip when the target crosses the pole.
    const auto aim=dot(previous,direction)<-.9999f ? axis_angle(pole,pi) : between(previous,direction);
    pole=perpendicular(build::rotate(aim,pole),direction);
    const float upper=length(B.position-A.position),lower=length(C.position-B.position);
    const float c=std::clamp((upper*upper+d*d-lower*lower)/(2*upper*d),-1.f,1.f),s=std::sqrt(std::max(0.f,1-c*c));
    const auto elbow=A.position+direction*(upper*c)+pole*(upper*s),hand=A.position+direction*d;
    const auto du=between(B.position-A.position,elbow-A.position);
    const auto upper_rotation=unit(build::multiply(du,A.rotation));
    const auto dl=between(build::rotate(du,C.position-B.position),hand-elbow);
    const auto lower_rotation=unit(build::multiply(dl,build::multiply(du,B.rotation)));
    const Quat rotations[3]{
        unit(build::multiply(build::conjugate(parent_rotation(ids[0])),upper_rotation)),
        unit(build::multiply(build::conjugate(upper_rotation),lower_rotation)),
        unit(build::multiply(build::conjugate(lower_rotation),unit(end_rotation)))};
    for(const auto& q:rotations)if(!std::isfinite(q[0]+q[1]+q[2]+q[3]))return false;
    for(unsigned i=0;i<3;++i){auto t=joints_[ids[i]].held;t.rotation=xm(rotations[i]);set_local(ids[i],t);}
    changed();return true;
}

bool Studio::save(const std::filesystem::path& path) const {
    if(!active())return false;
    std::string out="<?xml version=\"1.0\" ?>\n<llsd>\n<map>\n  <key>format</key><string>PrismPose</string>\n  <key>joints</key>\n  <map>\n";
    for(unsigned i=0;i<joints_.size();++i) {
        const auto& j=definition_->skeleton.joints[i];if(j.name.empty())continue;
        const auto& p=joints_[i].held.position;const auto& q=joints_[i].held.rotation;
        out+=std::format("    <key>{}</key>\n    <map>\n      <key>position</key><array><real>{}</real><real>{}</real><real>{}</real></array>\n"
                         "      <key>rotation</key><array><real>{}</real><real>{}</real><real>{}</real><real>{}</real></array>\n    </map>\n",
                         escape(j.name),p.x,p.y,p.z,q.x,q.y,q.z,q.w);
    }
    out+="  </map>\n  <key>version</key><integer>1</integer>\n</map>\n</llsd>\n";
    // Written beside the file and moved over it once whole, so a failed save keeps the old one.
    auto temporary=path;temporary+=L".saving";
    {
        std::ofstream file(temporary,std::ios::binary|std::ios::trunc);
        if(!file || !file.write(out.data(),std::streamsize(out.size())))return false;
    }
    std::error_code error;std::filesystem::rename(temporary,path,error);
    if(error){std::filesystem::remove(temporary,error);return false;}
    return true;
}
bool Studio::load(const std::filesystem::path& path) {
    if(!active())return false;
    std::error_code error;const auto size=std::filesystem::file_size(path,error);
    if(error || size==0 || size>4*1024*1024)return false;
    std::ifstream file(path,std::ios::binary);std::string text(size,'\0');
    if(!file.read(text.data(),std::streamsize(size)))return false;
    const auto document=LlsdReader(text).document();
    if(!document || document->kind!=Llsd::Kind::map)return false;
    if(const auto* format=document->find("format");format && format->text!="PrismPose")return false;
    const auto* joints=document->find("joints");
    if(!joints || joints->kind!=Llsd::Kind::map)return false;
    // Everything is read before anything changes: a bad file leaves the pose as it was.
    std::vector<std::pair<unsigned,avatar::LocalTransform>> loaded;
    for(const auto& [name,value]:joints->map) {
        const auto joint=find(name);if(joint>=joints_.size())continue;
        float p[3],q[4];
        if(value.kind!=Llsd::Kind::map || !numbers(value.find("position"),p,3) || !numbers(value.find("rotation"),q,4))return false;
        if(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]<1e-6f)return false;
        auto t=joints_[joint].held;t.position={p[0],p[1],p[2]};t.rotation=xm(unit({q[0],q[1],q[2],q[3]}));
        loaded.emplace_back(joint,t);
    }
    if(loaded.empty())return false;
    remember();
    for(const auto& [joint,t]:loaded)set_local(joint,t);
    ++session_;changed();return true;
}

std::vector<build::OverlayVertex> Gizmo::update(Studio& studio,const Frame& frame) {
    studio_=&studio;frame_=frame;
    if(!studio.active() || !frame.shown || (dragging() && studio.session()!=session_)) {
        if(dragging()){manipulator_.end();free_=false;}
        target_.reset();hover_={};hover_limb_.reset();return {};
    }
    std::vector<build::OverlayVertex> out;
    for(unsigned limb=0;limb<limb_count;++limb)if(const auto end=studio.limb_end(limb)) {
        const bool chosen=studio.selected_limb()==limb,hovered=hover_limb_==limb && !dragging();
        build::draw_point_marker(out,frame.view,studio.world(*end).position,chosen ? build::marker_green : build::marker_yellow,chosen || hovered,hovered ? 16.f : 13.f);
    }
    const auto joint=studio.selected();
    if(joint<studio.joints() && !free_) {
        const auto at=studio.world(joint);
        build::Target target;target.position=at.position;target.rotation=at.rotation;target.box_half={.05f,.05f,.05f};
        target_=target;
        manipulator_.draw(out,frame.view,target,settings(build::Tool::rotate),hover_);
        manipulator_.draw(out,frame.view,target,settings(build::Tool::move),hover_);
    } else target_.reset();
    return out;
}
build::Settings Gizmo::settings(build::Tool tool) const {
    build::Settings s;s.tool=tool;s.local=frame_.local;s.snap=false;return s;
}
build::Settings Gizmo::settings(build::Handle handle) const {
    const bool turn=handle.part==build::Part::ring || handle.part==build::Part::view_ring || handle.part==build::Part::trackball;
    return settings(turn ? build::Tool::rotate : build::Tool::move);
}
// Arrows, planes and the centre come before the rings they cross; the trackball only where nothing else is.
build::Handle Gizmo::hit(float x,float y) const {
    if(!target_)return {};
    if(const auto handle=manipulator_.hit(frame_.view,*target_,settings(build::Tool::move),x,y))return handle;
    return manipulator_.hit(frame_.view,*target_,settings(build::Tool::rotate),x,y);
}
bool Gizmo::press(float x,float y) {
    if(!studio_ || !studio_->active() || dragging() || !frame_.shown)return false;
    const auto& view=frame_.view;
    // A hand or foot mark first: it picks its limb for IK and drags the hand or foot across the view.
    std::optional<unsigned> picked;float best=12.f*view.dpi;
    for(unsigned limb=0;limb<limb_count;++limb)if(const auto end=studio_->limb_end(limb))
        if(const auto at=build::screen_point(view,studio_->world(*end).position)) {
            const float d=std::hypot((*at)[0]-x,(*at)[1]-y);if(d<best){best=d;picked=limb;}
        }
    before_=studio_->snapshot();session_=studio_->session();
    if(picked) {
        const auto end=*studio_->limb_end(*picked);
        studio_->select(end,picked);joint_=end;limb_=picked;
        const auto at=studio_->world(end);end_rotation_=at.rotation;
        plane_point_=at.position;plane_normal_=build::pointer_ray(view,float(view.width)*.5f,float(view.height)*.5f).direction;
        const auto ray=build::pointer_ray(view,x,y);const float d=dot(ray.direction,plane_normal_);
        if(std::abs(d)<1e-3f)return false;
        const auto hit=ray.origin+ray.direction*(dot(plane_point_-ray.origin,plane_normal_)/d);
        grab_=plane_point_-hit;free_=true;hover_limb_.reset();
        return true;
    }
    if(!target_)return false;
    const auto handle=hit(x,y);
    if(!handle || !manipulator_.begin(view,*target_,settings(handle),handle,x,y))return false;
    joint_=studio_->selected();limb_=studio_->selected_limb();end_rotation_=target_->rotation;hover_=handle;
    return true;
}
void Gizmo::move(float x,float y) {
    if(!studio_)return;
    const auto& view=frame_.view;
    if(free_) {
        const auto ray=build::pointer_ray(view,x,y);const float d=dot(ray.direction,plane_normal_);
        if(std::abs(d)<1e-3f || !limb_)return;
        const float t=dot(plane_point_-ray.origin,plane_normal_)/d;if(!(t>0))return;
        studio_->reach(*limb_,ray.origin+ray.direction*t+grab_,end_rotation_);
        return;
    }
    if(manipulator_.dragging()) {
        if(!manipulator_.update(view,x,y))return;
        const auto& t=manipulator_.transform();const auto& start=manipulator_.start();
        if(settings(manipulator_.active()).tool==build::Tool::rotate) {
            studio_->set_world_rotation(joint_,build::apply(t,start,{start.position,start.rotation}).rotation);
            return;
        }
        auto moved=t.translation;
        if(limb_) {
            // Along one arrow, the hand or foot stays on that line within the limb's reach rather than being pulled
            // sideways onto it.
            const auto handle=manipulator_.active();float nearest=0,farthest=0;
            if(handle.part==build::Part::axis && handle.axis<3 && studio_->reach_limits(*limb_,nearest,farthest)) {
                Vec3 axis{};axis[handle.axis]=1;if(frame_.local)axis=build::rotate(start.rotation,axis);
                const auto shoulder=studio_->world(studio_->find(limb_joints[*limb_][0])).position;
                const auto offset=start.position-shoulder;const float along=dot(offset,axis);
                const float across=std::max(0.f,dot(offset,offset)-along*along);
                const float outer=std::sqrt(std::max(0.f,farthest*farthest-across));
                float distance=std::clamp(dot(moved,axis),-along-outer,-along+outer);
                if(const float inner_sq=nearest*nearest-across;inner_sq>0) {
                    const float inner=std::sqrt(inner_sq),low=-along-inner,high=-along+inner;
                    if(distance>low && distance<high)distance=along<0 ? low : high;
                }
                moved=axis*distance;
            }
            studio_->reach(*limb_,start.position+moved,end_rotation_);
        } else studio_->set_world_position(joint_,start.position+moved);
        return;
    }
    hover_limb_.reset();hover_={};
    if(!studio_->active() || !frame_.shown)return;
    float best=12.f*view.dpi;
    for(unsigned limb=0;limb<limb_count;++limb)if(const auto end=studio_->limb_end(limb))
        if(const auto at=build::screen_point(view,studio_->world(*end).position)) {
            const float d=std::hypot((*at)[0]-x,(*at)[1]-y);if(d<best){best=d;hover_limb_=limb;}
        }
    if(!hover_limb_)hover_=hit(x,y);
}
void Gizmo::release() {
    if(dragging() && studio_ && studio_->session()==session_)studio_->remember(std::move(before_));
    manipulator_.end();free_=false;before_.clear();
}
void Gizmo::cancel() {
    if(!dragging())return;
    manipulator_.end();free_=false;
    if(studio_ && studio_->session()==session_)studio_->restore(before_);
}

}
