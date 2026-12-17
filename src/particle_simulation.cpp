#include "particle_simulation.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

namespace prism::particles {
using namespace DirectX;
using world::ParticleSystem;
namespace {
// Second Life's (x east, y north, z up) in scene axes (y up). A proper rotation, so a Second Life rotation
// q turns into (q.x, q.z, -q.y, q.w) and turning a vector commutes with it.
XMVECTOR scene_vector(const std::array<float,3>& v) {return XMVectorSet(v[0],v[2],-v[1],0);}
XMVECTOR load(const XMFLOAT3& v) {return XMLoadFloat3(&v);}
XMFLOAT3 store(FXMVECTOR v) {XMFLOAT3 result;XMStoreFloat3(&result,v);return result;}
float distance(const XMFLOAT3& a,const XMFLOAT3& b) {return XMVectorGetX(XMVector3Length(load(a)-load(b)));}
// LLDrawable's MAX_PART_COUNT: never more particles than this, whatever the setting.
constexpr std::size_t hard_limit=8192;
std::uint32_t pack(const std::array<float,4>& c) {
    std::uint32_t result=0;
    for(unsigned i=0;i<4;++i)result|=std::uint32_t(std::lround(std::clamp(std::isfinite(c[i]) ? c[i] : 0.f,0.f,1.f)*255.f))<<(8*i);
    return result;
}
}

Simulation::Simulation(std::uint32_t seed) : random_(seed) {}

void Simulation::clear() {
    sources_.clear();particles_.clear();burst_rate_=1;adaptive_rate_=.0625f;emitting_=0;
}

void Simulation::update(float seconds,const world::ParticleSources& sources,std::span<const world::ParticleSourcePlacement> placements,
                        const XMFLOAT3& eye,float pixels_per_metre) {
    if(sources.epoch!=epoch_) {clear();epoch_=sources.epoch;}
    // As LLViewerPartSim::updateSimulation: no step longer than a tenth of a second.
    const float dt=std::isfinite(seconds) ? std::clamp(seconds,0.f,.1f) : 0.f;
    if(!std::isfinite(pixels_per_metre) || pixels_per_metre<=0)pixels_per_metre=1;
    ++frame_;
    // The snapshot's sources. An update to a prim whose source has died starts a new one, as the reference
    // viewer's unpackParticleSource replaces a dead source; a live one takes the new values and keeps its clocks.
    std::set<std::pair<world::ObjectId,std::uint64_t>> present;
    for(const auto& item:sources.items) {
        const auto key=std::pair{item.object,item.lifetime};present.insert(key);
        auto& slot=sources_[key];
        if(!slot || (slot->dead && slot->update!=item.update)) {
            slot=std::make_shared<Source>();slot->system=item.system;slot->update=item.update;
        } else if(!slot->dead && slot->update!=item.update) {
            slot->system=item.system;slot->update=item.update;
        }
    }
    // A prim that is gone takes its source with it (LLViewerObject::markDead); its particles stay where they are.
    for(auto it=sources_.begin();it!=sources_.end();) {
        if(!present.contains(it->first)) {it->second->dead=true;it=sources_.erase(it);}
        else {it->second->placed=false;++it;}
    }
    for(const auto& placement:placements) {
        if(!placement.source)continue;
        const auto found=sources_.find({placement.source->object,placement.source->lifetime});
        if(found==sources_.end())continue;
        auto& s=*found->second;
        s.position=placement.position;s.rotation=placement.rotation;
        // Without a target the source aims at itself (LLViewerPartSourceScript::update).
        s.target=placement.target.value_or(placement.position);
        s.placed=s.ever_placed=true;
    }
    // Sources burst in turn from a random one, in a random direction, so that none always takes the particles
    // first when the count is near its limit.
    std::vector<std::shared_ptr<Source>> order;order.reserve(sources_.size());
    for(const auto& [key,source]:sources_)if(!source->dead && source->placed)order.push_back(source);
    emitting_=order.size();
    if(!order.empty()) {
        const auto count=order.size();
        const auto start=std::min(count-1,std::size_t(random(float(count))));
        const bool backward=random()>.5f;
        for(std::size_t n=0;n<count;++n) {
            const auto i=backward ? (start+count-n)%count : (start+n)%count;
            emit(*order[i],dt,eye,pixels_per_metre,order[i]);
        }
    }
    simulate(dt);
    // LLViewerPartSim::updatePartBurstRate, every 16 frames: bursts are thinned to keep the count under the limit.
    const float limit=float(std::max(1u,settings_.max_particles));
    if(!(frame_ & 0xf)) {
        const auto count=particles_.size();
        if(count>=std::max<std::size_t>(hard_limit,settings_.max_particles))burst_rate_=0;
        else if(count>0) {
            if(burst_rate_>1e-7f) {
                const float wanted=float(count)/burst_rate_;
                const float rate=std::clamp(.9f*limit/wanted,0.f,1.f);
                const float threshold=std::min(.1f*std::max(rate,burst_rate_),.1f);
                burst_rate_=std::clamp(burst_rate_+.5f*std::clamp(rate-burst_rate_,-threshold,threshold),0.f,1.f);
            } else burst_rate_+=1e-7f;
        } else burst_rate_=std::min(1.f,burst_rate_+.00125f);
    }
    // The reference rate: how fast a viewer must approach a distant source to see its particles at all.
    if(float(particles_.size())>limit*.875f)adaptive_rate_=std::min(2.f,adaptive_rate_*1.0625f);
    else if(float(particles_.size())<limit*.5f)adaptive_rate_=std::max(.03125f,adaptive_rate_/1.0625f);
}

// LLViewerPartSourceScript::update.
void Simulation::emit(Source& s,float dt,const XMFLOAT3& eye,float pixels_per_metre,const std::shared_ptr<Source>& self) {
    const float previous=s.last_update;
    s.last_update+=dt;
    float due=s.last_update-s.last_burst;
    auto& p=s.system;
    if(p.max_age>0 && p.start_age+s.last_update+due>p.max_age) {s.dead=true;return;}
    bool first=previous<=0;
    due=std::min(std::max(1.f,10*p.burst_rate),due);
    const float travel_rate=std::min(adaptive_rate_,1.f);
    while(due>p.burst_rate || first) {
        first=false;
        // The pattern turns by the angular velocity (in region axes), or stands still without one.
        const auto omega=scene_vector(p.angular_velocity);const float speed=XMVectorGetX(XMVector3Length(omega));
        if(speed!=0)XMStoreFloat4(&s.spin,XMQuaternionMultiply(XMLoadFloat4(&s.spin),XMQuaternionRotationAxis(omega/speed,dt*speed)));
        else s.spin={0,0,0,1};
        if(particles_.size()>settings_.max_particles) {s.last_burst=s.last_update;break;}
        // Particles less than a pixel across at a quarter metre are not worth making; farther ones are thinned
        // by how far they are, against how long they live.
        const auto& ss=p.start_scale;const auto& es=p.end_scale;
        const float short_side=std::max(std::max(std::min(ss[0],ss[1]),std::min(es[0],es[1])),std::min((ss[0]+es[0])/2,(ss[1]+es[1])/2));
        const float max_distance=short_side*pixels_per_metre;
        if(max_distance<.25f) {s.last_burst=s.last_update;break;}
        const float away=distance(s.position,eye)-max_distance;
        const float life=std::max(p.part_max_age,1e-3f);
        float limited=0;
        if(away>0) {
            if(away*travel_rate>p.part_max_age-.2f) {s.last_burst=s.last_update;break;}
            limited=away*travel_rate/life;
        }
        for(unsigned i=0;i<p.burst_count;++i) {
            if(random()<std::max(1.f-burst_rate_,limited))continue;
            if(particles_.size()>=std::max<std::size_t>(hard_limit,settings_.max_particles))break;
            Particle part;
            part.source=self;part.id=next_id_++;if(!part.id)part.id=next_id_++;
            part.flags=p.part_flags;part.max_age=p.part_max_age;
            part.start_color=p.start_color;part.end_color=p.end_color;part.color=p.start_color;
            part.start_scale=p.start_scale;part.end_scale=p.end_scale;part.scale=p.start_scale;
            part.start_glow=p.start_glow;part.end_glow=p.end_glow;part.glow=p.start_glow;
            XMStoreFloat3(&part.acceleration,scene_vector(p.acceleration));
            const auto rotation=XMLoadFloat4(&s.rotation);
            if(part.flags & ParticleSystem::ribbon) {
                // Joined to the particle made before it; the strip lies across the source's up axis.
                part.parent=s.last_ribbon;s.last_ribbon=part.id;
                XMStoreFloat3(&part.axis,XMVector3Rotate(XMVectorSet(0,1,0,0),rotation));
            }
            auto position=load(s.position),velocity=XMVectorZero();
            if(p.pattern & ParticleSystem::drop) {
            } else if(p.pattern & ParticleSystem::explode) {
                XMVECTOR direction;float length;
                do {
                    direction=XMVectorSet(random(2)-1,random(2)-1,random(2)-1,0);
                    length=XMVectorGetX(XMVector3LengthSq(direction));
                } while(length>1 || length<.01f);
                direction=XMVector3Normalize(direction);
                position+=p.burst_radius*direction;
                velocity=direction*(p.burst_speed_min+random(p.burst_speed_max-p.burst_speed_min));
            } else if(p.pattern & (ParticleSystem::angle | ParticleSystem::angle_cone)) {
                // In the prim's own axes: straight up, tipped about x by an angle between the inner and outer
                // ones, to either side; a cone also turns it about z. Old scripts' angles are measured from the
                // outer angle (without PSYS_SRC_PATTERN's new-angle flag).
                float angle=p.inner_angle+random(p.outer_angle-p.inner_angle);
                if(random()<.5f)angle=-angle;
                auto direction=XMVector3Rotate(XMVectorSet(0,0,1,0),XMQuaternionRotationAxis(XMVectorSet(1,0,0,0),angle));
                if(p.pattern & ParticleSystem::angle_cone)
                    direction=XMVector3Rotate(direction,XMQuaternionRotationAxis(XMVectorSet(0,0,1,0),random(4*XM_PI)));
                if(!(p.flags & ParticleSystem::use_new_angle))
                    direction=XMVector3Rotate(direction,XMQuaternionRotationAxis(XMVectorSet(1,0,0,0),p.outer_angle));
                direction=XMVectorSet(XMVectorGetX(direction),XMVectorGetZ(direction),-XMVectorGetY(direction),0);
                direction=XMVector3Rotate(XMVector3Rotate(direction,rotation),XMLoadFloat4(&s.spin));
                position+=p.burst_radius*direction;
                velocity=direction*(p.burst_speed_min+random(p.burst_speed_max-p.burst_speed_min));
            }
            // SVC-193: particles that follow their source, or run straight to the target, start at it.
            if(part.flags & (ParticleSystem::follow_source | ParticleSystem::target_linear))p.burst_radius=0;
            part.position=store(position);part.velocity=store(velocity);
            particles_.push_back(std::move(part));
        }
        s.last_burst=s.last_update;
        due-=p.burst_rate;
    }
}

// LLViewerPartGroup::updateParticles.
void Simulation::simulate(float dt) {
    for(std::size_t i=0;i<particles_.size();) {
        auto& part=particles_[i];const auto& s=*part.source;
        const float now=part.age+dt,fraction=part.max_age>0 ? now/part.max_age : 1.f;
        auto velocity=load(part.velocity)+load(part.acceleration)*dt;
        // There is no wind here yet: a particle that drifts with it slows toward still air.
        if(part.flags & ParticleSystem::wind)velocity*=1-.1f*dt;
        if(part.flags & ParticleSystem::target_position) {
            const float remaining=part.max_age-part.age;
            if(remaining>0) {
                const float step=std::clamp(dt/remaining,0.f,.1f)*5;
                velocity=velocity*(1-step)+step*(load(s.target)-load(part.position))/remaining;
            }
        }
        auto position=load(part.position);
        if(part.flags & ParticleSystem::target_linear) {
            const auto across=load(s.target)-load(s.position);
            position=load(s.position)+fraction*across;velocity=across;
        } else {
            position+=dt*velocity;
            part.offset=store(load(part.offset)+dt*velocity);
        }
        // Bounce off the plane of the source's height.
        if(part.flags & ParticleSystem::bounce) {
            const float below=XMVectorGetY(position)-s.position.y;
            if(below<0) {position=XMVectorSetY(position,XMVectorGetY(position)-2*below);velocity=XMVectorSetY(velocity,XMVectorGetY(velocity)*-.75f);}
        }
        if(part.flags & ParticleSystem::follow_source)position=load(s.position)+load(part.offset);
        part.position=store(position);part.velocity=store(velocity);
        if(part.flags & ParticleSystem::interp_color)
            for(unsigned c=0;c<4;++c)part.color[c]=part.start_color[c]*(1-fraction)+part.end_color[c]*fraction;
        if(part.flags & ParticleSystem::interp_scale)
            for(unsigned c=0;c<2;++c)part.scale[c]=part.start_scale[c]*(1-fraction)+part.end_scale[c]*fraction;
        part.glow=std::lerp(part.start_glow,part.end_glow,fraction);
        part.age=now;
        if(part.age>part.max_age) {
            if(i+1<particles_.size())part=std::move(particles_.back());
            particles_.pop_back();
        } else ++i;
    }
}

void Simulation::textures(std::vector<session::Uuid>& out) const {
    out.clear();
    std::set<const Source*> seen;
    const auto add=[&](const Source* s){if(seen.insert(s).second)out.push_back(s->system.texture);};
    for(const auto& [key,source]:sources_)add(source.get());
    for(const auto& part:particles_)add(part.source.get());
    std::sort(out.begin(),out.end());out.erase(std::unique(out.begin(),out.end()),out.end());
}

// LLVOPartGroup::getGeometry, with Prism's sort: sources far to near, each one's particles far to near.
void Simulation::build(const XMFLOAT3& eye,const std::function<std::uint64_t(const session::Uuid&)>& texture,ParticleFrame& out) const {
    out.clear();
    if(particles_.empty())return;
    struct Entry {float source_distance,distance;const Source* source;std::uint32_t index;};
    std::vector<Entry> order;order.reserve(particles_.size());
    std::unordered_map<std::uint32_t,std::uint32_t> newer; // ribbon particle id -> the particle made after it
    for(std::uint32_t i=0;i<particles_.size();++i) {
        const auto& part=particles_[i];
        if(!(part.scale[0]>0) && !(part.scale[1]>0))continue;
        order.push_back({distance(part.source->position,eye),distance(part.position,eye),part.source.get(),i});
        if((part.flags & ParticleSystem::ribbon) && part.parent)newer[part.parent]=i;
    }
    std::sort(order.begin(),order.end(),[](const Entry& a,const Entry& b) {
        if(a.source!=b.source)return a.source_distance!=b.source_distance ? a.source_distance>b.source_distance : a.source<b.source;
        return a.distance>b.distance;
    });
    std::unordered_map<const Source*,std::uint64_t> handles;
    const auto eye_vector=load(eye);
    for(const auto& entry:order) {
        const auto& part=particles_[entry.index];const auto& s=*entry.source;
        auto found=handles.find(&s);
        if(found==handles.end())found=handles.emplace(&s,texture ? texture(s.system.texture) : no_texture).first;
        if(found->second==no_texture) {++out.waiting;continue;}
        if(out.runs.empty() || out.runs.back().texture!=found->second || out.runs.back().blend_source!=s.system.blend_source ||
           out.runs.back().blend_dest!=s.system.blend_dest)
            out.runs.push_back({std::uint32_t(out.vertices.size()),0,found->second,s.system.blend_source,s.system.blend_dest});
        const auto position=load(part.position);
        XMVECTOR corners[4];
        // The colour and glow at the quad's first two corners: a ribbon's far end takes its neighbour's, so that
        // a strip fades along its length instead of in steps.
        auto far_color=pack(part.color);float far_glow=part.glow;
        if(part.flags & ParticleSystem::ribbon) {
            // A strip from this particle to the one made after it, or to the source for the newest.
            XMVECTOR next,next_axis;float next_scale;
            if(const auto link=newer.find(part.id);link!=newer.end()) {
                const auto& other=particles_[link->second];
                next=load(other.position);next_axis=load(other.axis);next_scale=other.scale[0];
                far_color=pack(other.color);far_glow=other.glow;
            } else if(s.ever_placed) {
                next=load(s.position);next_axis=XMVector3Rotate(XMVectorSet(0,1,0,0),XMLoadFloat4(&s.rotation));next_scale=part.start_scale[0];
                far_color=pack(part.start_color);far_glow=part.start_glow;
            } else {next=position;next_axis=load(part.axis);next_scale=part.scale[0];}
            const auto axis=load(part.axis)*(.5f*part.scale[0]);next_axis*=.5f*next_scale;
            corners[0]=next+next_axis;corners[1]=next-next_axis;corners[2]=position+axis;corners[3]=position-axis;
        } else {
            const auto at=position-eye_vector;
            auto right=XMVector3Cross(at,XMVectorSet(0,1,0,0));
            right=XMVectorGetX(XMVector3LengthSq(right))>1e-12f ? XMVector3Normalize(right) : XMVectorSet(1,0,0,0);
            auto up=XMVector3Normalize(XMVector3Cross(right,at));
            if(part.flags & ParticleSystem::follow_velocity) {
                // Stood along the direction of travel as seen on screen.
                const auto velocity=load(part.velocity);
                if(XMVectorGetX(XMVector3LengthSq(velocity))>1e-12f) {
                    const auto direction=XMVector3Normalize(velocity);
                    float x=XMVectorGetX(XMVector3Dot(direction,right)),y=XMVectorGetX(XMVector3Dot(direction,up));
                    const float length=std::sqrt(x*x+y*y);
                    if(length>1e-6f) {
                        x/=length;y/=length;
                        const auto turned_up=XMVector3Normalize(right*x+up*y),turned_right=XMVector3Normalize(right*y-up*x);
                        up=turned_up;right=turned_right;
                    }
                }
            }
            right*=.5f*part.scale[0];up*=.5f*part.scale[1];
            corners[0]=position+up-right;corners[1]=position-up-right;corners[2]=position+up+right;corners[3]=position-up+right;
        }
        // Two triangles: top left, bottom left, top right; top right, bottom left, bottom right.
        static const XMFLOAT2 uv[4]{{0,0},{0,1},{1,0},{1,1}};
        static constexpr unsigned triangles[6]{0,1,2,2,1,3};
        const auto color=pack(part.color);const std::uint32_t flags=(part.flags & ParticleSystem::emissive) ? particle_emissive : 0;
        for(const auto corner:triangles)
            out.vertices.push_back({store(corners[corner]-eye_vector),uv[corner],corner<2 ? far_color : color,
                std::clamp(corner<2 ? far_glow : part.glow,0.f,1.f),flags});
        out.runs.back().count+=6;
    }
}

}
