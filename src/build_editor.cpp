#include "build_editor.h"
#include "session.h"
#include "world_scene.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism::build {
namespace {
constexpr float max_object_height=4096;
// Vertex snap reaches this far from the pointer, in 96-dpi pixels; a surface drag starts once the pointer has moved this far.
constexpr float vertex_reach=16,drag_slop=3,max_snap=48;
// The target with its handles standing on `point` (a move only ever adds to its position).
Target standing_at(Target target,const Vec3& point) {
    Vec3 shift;for(unsigned i=0;i<3;++i)shift[i]=point[i]-target.position[i];
    const auto local=rotate(conjugate(target.rotation),shift);
    for(unsigned i=0;i<3;++i)target.box_center[i]-=local[i];
    target.position=point;
    return target;
}
// `point` on the HUD, brought inside the window far enough that handles standing on it show whole, clear of the top bar.
Vec3 on_screen(const View& view,const Vec3& point) {
    constexpr float reach=140,top_bar=48;
    const auto at=screen_point(view,point);if(!at)return point;
    const float width=float(std::max(1u,view.width)),height=float(std::max(1u,view.height)),dpi=view.dpi>0 ? view.dpi : 1.f;
    const auto inside=[](float v,float low,float high){return low<high ? std::clamp(v,low,high) : (low+high)*.5f;};
    const float x=inside((*at)[0],reach*dpi,width-reach*dpi),y=inside((*at)[1],(reach+top_bar)*dpi,height-reach*dpi);
    if(x==(*at)[0] && y==(*at)[1])return point;
    const auto from=pointer_ray(view,(*at)[0],(*at)[1]).origin,to=pointer_ray(view,x,y).origin;
    Vec3 out;for(unsigned i=0;i<3;++i)out[i]=point[i]+to[i]-from[i];
    return out;
}
float length(const Vec3& v) {return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);}
// One box around several objects' boxes, turned as the first is (the reference viewer's selection box). Its `scale` is
// the smallest side among them, then the largest twice: the manipulator keeps a corner stretch (the only kind several
// objects take) within prim limits by it, so every one stays within them.
Target around(const Target& first,std::span<const Target> more) {
    const auto inverse=conjugate(first.rotation);
    Vec3 low,high;
    for(unsigned i=0;i<3;++i){low[i]=first.box_center[i]-first.box_half[i];high[i]=first.box_center[i]+first.box_half[i];}
    float smallest=std::min({first.scale[0],first.scale[1],first.scale[2]}),largest=std::max({first.scale[0],first.scale[1],first.scale[2]});
    for(const auto& box:more) {
        for(unsigned corner=0;corner<8;++corner) {
            Vec3 local;for(unsigned i=0;i<3;++i)local[i]=box.box_center[i]+(corner>>i&1 ? 1.f : -1.f)*box.box_half[i];
            const auto turned=rotate(box.rotation,local);
            Vec3 offset;for(unsigned i=0;i<3;++i)offset[i]=box.position[i]+turned[i]-first.position[i];
            const auto in_first=rotate(inverse,offset);
            for(unsigned i=0;i<3;++i){low[i]=std::min(low[i],in_first[i]);high[i]=std::max(high[i],in_first[i]);}
        }
        smallest=std::min({smallest,box.scale[0],box.scale[1],box.scale[2]});largest=std::max({largest,box.scale[0],box.scale[1],box.scale[2]});
    }
    Target out=first;Vec3 middle;
    for(unsigned i=0;i<3;++i){middle[i]=(low[i]+high[i])*.5f;out.box_half[i]=std::max(.0005f,(high[i]-low[i])*.5f);}
    const auto shift=rotate(first.rotation,middle);
    for(unsigned i=0;i<3;++i)out.position[i]=first.position[i]+shift[i];
    out.box_center={};out.scale={smallest,largest,largest};
    return out;
}
// A box turned as `start` is (and centred on its own position), where the drag `t` from `start` has taken it.
Target dragged(const Transform& t,const Target& start,Target box) {
    const auto placed=apply(t,start,{box.position,box.rotation,{1,1,1}});
    box.position=placed.position;box.rotation=placed.rotation;
    for(unsigned i=0;i<3;++i)box.box_half[i]*=t.scale[i];
    return box;
}
}

