#include "land_tool.h"
#include "session.h"
#include <algorithm>
#include <cmath>

namespace prism::build {
namespace {
using Clock=std::chrono::steady_clock;
constexpr auto brush_step=std::chrono::milliseconds(33);
constexpr float region_size=256;
float ground_height(const world::Terrain& ground,float x,float y) {
    return ground.height_at(std::clamp(x,0.f,region_size-1),std::clamp(y,0.f,region_size-1)).value_or(0.f);
}
session::LandArea squares(const Vec3& a,const Vec3& b) {
    const auto low=[](float p,float q){return std::clamp(std::floor(std::min(p,q)/4)*4,0.f,region_size-4);};
    const auto high=[](float p,float q){return std::clamp(std::floor(std::max(p,q)/4)*4,0.f,region_size-4)+4;};
    return {low(a[0],b[0]),low(a[1],b[1]),high(a[0],b[0]),high(a[1],b[1])};
}
}
std::optional<Vec3> LandTool::ground_at(float x,float y) const {
    if(!frame_.ground || x<0 || y<0 || x>=float(frame_.view.width) || y>=float(frame_.view.height))return std::nullopt;
    const auto ray=pointer_ray(frame_.view,x,y);
    const Vec3 from{ray.origin[0]-frame_.offset[0],ray.origin[1]-frame_.offset[1],ray.origin[2]-frame_.offset[2]};
    const auto at=[&](float t){return Vec3{from[0]+ray.direction[0]*t,from[1]+ray.direction[1]*t,from[2]+ray.direction[2]*t};};
    const auto above=[&](const Vec3& p)->std::optional<float> {
        const auto z=p[0]<region_size && p[1]<region_size ? frame_.ground->height_at(p[0],p[1]) : std::nullopt;
        return z ? std::optional(p[2]-*z) : std::nullopt;
    };
    // Half a metre along the ground at a time, so no ridge between two heights is stepped over, then halved to the spot.
    const float flat=std::hypot(ray.direction[0],ray.direction[1]),step=std::min(2.f,.5f/std::max(flat,.01f));
    std::optional<float> before;
    for(float t=0;t<=1024;t+=step) {
        const auto now=above(at(t));
        if(now && *now<=0 && before) {
            float near_t=t-step,far_t=t;
            for(int i=0;i<12;++i){const float mid=(near_t+far_t)*.5f;if(above(at(mid)).value_or(0.f)>0)near_t=mid;else far_t=mid;}
            return at(far_t);
        }
        before=now && *now>0 ? now : std::nullopt;
    }
    return std::nullopt;
}
bool LandTool::press(float x,float y,bool again) {
    if(!active())return false;
    x_=x;y_=y;
    if(dragging_ || ended_)return true;
    const auto point=ground_at(x,y);
    if(!point)return true;
    if(frame_.settings->mode==LandMode::select) {
        wanted_.reset();send_wanted_=false;
        if(again){parcel_=point;return true;}
        deselect_=true;start_=end_=point;
    } else {
        // Flatten levels towards the height where the stroke began.
        height_=ground_height(*frame_.ground,std::floor((*point)[0]+.5f),std::floor((*point)[1]+.5f));
        stroke_=point;sent_=Clock::now();
    }
    dragging_=true;return true;
}
void LandTool::release() {
    if(!dragging_)return;
    dragging_=false;
    if(start_ && end_){wanted_=squares(*start_,*end_);send_wanted_=true;asked_=Clock::now();}
    else ended_=true;
    start_.reset();end_.reset();
}
void LandTool::cancel() {
    if(!start_)release(); // a stroke already changed the ground: it only stops
    dragging_=false;start_.reset();end_.reset();
}
std::optional<session::LandArea> LandTool::area() const {
    if(start_ && end_)return squares(*start_,*end_);
    return wanted_;
}
void LandTool::brush(session::Session& session,const Vec3& at,float seconds) const {
    session::ParcelAction action;action.kind=session::ParcelAction::Kind::modify_land;action.stroke=true;action.local_id=-1;
    action.change=std::uint8_t(frame_.settings->mode);action.seconds=seconds*frame_.settings->strength;
    action.height=height_;action.brush=frame_.settings->size;
    action.area_m={at[0],at[1],at[0],at[1]};
    session.parcel_action(std::move(action));
}
void LandTool::update(const Frame& frame,session::Session* session,std::vector<OverlayVertex>& out) {
    if(!frame.settings || !frame.ground) {
        frame_=frame;frame_.settings.reset();
        dragging_=ended_=undo_=deselect_=send_wanted_=false;stroke_.reset();parcel_.reset();start_.reset();end_.reset();wanted_.reset();
        return;
    }
    // A stroke is finished with the brush it was made with.
    if((dragging_ || ended_) && frame_.settings && frame_.settings->mode!=frame.settings->mode)dragging_=ended_=false,start_.reset(),end_.reset();
    frame_=frame;
    if(std::exchange(undo_,false) && session){session::ParcelAction action;action.kind=session::ParcelAction::Kind::undo_land;session->parcel_action(std::move(action));}
    if(std::exchange(deselect_,false) && session)session->deselect_parcel();
    if(const auto point=std::exchange(parcel_,std::nullopt);point && session)session->select_parcel(*point);
    if(std::exchange(send_wanted_,false) && (!session || !session->select_land(*wanted_)))wanted_.reset();
    if(wanted_ && ((session && session->selected_parcel()) || Clock::now()-asked_>std::chrono::seconds(3)))wanted_.reset();
    const auto point=ground_at(x_,y_);
    if(frame.settings->mode==LandMode::select){if(start_ && point)end_=point;return;}
    if(!point && !dragging_ && !ended_)return;
    const Vec3 spot=point ? Vec3{std::floor((*point)[0]+.5f),std::floor((*point)[1]+.5f),0} : Vec3{};
    if(dragging_ || ended_) {
        // The simulator changes the ground by the seconds told, so they are the time since the last message whatever the frame
        // rate: about 30 messages a second, where the previous viewer sent one a frame.
        const auto now=Clock::now();
        if(ended_ || now-sent_>=brush_step) {
            if(point && session)brush(*session,spot,std::clamp(std::chrono::duration<float>(now-sent_).count(),1.f/60,.25f));
            sent_=now;ended_=false;
        }
    }
    if(!point)return;
    // An arrow at each height the brush reaches, up or down as it will go, longer towards the middle and with the strength.
    const int reach=std::max(1,int(frame.settings->size));
    const auto mode=frame.settings->mode;
    std::vector<std::array<Vec3,2>> lines;lines.reserve(std::size_t((2*reach+1)*(2*reach+1)*5));
    for(int dy=-reach;dy<=reach;++dy) for(int dx=-reach;dx<=reach;++dx) {
        const float x=spot[0]+float(dx),y=spot[1]+float(dy);
        if(x<0 || y<0 || x>=region_size || y>=region_size)continue;
        const auto z=frame.ground->height_at(x,y);if(!z)continue;
        const Vec3 foot{x+frame.offset[0],y+frame.offset[1],*z+frame.offset[2]};
        const float tall=.2f+(.2f+frame.settings->strength/100)*(std::sqrt(2.f)-std::hypot(float(dx),float(dy))/float(reach)),tick=.1f;
        const auto by=[&](float right,float up){return Vec3{foot[0]+right,foot[1],foot[2]+up};};
        lines.push_back({foot,by(0,tall)});
        const auto head=[&](float tip,float back){lines.push_back({by(0,tip),by(tick,back)});lines.push_back({by(0,tip),by(-tick,back)});};
        const auto bar=[&](float up){lines.push_back({by(-tick,up),by(tick,up)});};
        if(mode==LandMode::raise || mode==LandMode::roughen)head(tall,tall-tick);
        if(mode==LandMode::lower || mode==LandMode::roughen)head(0,tick);
        if(mode==LandMode::revert || mode==LandMode::smooth)bar(tall);
        if(mode==LandMode::flatten || mode==LandMode::smooth)bar(0);
    }
    draw_lines(out,frame.view,lines,1.5f,0xffffffffu);
}
bool change_selected_land(session::Session& session,const session::ParcelSelection& selection,const LandSettings& settings,const world::Terrain& ground) {
    if(settings.mode==LandMode::select || !(selection.area.east>selection.area.west))return false;
    session::ParcelAction action;action.kind=session::ParcelAction::Kind::modify_land;
    action.local_id=selection.whole.value_or(false) && selection.parcel ? selection.parcel->local_id : -1;
    action.area_m=selection.area;action.brush=settings.size;action.change=std::uint8_t(settings.mode);
    action.height=ground_height(ground,std::floor((selection.area.west+selection.area.east)*.5f),std::floor((selection.area.south+selection.area.north)*.5f));
    // How long one press counts for, as the previous viewer sets it: smoothing needs far longer to show, reverting is always whole.
    switch(settings.mode) {
    case LandMode::smooth: action.seconds=settings.strength*5;break;
    case LandMode::roughen: action.seconds=settings.strength*.5f;break;
    case LandMode::revert: action.seconds=.5f;break;
    default: action.seconds=settings.strength*.25f;break;
    }
    return session.parcel_action(std::move(action));
}
}
