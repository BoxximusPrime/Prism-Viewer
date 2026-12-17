#include "hud_controller.h"
#include <algorithm>
#include <cmath>

namespace prism {
void HudController::bind(Picker pick,Sender send) {release();pick_=std::move(pick);send_=std::move(send);}
bool HudController::press(int x,int y,double now) {
    release();if(!pick_ || !send_ || !std::isfinite(now))return false;
    auto target=pick_({},x,y);if(!target || !target->id || target->touch.surface.face<0)return false;
    target->touch.phase=session::Touch::Phase::begin;
    if(!send_(target->touch))return false;
    held_=std::move(target);x_=x;y_=y;sent_=now;return true;
}
void HudController::tick(double now) {
    if(!held_)return;
    if(!std::isfinite(now) || now<sent_) {release();return;}
    if(now-sent_<.1)return;
    auto target=sample_held(x_,y_);
    if(!target) {release();return;}
    target->touch.phase=session::Touch::Phase::update;target->touch.grab_offset=held_->touch.grab_offset;
    target->touch.elapsed_ms=std::uint32_t(std::clamp((now-sent_)*1000.,1.,10000.));
    if(!send_(target->touch)) {release();return;}
    held_=std::move(target);sent_=now;
}
std::optional<HudController::Target> HudController::sample_held(int x,int y) const {
    if(!held_ || !pick_)return {};
    auto target=pick_(held_->id,x,y);
    if(!target || target->id!=held_->id || target->touch.object!=held_->touch.object ||
       target->touch.local_id!=held_->touch.local_id)return {};
    return target;
}
void HudController::release(int x,int y) {
    if(auto target=sample_held(x,y)) held_->touch.surface=target->touch.surface;
    release();
}
void HudController::release() {
    auto held=std::move(held_);held_.reset();
    if(held && send_) {held->touch.phase=session::Touch::Phase::end;(void)send_(held->touch);}
}
}