Target Editor::standing() const {return vertex_key_ && pivot_ ? standing_at(*target_,*pivot_) : hud_at_ ? standing_at(*target_,*hud_at_) : *target_;}
Transform Editor::transform() const {
    auto t=manipulator_.transform();
    for(unsigned i=0;i<3;++i)t.pivot[i]-=hud_shift_[i];
    return t;
}
std::optional<Vec3> Editor::nearest_vertex(std::span<const SceneId> prims,float x,float y) {
    if(!scene_)return {};
    const float reach=vertex_reach*view_.dpi;
    float best=reach*reach,best_depth=1e30f;std::optional<Vec3> found;
    for(const auto id:prims) {
        scene_->prim_vertices(id,scratch_);
        for(const auto& v:scratch_) {
            const auto p=screen_point(view_,v);if(!p)continue;
            const float dx=(*p)[0]-x,dy=(*p)[1]-y,d=dx*dx+dy*dy;
            if(d<best || (d==best && (*p)[2]<best_depth)){best=d;best_depth=(*p)[2];found=v;}
        }
    }
    return found;
}
std::optional<Vec3> Editor::nearest_world_vertex(std::span<const SceneId> skip,float x,float y) {
    if(!scene_)return {};
    const auto ray=pointer_ray(view_,x,y);
    const auto nearby=scene_->prims_along(ray.origin,ray.direction,pixel_slope(view_)*vertex_reach,skip,64);
    return nearest_vertex(nearby,x,y);
}
bool Editor::snap_vertex(float x,float y) {
    snapped_.reset();
    if(!vertex_key_)return false;
    const auto target=nearest_world_vertex(moving_,x,y);
    if(!target)return false;
    Vec3 move;for(unsigned i=0;i<3;++i)move[i]=(*target)[i]-drag_pivot_[i];
    // Along the arrow, or within the plane, dragged: as near the other vertex as that allows.
    const auto handle=manipulator_.active();
    const auto axis=[&](unsigned i){Vec3 a{};a[i]=1;return settings_.local ? rotate(manipulator_.start().rotation,a) : a;};
    const auto along=[&](const Vec3& a){return move[0]*a[0]+move[1]*a[1]+move[2]*a[2];};
    if(handle.part==Part::axis) {const auto a=axis(handle.axis);const float s=along(a);for(unsigned i=0;i<3;++i)move[i]=a[i]*s;}
    else if(handle.part==Part::plane) {const auto n=axis(handle.axis);const float s=along(n);for(unsigned i=0;i<3;++i)move[i]-=n[i]*s;}
    if(length(move)>max_snap)return false;
    manipulator_.set_translation(move);
    Vec3 reached;for(unsigned i=0;i<3;++i)reached[i]=drag_pivot_[i]+move[i];
    float apart=0;for(unsigned i=0;i<3;++i)apart=std::max(apart,std::abs(reached[i]-(*target)[i]));
    if(apart<1e-3f)snapped_=*target;
    return true;
}
void Editor::surface_hit(const Vec3& point,const Vec3& normal) {
    if(dragging() && aiming_ && scene_) {
        aimed_=point;
        if(manipulator_.aim(point))scene_->preview_edit(transform());
        return;
    }
    if(!dragging() || mode_!=Mode::surface || !scene_)return;
    // The side set down is the one facing the surface along its normal's strongest axis (Z on ties), centred on the others.
    unsigned axis=2;
    if(std::abs(normal[0])>std::abs(normal[axis]))axis=0;
    if(std::abs(normal[1])>std::abs(normal[axis]))axis=1;
    contact_={};contact_[axis]=normal[axis]<0 ? high_[axis] : low_[axis];
    Vec3 move;for(unsigned i=0;i<3;++i)move[i]=point[i]-(drag_pivot_[i]+contact_[i]);
    if(length(move)>max_snap)return;
    manipulator_.set_translation(move);snapped_=point;
    scene_->preview_edit(manipulator_.transform());
}

void Editor::select(session::Session* session,const std::optional<session::CommerceObject>& wanted) {
    if(!session){selected_.reset();return;}
    if(wanted==selected_)return;
    // The simulator sends permissions for, and stops the physics of, what the viewer selects.
    if(selected_)session->edit_object({session::ObjectEdit::Kind::deselect,*selected_});
    if(wanted && !session->edit_object({session::ObjectEdit::Kind::select,*wanted})) {selected_.reset();return;}
    selected_=wanted;
}

