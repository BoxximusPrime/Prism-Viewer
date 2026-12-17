#include "avatar_previews.h"
#include <algorithm>
#include <cmath>

namespace prism::avatar {
namespace {
// The built-in stand (ANIM_AGENT_STAND). Not the reference viewer's appearance stance (ANIM_AGENT_CUSTOMIZE,
// "turn_180"), which turns the body round to face a camera behind the avatar: pictures look at its front.
constexpr session::Uuid stand_animation{0x24,0x08,0xfe,0x9e,0xdf,0x1d,0x1d,0x7d,0xf4,0xff,0x13,0x84,0xfa,0x7b,0x35,0x0f};
world::Vec3 rotate(const DirectX::XMFLOAT4& q,world::Vec3 v) {
    using namespace DirectX;
    XMFLOAT3 out;XMStoreFloat3(&out,XMVector3Rotate(XMVectorSet(v[0],v[1],v[2],0),XMLoadFloat4(&q)));return {out.x,out.y,out.z};
}
// Region coordinates (z up) to the renderer's (y up), as the scene places instances.
DirectX::XMFLOAT3 renderer_point(world::Vec3 p) {return {p[0],p[2],-p[1]};}
}
void AvatarPreviews::set_self(const session::Uuid& id) {
    std::lock_guard lock(mutex_);
    if(self_==id)return;
    self_=id;copies_.clear();self_source_.reset();self_edited_.reset();++revision_;
}
void AvatarPreviews::set_self_parameters(std::optional<std::vector<std::uint8_t>> values) {
    std::lock_guard lock(mutex_);
    if(self_parameters_==values)return;
    self_parameters_=std::move(values);++self_revision_;++revision_;
}
void AvatarPreviews::request(std::uint64_t key,PictureRequest request) {
    std::lock_guard lock(mutex_);
    const auto found=std::find_if(waiting_.begin(),waiting_.end(),[&](const Waiting& w){return w.key==key;});
    if(found!=waiting_.end()) found->request=std::move(request);
    else waiting_.push_back({key,std::move(request)});
}
void AvatarPreviews::cancel(std::uint64_t key) {
    std::lock_guard lock(mutex_);
    std::erase_if(waiting_,[&](const Waiting& w){return w.key==key;});
    if(std::erase_if(copies_,[&](const Copy& c){return c.key==key;}))++revision_;
}
void AvatarPreviews::cancel_all() {
    std::lock_guard lock(mutex_);
    waiting_.clear();
    if(!copies_.empty()) {copies_.clear();++revision_;}
}
std::vector<Picture> AvatarPreviews::take() {
    std::lock_guard lock(mutex_);
    return std::exchange(finished_,{});
}
std::vector<std::uint8_t> AvatarPreviews::received_parameters() const {
    std::lock_guard lock(mutex_);
    return received_ ? received_->parameters : std::vector<std::uint8_t>{};
}
bool AvatarPreviews::busy() const {
    std::lock_guard lock(mutex_);
    return !waiting_.empty() || !copies_.empty();
}
std::shared_ptr<const AvatarInput> AvatarPreviews::edited_self(const std::shared_ptr<const AvatarInput>& self) {
    if(self_edited_ && self_source_==self && self_edited_revision_==self_revision_)return self_edited_;
    if(!self->appearance)return self;
    if(!self_appearance_ || self_source_appearance_!=self->appearance || self_appearance_->parameters!=*self_parameters_) {
        auto appearance=std::make_shared<Appearance>(*self->appearance);appearance->parameters=*self_parameters_;
        self_appearance_=std::move(appearance);self_source_appearance_=self->appearance;
    }
    auto edited=std::make_shared<AvatarInput>(*self);edited->appearance=self_appearance_;
    self_source_=self;self_edited_=std::move(edited);self_edited_revision_=self_revision_;
    return self_edited_;
}
std::shared_ptr<const AvatarInput> AvatarPreviews::copy_input(Copy& copy,const std::shared_ptr<const AvatarInput>& self) {
    if(copy.input && copy.source==self)return copy.input;
    if(!copy.appearance || copy.source_appearance!=self->appearance) {
        auto appearance=std::make_shared<Appearance>(*self->appearance);
        if(!copy.request.parameters.empty())appearance->parameters=copy.request.parameters;
        else if(self_parameters_)appearance->parameters=*self_parameters_;
        copy.appearance=std::move(appearance);copy.source_appearance=self->appearance;
    }
    auto made=std::make_shared<AvatarInput>(*self);
    made->id=copy.id;made->lifetime=1;made->root=copy.root;made->pose=copy.pose;made->unplaced.clear();
    made->motion={};made->appearance=copy.appearance;made->animations=stance_;
    made->look.reset();made->look_target.reset();made->look_time_us=0;made->look_target_avatar=false;
    made->control=false;made->wearer={};made->wearer_attachment=0;
    made->preview=true;made->preview_joint=copy.request.view.joint;made->preview_of=self->id;
    copy.source=self;copy.input=made;
    return made;
}
std::shared_ptr<const AvatarFrame> AvatarPreviews::frame(std::shared_ptr<const AvatarFrame> input) {
    std::lock_guard lock(mutex_);
    if(!input || input->failed)return input;
    const auto found=self_==session::Uuid{} ? input->avatars.end() :
        std::find_if(input->avatars.begin(),input->avatars.end(),[&](const auto& a){return a && a->id==self_;});
    const std::shared_ptr<const AvatarInput> self=found==input->avatars.end() ? nullptr : *found;
    const bool loaded=self && self->root && self->pose && self->appearance && !self->appearance->parameters.empty();
    if(loaded)received_=self->appearance;
    // Start copies for waiting pictures while there is room, standing upright where the player is.
    if(loaded)while(copies_.size()<copy_limit && !waiting_.empty()) {
        if(!stance_) {auto stance=std::make_shared<Animations>();stance->playing.push_back({stand_animation,1});stance_=std::move(stance);}
        Copy copy;copy.key=waiting_.front().key;copy.request=std::move(waiting_.front().request);waiting_.pop_front();
        ++next_copy_;
        copy.id={0x50,0x52,0x49,0x53,0x4d,0x2d,0x50,0x49,0x43,0x54,0x55,0x52,std::uint8_t(next_copy_>>24),std::uint8_t(next_copy_>>16),std::uint8_t(next_copy_>>8),std::uint8_t(next_copy_)};
        auto root=std::make_shared<world::Object>(*self->root);root->description.parent_id=0;root->parent_lifetime=0;
        copy.root=std::move(root);
        // Keep only the heading: a seated player's copy stands.
        const auto& q=self->pose->rotation;
        const auto forward=rotate({q[0],q[1],q[2],q[3]},{1,0,0});
        const float yaw=std::atan2(forward[1],forward[0]);
        copy.pose.position=self->pose->position;copy.pose.rotation={0,0,std::sin(yaw*.5f),std::cos(yaw*.5f)};
        copy.created=Clock::now();
        copies_.push_back(std::move(copy));++revision_;
    }
    if(input==source_ && built_revision_==revision_)return built_;
    source_=input;built_revision_=revision_;
    if(!loaded || (!self_parameters_ && copies_.empty())) {built_=input;return input;}
    auto result=std::make_shared<AvatarFrame>(*input);
    if(self_parameters_)for(auto& avatar:result->avatars)if(avatar && avatar->id==self_)avatar=edited_self(avatar);
    for(auto& copy:copies_)result->avatars.push_back(copy_input(copy,self));
    std::sort(result->avatars.begin(),result->avatars.end(),[](const auto& a,const auto& b){return a->id<b->id;});
    built_=result;
    return result;
}
AvatarChanges AvatarPreviews::changes(AvatarChanges input) {
    input.frame=frame(std::move(input.frame));
    return input;
}
std::vector<AvatarPictureCapture> AvatarPreviews::captures(const AvatarRenderFrame& rendered) {
    std::lock_guard lock(mutex_);
    std::vector<AvatarPictureCapture> result;
    const auto now=Clock::now();
    for(auto it=copies_.begin();it!=copies_.end();) {
        auto& copy=*it;
        const double age=std::chrono::duration<double>(now-copy.created).count();
        const auto preview=std::find_if(rendered.previews.begin(),rendered.previews.end(),[&](const AvatarPreview& p){return p.id==copy.id;});
        // A copy that never evaluates (its assets failing) gives up; one waiting on slow assets is pictured as it stands.
        if(!copy.capture && (preview==rendered.previews.end() || (!preview->ready && age<8))) {
            if(age>20) {finished_.push_back({copy.key,nullptr});it=copies_.erase(it);++revision_;}
            else ++it;
            continue;
        }
        if(copy.capture) {
            // The renderer gives up on its own after ten seconds; this only clears a copy it never answered.
            if(age>40) {finished_.push_back({copy.key,nullptr});it=copies_.erase(it);++revision_;}
            else ++it;
            continue;
        }
        const auto& view=copy.request.view;
        const world::Vec3 joint{preview->joint.x,preview->joint.y,preview->joint.z};
        const auto raised=rotate(preview->rotation,{0,0,view.elevation});
        const world::Vec3 target{joint[0]+raised[0],joint[1]+raised[1],joint[2]+raised[2]};
        const float angle=view.angle*3.14159265f/180.f;
        const auto offset=rotate(preview->rotation,{view.distance*std::cos(angle),view.distance*std::sin(angle),0});
        AvatarPictureCapture capture;capture.id=++next_capture_;capture.group=preview->group;
        capture.target=renderer_point(target);capture.eye=renderer_point({target[0]+offset[0],target[1]+offset[1],target[2]+offset[2]});
        capture.fov=view.fov;capture.orthographic=view.orthographic;capture.width=view.width;capture.height=view.height;capture.background=view.background;
        copy.capture=capture.id;result.push_back(capture);
        ++it;
    }
    return result;
}
void AvatarPreviews::complete(std::vector<AvatarPictureResult> results) {
    if(results.empty())return;
    std::lock_guard lock(mutex_);
    for(auto& item:results) {
        const auto found=std::find_if(copies_.begin(),copies_.end(),[&](const Copy& c){return c.capture==item.id;});
        if(found==copies_.end())continue;
        finished_.push_back({found->key,std::move(item.image)});
        copies_.erase(found);++revision_;
    }
}
}