std::vector<OverlayVertex> Editor::update(const Frame& frame) {
    scene_=frame.scene;session_=frame.session;view_=frame.view;
    for(const auto& edit:outgoing_)
        if((!frame.session || !frame.session->edit_object(edit)) && scene_)scene_->cancel_edit();
    outgoing_.clear();
    std::optional<world::WorldScene::EditTarget> found;
    if(scene_ && frame.selecting && frame.selected.root)found=scene_->edit_target(frame.selected,frame.edit_parts ? frame.part : 0);
    // A drag keeps the tool it began with (a modifier key may have chosen it).
    if(dragging() && (!found || found->key!=key_ || found->part!=part_ || !frame.tool))cancel();
    // Worn attachments are this agent's to edit; other avatars' and HUDs are not.
    const auto editable=[&](const world::WorldScene::EditTarget& t){return t.attachment ? t.self_attachment : t.root.region==frame.agent_region;};
    std::optional<session::CommerceObject> wanted;
    if(found && editable(*found))wanted=found->root;
    select(frame.session,wanted);
    selection_={};target_.reset();allowed_=false;hud_=false;
    if(!found){hover_={};return {};}
    key_=found->key;root_=found->placement;region_origin_=found->region_origin;root_object_=found->root;
    parent_=found->parent;part_=found->part;linked_=!found->part;
    // A HUD object's handles work in HUD space, through the HUD's own view.
    hud_=found->hud;view_=hud_ ? frame.hud_view : frame.view;
    // A rigged attachment has no place of its own to move: its mesh follows the skeleton.
    selection_.state=found->attachment && (!found->self_attachment || found->rigged) ? Selection::State::attachment :
                     !found->attachment && found->root.region!=frame.agent_region ? Selection::State::other_region :
                     permission(found->flags,dragging() ? settings_.tool : frame.tool.value_or(Tool::move));
    selection_.parts=found->parts;selection_.child=found->child;selection_.worn=found->self_attachment;selection_.hud=found->hud;
    parts_.clear();for(const auto& member:found->members)if(member.scene)parts_.push_back(member.scene);
    std::sort(parts_.begin(),parts_.end());
    // Surface and vertex snap are for world objects: an attachment's place is on its avatar.
    snappable_=!found->attachment && !found->hud;
    if(editable(*found) && !found->rigged && frame.session) {
        selection_.can_move=permission(found->flags,Tool::move)==Selection::State::editable;
        selection_.can_stretch=permission(found->flags,Tool::stretch)==Selection::State::editable;
    }
    // Shift+click: the handles take the other objects selected along, as long as the tool may act on every one (the
    // reference viewer's rule: move rights to move or rotate, modify as well to stretch). Attachments never go with
    // others. A drag keeps those it began with.
    if(!dragging()) {
        others_.clear();moving_=parts_;
        if(frame.tool)for(const auto& [key,prim]:frame.others) {
            const auto other=scene_->edit_target(key,frame.edit_parts ? prim : 0);
            if(!other || (other->key==found->key && other->part==found->part))continue;
            const auto state=other->attachment || found->attachment ? Selection::State::attachment :
                             other->root.region!=frame.agent_region ? Selection::State::other_region : permission(other->flags,*frame.tool);
            if(state!=Selection::State::editable) {
                if(selection_.state==Selection::State::editable){selection_.state=state;selection_.several=true;}
                continue;
            }
            others_.push_back({other->key,other->part,other->root,other->placement,other->parent,other->region_origin,other->target});
            for(const auto& member:other->members)if(member.scene)moving_.push_back(member.scene);
        }
        std::sort(moving_.begin(),moving_.end());moving_.erase(std::unique(moving_.begin(),moving_.end()),moving_.end());
    }
    // Shown as the simulator holds it: region coordinates in the world, the offset from the point for a worn root
    // (a child shows where it is in the region, as the reference viewer does).
    const auto shown=parent_ && !found->child ? local_placement(*parent_,root_) : root_;
    for(unsigned i=0;i<3;++i)selection_.position[i]=shown.position[i]-(parent_ && !found->child ? 0.f : region_origin_[i]);
    selection_.size=root_.scale;
    const auto angles=euler(shown.rotation);
    for(unsigned i=0;i<3;++i)selection_.rotation[i]=angles[i]*180/std::numbers::pi_v<float>;
    if(!dragging() && frame.tool) {
        // Several objects, like a linkset, only stretch evenly from the corners.
        settings_=frame.settings;settings_.tool=*frame.tool;settings_.grid_origin=region_origin_;settings_.faces=found->parts==1 && others_.empty();
        // The region's grid means nothing on the HUD.
        if(hud_)settings_.snap=false;
    }
    // While dragging, the parts already show the drag, so the box found from them is where it is now. With others the
    // handles stand on one box around them all (its centre is what rotation turns about), which follows the drag itself.
    if(dragging() && !drag_others_.empty())target_=dragged(manipulator_.transform(),manipulator_.start(),drag_box_);
    else if(!dragging() && !others_.empty()) {
        std::vector<Target> boxes;boxes.reserve(others_.size());
        for(const auto& other:others_)boxes.push_back(other.target);
        target_=around(found->target,boxes);
    } else target_=found->target;
    allowed_=selection_.state==Selection::State::editable && frame.session && (frame.tool || dragging());
    if(!allowed_){if(dragging())cancel();hover_={};pivot_.reset();return {};}
    const bool moving=dragging() ? settings_.tool==Tool::move : frame.tool==Tool::move;
    vertex_key_=frame.vertex_key && snappable_ && moving;
    // V held: the handles stand on the selection's vertex under the pointer.
    if(!dragging())pivot_=vertex_key_ ? nearest_vertex(moving_,pointer_[0],pointer_[1]) : std::nullopt;
    if(!dragging())hud_at_=hud_ && settings_.tool!=Tool::stretch ? std::optional(on_screen(view_,target_->position)) : std::nullopt;
    // Ctrl+Shift in a drag of the free rotation sphere: it points at what is under the pointer, followed every frame (the
    // keys and the camera change without the pointer moving). Letting go keeps that turn and goes on from it.
    const bool aim=dragging() && frame.aim_key && !hud_ && manipulator_.active().part==Part::trackball;
    if(aiming_ && !aim){aimed_.reset();surface_wanted_.reset();if(dragging())manipulator_.end_aim(view_,pointer_[0],pointer_[1]);}
    aiming_=aim;
    if(aiming_ && pointer_[0]>=0 && pointer_[1]>=0 && pointer_[0]<float(view_.width) && pointer_[1]<float(view_.height))
        surface_wanted_=std::array{int(pointer_[0]),int(pointer_[1])};
    std::vector<OverlayVertex> out;
    auto handles=*target_;
    if(mode_==Mode::vertex) {
        Vec3 at;const auto& t=manipulator_.transform().translation;for(unsigned i=0;i<3;++i)at[i]=drag_pivot_[i]+t[i];
        handles=standing_at(handles,at);
    } else if(!dragging())handles=standing();
    else if(hud_at_) {
        // They go with a move, and stay put for a turn.
        Vec3 at;const auto& t=manipulator_.transform().translation;for(unsigned i=0;i<3;++i)at[i]=manipulator_.start().position[i]+t[i];
        handles=standing_at(handles,at);
    }
    manipulator_.draw(out,view_,handles,settings_,hover_);
    if(mode_==Mode::vertex || (!dragging() && pivot_))draw_point_marker(out,view_,handles.position,marker_yellow,false);
    if(mode_==Mode::surface) {
        Vec3 contact;for(unsigned i=0;i<3;++i)contact[i]=target_->position[i]+contact_[i];
        draw_point_marker(out,view_,contact,marker_yellow,false);
    }
    if(aimed_) {
        draw_dotted_line(out,view_,manipulator_.start().position,*aimed_,marker_yellow);
        draw_point_marker(out,view_,*aimed_,marker_yellow,false);
    }
    if(snapped_ && (mode_==Mode::surface || (mode_==Mode::vertex && vertex_key_)))draw_point_marker(out,view_,*snapped_,marker_green,false,16);
    return out;
}

bool Editor::press(float x,float y,bool copy) {
    if(!allowed_ || !target_ || !scene_ || dragging())return false;
    pointer_={x,y};
    // V held over a vertex: the handles stand on it; a press anywhere but on an arrow or plane drags the vertex freely.
    const bool vertex=vertex_key_ && pivot_;
    const auto start=standing();
    auto handle=manipulator_.hit(view_,start,settings_,x,y);
    if(vertex && (!handle || handle.part==Part::center))handle={Part::center};
    if(!handle || !manipulator_.begin(view_,start,settings_,handle,x,y))return false;
    mode_=vertex ? Mode::vertex : handle.part==Part::center && snappable_ && settings_.tool==Tool::move ? Mode::surface : Mode::plain;
    hud_shift_={};if(hud_at_)for(unsigned i=0;i<3;++i)hud_shift_[i]=start.position[i]-target_->position[i];
    drag_pivot_=start.position;snapped_.reset();press_at_={x,y};slop_=false;contact_={};
    if(mode_==Mode::surface) {
        // The selection's reach from its centre along each world axis, from every corner of its prims (and the others').
        low_={1e9f,1e9f,1e9f};high_={-1e9f,-1e9f,-1e9f};
        for(const auto id:moving_) {
            scene_->prim_vertices(id,scratch_);
            for(const auto& v:scratch_)for(unsigned i=0;i<3;++i) {
                low_[i]=std::min(low_[i],v[i]-drag_pivot_[i]);high_[i]=std::max(high_[i],v[i]-drag_pivot_[i]);
            }
        }
        if(low_[0]>high_[0])mode_=Mode::plain;
        else contact_={0,0,low_[2]};
    }
    drag_others_=others_;drag_box_=*target_;
    other_keys_.clear();for(const auto& other:drag_others_)other_keys_.push_back({other.key,other.part});
    scene_->begin_edit(key_,start,part_,other_keys_);
    drag_root_=root_;drag_parent_=parent_;hover_=handle;
    copy_wanted_=copy && settings_.tool==Tool::move;copy_ready_=false;
    return true;
}

void Editor::move(float x,float y) {
    pointer_={x,y};
    if(dragging()) {
        const bool outside=std::max(std::abs(x-press_at_[0]),std::abs(y-press_at_[1]))>=drag_slop*view_.dpi;
        // Shift+drag: the copy is made where the selection stands, as soon as the pointer has really moved.
        if(copy_wanted_ && outside){copy_wanted_=false;copy_ready_=true;}
        if(mode_==Mode::surface) {
            // Nothing until the pointer has really moved, so a click on the centre does not drop the object where it is.
            if(!slop_ && !outside)return;
            slop_=true;surface_wanted_=std::array{int(x),int(y)};
            return;
        }
        if(aiming_)return; // update() asks for the point under the pointer
        bool changed=manipulator_.update(view_,x,y);
        if(mode_==Mode::vertex)changed|=snap_vertex(x,y);
        if(changed && scene_)scene_->preview_edit(transform());
        return;
    }
    if(!allowed_ || !target_){hover_={};return;}
    if(vertex_key_)pivot_=nearest_vertex(moving_,x,y);
    hover_=manipulator_.hit(view_,standing(),settings_,x,y);
}

void Editor::release() {
    if(!dragging())return;
    const auto transform=this->transform();const auto handle=manipulator_.active();
    const auto start=manipulator_.start();
    manipulator_.end();mode_=Mode::plain;snapped_.reset();surface_wanted_.reset();copy_wanted_=false;aiming_=false;aimed_.reset();
    const auto others=std::exchange(drag_others_,{});
    if(!scene_)return;
    if(transform.translation==Vec3{} && transform.rotation==Quat{0,0,0,1} && transform.scale==Vec3{1,1,1}) {scene_->cancel_edit();return;}
    // The root, as the drag began, is where the scene's edit started from.
    auto placed=apply(transform,start,drag_root_);
    if(!drag_parent_)placed.position[2]=std::min(placed.position[2],region_origin_[2]+max_object_height);
    session::ObjectEdit edit;edit.object=root_object_;
    // The whole linkset moves with its root; one prim alone (Edit linked parts) moves without the rest.
    const auto kind=std::uint8_t(session::update_position|(settings_.tool==Tool::rotate ? session::update_rotation : 0)|
                                 (settings_.tool==Tool::stretch ? session::update_scale|(handle.part==Part::corner ? session::update_uniform : 0) : 0));
    edit.type=(linked_ ? session::update_linked : 0)|kind;
    // A child is placed relative to its root, a worn root relative to its attachment point, anything else in the region.
    const auto sent=drag_parent_ ? local_placement(*drag_parent_,placed) : placed;
    for(unsigned i=0;i<3;++i)edit.position[i]=sent.position[i]-(drag_parent_ ? 0.f : region_origin_[i]);
    edit.rotation=sent.rotation;edit.scale=placed.scale;
    if(!session::valid(edit)){scene_->cancel_edit();return;}
    outgoing_.push_back(edit);stretched_=settings_.tool==Tool::stretch;
    // The others selected go with it (moved, turned about the same centre or stretched from the same corner), each
    // placed as its own selection would be.
    for(const auto& other:others) {
        auto moved=apply(transform,start,other.placement);
        if(!other.parent)moved.position[2]=std::min(moved.position[2],other.region_origin[2]+max_object_height);
        session::ObjectEdit with;with.object=other.root;with.type=(other.part ? 0 : session::update_linked)|kind;
        const auto at=other.parent ? local_placement(*other.parent,moved) : moved;
        for(unsigned i=0;i<3;++i)with.position[i]=at.position[i]-(other.parent ? 0.f : other.region_origin[i]);
        with.rotation=at.rotation;with.scale=moved.scale;
        if(session::valid(with))outgoing_.push_back(with);
    }
    scene_->hold_edit(placed);
}

void Editor::cancel() {
    if(!dragging())return;
    manipulator_.end();mode_=Mode::plain;snapped_.reset();surface_wanted_.reset();copy_wanted_=false;aiming_=false;aimed_.reset();drag_others_.clear();
    if(scene_)scene_->cancel_edit();
}

}
