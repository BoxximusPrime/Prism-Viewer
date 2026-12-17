#include <atomic>
#include "avatar_pose.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <stdexcept>

namespace prism::avatar {
namespace {
using namespace DirectX;
using Clock=std::chrono::steady_clock;
void require(bool value,const char* text) {if(!value) throw std::runtime_error(text);}
double elapsed(Clock::time_point start) {return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
XMFLOAT3 center(const SkinBounds& bounds) {
    return {(bounds.minimum.x+bounds.maximum.x)*.5f,(bounds.minimum.y+bounds.maximum.y)*.5f,(bounds.minimum.z+bounds.maximum.z)*.5f};
}
std::vector<SkinBounds> morph_bounds(const MeshData& mesh,std::span<const mesh::Influence> weights,unsigned joints,unsigned first,unsigned count) {
    const auto vertices=std::span(mesh.vertices).subspan(first,count);
    if(!mesh.morphs)return make_influence_bounds(vertices,weights.subspan(first,count),joints);
    std::vector<Vertex> expanded(vertices.begin(),vertices.end());
    std::vector<mesh::Influence> influences(weights.begin()+first,weights.begin()+first+count);
    for(unsigned i=first;i<first+count;++i) {
        const auto& range=mesh.morphs->ranges[i];
        auto hand_lo=XMVectorZero(),hand_hi=XMVectorZero(),face_lo=XMVectorZero(),face_hi=XMVectorZero();
        for(unsigned j=0;j<range.count;++j) {
            const auto& d=mesh.morphs->deltas[range.first+j];const auto delta=XMLoadFloat3(&d.position);
            if(d.weight<hand_weight_count) {hand_lo=XMVectorMin(hand_lo,delta*float(morph_weight_sum_limit));hand_hi=XMVectorMax(hand_hi,delta*float(morph_weight_sum_limit));}
            else {face_lo+=XMVectorMin(delta,XMVectorZero());face_hi+=XMVectorMax(delta,XMVectorZero());}
        }
        for(const auto extent:{hand_lo+face_lo,hand_hi+face_hi}) {
            auto vertex=mesh.vertices[i];XMStoreFloat3(&vertex.position,XMLoadFloat3(&vertex.position)+extent);
            expanded.push_back(vertex);influences.push_back(weights[i]);
        }
    }
    return make_influence_bounds(expanded,influences,joints);
}
// Joint-space counterpart of morph_bounds for one vertex range. A morph's reach is a box in
// mesh space; a bind matrix may rotate it, so all eight of its corners are carried over.
void add_joint_boxes(const MeshData& mesh,std::span<const mesh::Influence> weights,std::span<const std::array<float,16>> left,
                     unsigned first,unsigned count,JointBoxBuilder& builder) {
    for(unsigned i=first;i<first+count;++i) {
        const auto& p=mesh.vertices[i].position;
        float low[3]{},high[3]{};bool morphed=false;
        if(mesh.morphs) {
            const auto& range=mesh.morphs->ranges[i];
            float hand_low[3]{},hand_high[3]{};
            for(unsigned j=0;j<range.count;++j) {
                const auto& d=mesh.morphs->deltas[range.first+j];const float delta[3]{d.position.x,d.position.y,d.position.z};
                for(unsigned k=0;k<3;++k) {
                    if(d.weight<hand_weight_count) {
                        const float reach=delta[k]*float(morph_weight_sum_limit);
                        hand_low[k]=std::min(hand_low[k],reach);hand_high[k]=std::max(hand_high[k],reach);
                    } else {low[k]+=std::min(delta[k],0.f);high[k]+=std::max(delta[k],0.f);}
                }
            }
            for(unsigned k=0;k<3;++k) {low[k]+=hand_low[k];high[k]+=hand_high[k];}
            morphed=range.count!=0;
        }
        for(unsigned k=0;k<4;++k)if(weights[i].weights[k]>0) {
            const auto slot=weights[i].joints[k];
            if(slot>=left.size()) {builder.add(slot,nullptr,0,0,0);continue;}
            const auto* bind=left[slot].data();
            builder.add(slot,bind,p.x,p.y,p.z);
            if(morphed)for(unsigned corner=0;corner<8;++corner)
                builder.add(slot,bind,p.x+(corner&1 ? high[0] : low[0]),p.y+(corner&2 ? high[1] : low[1]),p.z+(corner&4 ? high[2] : low[2]));
        }
    }
}
bool joint_boxes_ready(const SkinGeometry& geometry) {
    const auto& boxes=geometry.joint_boxes;
    return boxes.ready() && (boxes.sections() ? boxes.sections()==geometry.section_bounds.size() : geometry.section_bounds.size()==1);
}
}
SkinGeometry prepare_skin_geometry(std::shared_ptr<const MeshData> mesh,std::shared_ptr<const std::vector<mesh::Influence>> weights,unsigned joints,
                                   const ResolvedSkin* binding) {
    require(mesh && weights && !mesh->vertices.empty() && !mesh->indices.empty(),"Missing avatar geometry");
    require(mesh->vertices.size()*sizeof(prism::Vertex)+mesh->indices.size()*sizeof(std::uint32_t)+weights->size()*sizeof(mesh::Influence)+
            (mesh->morphs ? mesh->morphs->bytes() : 0)<=max_mesh_geometry_bytes,
            "Avatar geometry exceeds admission limit");
    require(mesh->sections.size()<=256,"Avatar section count exceeds admission limit");
    SkinGeometry result; result.mesh=std::move(mesh); result.influences=std::move(weights);
    const auto vertices=std::span(result.mesh->vertices); const auto influences=std::span(*result.influences);
    require(vertices.size()==influences.size() && (!result.mesh->morphs || valid_morph_data(*result.mesh->morphs,vertices.size())),"Invalid morph geometry");
    result.bounds=morph_bounds(*result.mesh,influences,joints,0,unsigned(vertices.size()));
    for(auto index:result.mesh->indices) require(index<vertices.size(),"Avatar index outside geometry");
    if(result.mesh->sections.empty()) result.section_bounds.push_back(result.bounds);
    for(const auto& section:result.mesh->sections) {
        require(section.first_vertex<=vertices.size() && section.vertex_count<=vertices.size()-section.first_vertex &&
                section.first_index<=result.mesh->indices.size() && section.index_count<=result.mesh->indices.size()-section.first_index,
                "Avatar section outside geometry");
        for(unsigned i=0;i<section.index_count;++i) {
            const auto index=result.mesh->indices[section.first_index+i];
            require(index>=section.first_vertex && index-section.first_vertex<section.vertex_count,"Avatar section index outside vertex domain");
        }
        result.section_bounds.push_back(morph_bounds(*result.mesh,influences,joints,section.first_vertex,section.vertex_count));
    }
    if(binding && binding->bind.size()==joints) {
        // inverse Prism basis * bind, exactly as prepare_pose_rig publishes it for the GPU:
        // the basis only permutes and negates rows, so no rounding separates the two.
        std::vector<std::array<float,16>> left(joints);
        for(unsigned j=0;j<joints;++j) {
            const auto& b=binding->bind[j];
            left[j]={b._11,b._12,b._13,b._14, b._31,b._32,b._33,b._34, -b._21,-b._22,-b._23,-b._24, b._41,b._42,b._43,b._44};
        }
        JointBoxBuilder builder(joints);bool finite=true;
        for(const auto& section:result.mesh->sections) {
            add_joint_boxes(*result.mesh,influences,left,section.first_vertex,section.vertex_count,builder);
            finite&=builder.finish(result.joint_boxes);
        }
        // The whole-mesh group is only consulted when no section contributes, so store it only then.
        if(result.joint_boxes.boxes.empty())add_joint_boxes(*result.mesh,influences,left,0,unsigned(vertices.size()),builder);
        finite&=builder.finish(result.joint_boxes);
        // Without usable extents this mesh keeps the CPU palette path.
        if(!finite)result.joint_boxes={};
    }
    return result;
}
PoseRig prepare_pose_rig(std::shared_ptr<const AvatarDefinition> definition,const AvatarShape& shape,
                         std::vector<PoseBinding> bindings,std::vector<PoseGeometry> geometry,const PoseRig* previous) {
    require(definition && definition->skeleton.joints.size()==shape.joints.size(),"Invalid avatar shape binding");
    require(bindings.size()<=1024 && geometry.size()<=1024,"Avatar component limit exceeded");
    PoseRig result; result.definition=std::move(definition); result.locals=shape.joints;
    result.bindings=std::move(bindings); result.geometry=std::move(geometry);
    const auto basis=XMMatrixSet(1,0,0,0,0,0,-1,0,0,1,0,0,0,0,0,1);
    std::vector<SkinOverrideInput> overrides;
    std::unordered_map<const ResolvedSkin*,std::shared_ptr<const SkinBinding>> retained;
    if(previous)for(unsigned i=0;i<previous->bindings.size();++i)
        retained.emplace(&previous->bindings[i].resolved(),previous->palette_bindings[i]);
    for(const auto& binding:result.bindings)for(const auto point:binding.resolved().attachments)
        if(point!=no_joint && std::find(result.attachment_joints.begin(),result.attachment_joints.end(),point)==result.attachment_joints.end()) {
            require(point<result.definition->attachments.size(),"Avatar binding attachment point outside definition");
            result.attachment_joints.push_back(point);
        }
    const auto rigid_base=unsigned(result.locals.size()+result.attachment_joints.size());
    for(const auto& binding:result.bindings) {
        require(bool(binding.skin)!=bool(binding.system),"Ambiguous avatar binding");
        const auto& skin=binding.resolved();
        require(!skin.joints.empty() && skin.joints.size()<=mesh::max_skin_joints && skin.joints.size()==skin.bind.size() &&
                (skin.attachments.empty() || skin.attachments.size()==skin.joints.size()),"Invalid avatar palette binding");
        for(auto joint:skin.joints) require(joint<result.locals.size(),"Avatar binding joint outside skeleton");
        auto prepared=std::make_shared<SkinBinding>();
        for(unsigned i=0;i<skin.joints.size();++i) {
            auto joint=unsigned(skin.joints[i]);
            if(!skin.attachments.empty() && skin.attachments[i]!=no_joint) {
                const auto found=std::find(result.attachment_joints.begin(),result.attachment_joints.end(),skin.attachments[i]);
                joint=unsigned(result.locals.size()+(found-result.attachment_joints.begin()));
            } else if(binding.system && binding.system->rigid) {
                require(skin.joints.size()==1,"Rigid system palette must contain one joint");
                const auto found=std::find(result.rigid_joints.begin(),result.rigid_joints.end(),joint);
                const auto offset=unsigned(found-result.rigid_joints.begin());
                if(found==result.rigid_joints.end())result.rigid_joints.push_back(joint);
                joint=rigid_base+offset;
            }
            SkinBindJoint value{};value.joint.x=joint;
            XMStoreFloat4x4(&value.left,XMMatrixTranspose(basis)*XMLoadFloat4x4(&skin.bind[i]));
            prepared->joints.push_back(value);
        }
        const auto old=retained.find(&skin);
        if(old!=retained.end() && old->second->joints.size()==prepared->joints.size() &&
           !std::memcmp(old->second->joints.data(),prepared->joints.data(),prepared->joints.size()*sizeof(SkinBindJoint)))
            result.palette_bindings.push_back(old->second);
        else result.palette_bindings.push_back(std::move(prepared));
        if(binding.skin) {require(binding.rank!=0,"Missing skin override order");overrides.push_back({binding.skin.get(),binding.rank});}
        // Strictly inside the palette rule's 1e-6 affine tolerance, which the product inherits.
        auto& checks=result.bind_checks.emplace_back();checks.reserve(result.palette_bindings.back()->joints.size());
        for(const auto& joint:result.palette_bindings.back()->joints)checks.push_back(check_skin_factor(&joint.left._11,9e-7f));
    }
    result.palette_required.assign(result.bindings.size(),0);
    for(const auto& item:result.geometry) {
        require(item.geometry && item.geometry->mesh && item.binding<result.bindings.size(),"Avatar geometry binding missing");
        result.has_morphs|=bool(item.geometry->mesh->morphs);
        const auto size=result.bindings[item.binding].resolved().joints.size();
        require(item.geometry->bounds.size()==size,"Avatar geometry palette mismatch");
        for(const auto& bounds:item.geometry->section_bounds) require(bounds.size()==size,"Avatar section palette mismatch");
        if(!joint_boxes_ready(*item.geometry))result.palette_required[item.binding]=1;
    }
    result.overrides=apply_skin_overrides(result.definition->skeleton,overrides,result.locals);
    const std::array<std::string_view,4> names{"mEyeLeft","mEyeRight","mFaceEyeAltLeft","mFaceEyeAltRight"};
    for(unsigned i=0;i<names.size();++i)result.eyes[i]=result.definition->skeleton.find(names[i]);
    result.look=prepare_look(result.definition->skeleton);
    result.physics=prepare_physics(*result.definition,shape);
    const auto head=result.look.joints[1];
    if(result.eyes[0]!=no_joint || head!=no_joint) {
        auto standing_locals=result.locals;
        const auto pelvis=result.definition->skeleton.find("mPelvis");
        // Match the pelvis-fix animation's origin before measuring animated head displacement.
        if(pelvis!=no_joint)standing_locals[pelvis].position={};
        SkeletonPose standing;evaluate_skeleton(result.definition->skeleton,standing_locals,standing);
        if(result.eyes[0]!=no_joint)result.standing_eye=standing.world[result.eyes[0]]._43;
        if(head!=no_joint)result.standing_head=standing.world[head]._43;
    }
    return result;
}
bool evaluate_pose(std::shared_ptr<const PoseRig> rig,std::span<const MotionInstance> motions,double target,
                   PoseScratch& scratch,EvaluatedPose& output,std::stop_token stop,std::uint32_t procedural_seed,const PoseEnvironment& environment) {
    require(bool(rig) && std::isfinite(target) && target>=0,"Invalid avatar pose input");
    output.complete=false; output.rig=std::move(rig); output.target=target; output.timings={};
    if(stop.stop_requested()) return false;
    auto started=Clock::now(); const auto& input=*output.rig;
    output.animation=blend_animations(input.locals,motions,target,scratch.animation,scratch.locals);
    const auto eyes=environment.idle_eyes ? idle_eyes(procedural_seed,target) : EyePose{};
    if(environment.idle_eyes)for(const auto joint:input.eyes)if(joint!=no_joint) {
        const auto weight=scratch.animation.channel_weights[joint][1];if(weight>=1)continue;
        const auto procedural=XMQuaternionMultiply(XMLoadFloat4(&input.locals[joint].rotation),XMLoadFloat4(&eyes.rotation));
        auto authored=XMLoadFloat4(&scratch.locals[joint].rotation);
        if(XMVectorGetX(XMVector4Dot(procedural,authored))<0)authored=-authored;
        // The channel blender publishes the authored mixture without its unclaimed residual.
        XMStoreFloat4(&scratch.locals[joint].rotation,XMQuaternionNormalize(XMVectorLerp(procedural,authored,weight)));
    }
    const auto face=scratch.face.sample(motions,target);
    MorphWeights morphs{};
    if(input.has_morphs) {
        morphs=scratch.hands.sample(motions,target);
        for(unsigned i=expression_first;i<blink_left;++i)morphs[i]=face[i];
        morphs[blink_left]=eyes.left_blink;morphs[blink_right]=eyes.right_blink;
    } else scratch.hands.reset();
    // Pose studio: the held joints replace the animated ones; body physics and Eye contact still act on them.
    const bool held=environment.hold && environment.hold->definition==input.definition && environment.hold->locals.size()==scratch.locals.size();
    if(held)std::copy(environment.hold->locals.begin(),environment.hold->locals.end(),scratch.locals.begin());
    output.timings.animation_ms=elapsed(started);
    if(stop.stop_requested()) return false;
    started=Clock::now(); evaluate_skeleton(input.definition->skeleton,scratch.locals,scratch.skeleton);
    output.timings.hierarchy_ms=elapsed(started);started=Clock::now();
    auto constraints=environment.constraints;
    if(environment.dimensions.height>0)constraints.root=place_avatar(constraints.root,environment.dimensions,environment.shape_hover,
        environment.appearance_hover,input.overrides.pelvis_offset,environment.seated ? Posture::seated_parent :
        output.animation.sitting_ground ? Posture::sitting_ground : Posture::standing);
    output.root=constraints.root;
    std::optional<XMFLOAT3> look;
    if(environment.look_target) {
        XMFLOAT3 local;XMStoreFloat3(&local,XMVector3InverseRotate(XMLoadFloat3(&*environment.look_target)-XMLoadFloat3(&output.root.position),XMLoadFloat4(&output.root.rotation)));look=local;
    }
    if(!held) {
        apply_look(input.definition->skeleton,input.look,input.locals,scratch.animation,look,target,scratch.look,scratch.locals,scratch.skeleton);
        if(!apply_constraints(input.definition->skeleton,motions,target,scratch.animation,constraints,scratch.constraints,
            scratch.locals,scratch.skeleton,output.animation,stop))return false;
    }
    apply_physics(input.definition->skeleton,input.physics,environment.physics,output.root,target,scratch.locals,scratch.skeleton,scratch.physics);
    if(environment.eye_target) {
        XMFLOAT3 local;XMStoreFloat3(&local,XMVector3InverseRotate(XMLoadFloat3(&*environment.eye_target)-XMLoadFloat3(&output.root.position),XMLoadFloat4(&output.root.rotation)));
        aim_eyes(input.definition->skeleton,input.look,input.locals,local,scratch.locals,scratch.skeleton);
    }
    output.timings.procedural_ms=elapsed(started);
    output.head_drop=input.eyes[0]!=no_joint && input.standing_eye>0 ? std::clamp(input.standing_eye-scratch.skeleton.world[input.eyes[0]]._43,0.f,input.standing_eye) : 0.f;
    // Release this output's palette references before testing whether publication still holds one.
    output.skins.resize(input.geometry.size());
    for(auto& skin:output.skins) {
        if(!skin || skin.use_count()!=1) skin=std::make_shared<SkinPose>();
        skin->palette.reset();skin->joints.reset();skin->binding.reset();
    }
    static std::atomic_uint64_t revisions{0};
    const auto palette_revision=++revisions;
    output.palettes.resize(input.bindings.size());scratch.palette_checks.resize(input.bindings.size());started=Clock::now();
    if(!output.joints || output.joints.use_count()!=1)output.joints=std::make_shared<SkinJoints>();
    auto& joints=*output.joints;joints.revision=palette_revision;joints.world=scratch.skeleton.world;
    for(const auto point:input.attachment_joints)
        joints.world.push_back(attachment_transform(input.definition->attachments[point],scratch.locals,scratch.skeleton,input.overrides.attachment_position(point)));
    for(const auto joint:input.rigid_joints) {
        auto rigid=XMMatrixRotationQuaternion(XMLoadFloat4(&scratch.skeleton.rotations[joint]));
        rigid.r[3]=XMLoadFloat4x4(&scratch.skeleton.world[joint]).r[3];
        XMFLOAT4X4 value;XMStoreFloat4x4(&value,rigid);joints.world.push_back(value);
    }
    const auto basis=XMMatrixSet(1,0,0,0,0,0,-1,0,0,1,0,0,0,0,0,1);
    const bool defer=!environment.cpu_palettes && !joints.world.empty() && input.palette_required.size()==input.bindings.size() &&
        input.bind_checks.size()==input.bindings.size();
    scratch.deferred.assign(input.bindings.size(),0);
    if(defer) {
        // One check and one prepared transform per joint serve every mesh of this avatar.
        scratch.joint_checks.resize(joints.world.size());
        for(std::size_t j=0;j<joints.world.size();++j)scratch.joint_checks[j]=check_skin_factor(&joints.world[j]._11,0);
        prepare_joint_box_transforms(&joints.world.front()._11,joints.world.size(),scratch.joint_boxes);
    }
    for(unsigned i=0;i<input.bindings.size();++i) {
        if(stop.stop_requested()) return false;
        auto& palette=output.palettes[i];
        if(!palette || palette.use_count()!=1) palette=std::make_shared<std::vector<XMFLOAT4X4>>();
        const auto& binding=*input.palette_bindings[i];palette->resize(binding.joints.size());
        if(defer && !input.palette_required[i] && input.bind_checks[i].size()==binding.joints.size()) {
            // The palette keeps its identity and size; the GPU forms its contents. Certify it
            // from its factors, forming a single product only where that is inconclusive.
            bool valid=true;
            for(unsigned j=0;j<binding.joints.size() && valid;++j) {
                const auto& source=binding.joints[j];
                if(source.joint.x>=joints.world.size()) {valid=false;break;}
                if(certainly_valid(input.bind_checks[i][j],scratch.joint_checks[source.joint.x]))continue;
                XMFLOAT4X4 product;
                XMStoreFloat4x4(&product,XMLoadFloat4x4(&source.left)*XMLoadFloat4x4(&joints.world[source.joint.x])*basis);
                valid=valid_skin_palette(std::span<const XMFLOAT4X4>(&product,1));
            }
            scratch.palette_checks[i]=SkinPaletteValidation(*palette,palette_revision,valid,output.joints.get(),&binding);
            scratch.deferred[i]=1;continue;
        }
        // Keep the CPU oracle for exact bounds/section centers; bind conversion is static.
        for(unsigned j=0;j<binding.joints.size();++j) {
            const auto& source=binding.joints[j];
            XMStoreFloat4x4(&(*palette)[j],XMLoadFloat4x4(&source.left)*XMLoadFloat4x4(&joints.world[source.joint.x])*basis);
        }
        scratch.palette_checks[i]=SkinPaletteValidation(*palette,palette_revision,output.joints.get(),&binding);
    }
    output.timings.palette_ms=elapsed(started); started=Clock::now();
    for(unsigned i=0;i<input.geometry.size();++i) {
        if(stop.stop_requested()) return false;
        const auto& source=input.geometry[i]; const auto& geometry=*source.geometry; auto& skin=*output.skins[i];
        skin.palette=output.palettes[source.binding];
        skin.joints=output.joints;skin.binding=input.palette_bindings[source.binding];
        skin.palette_revision=palette_revision;
        skin.palette_validation=scratch.palette_checks[source.binding];
        skin.morph_weights=geometry.mesh->morphs ? morphs : MorphWeights{};
        skin.palette_deferred=scratch.deferred[source.binding]!=0;
        if(skin.palette_deferred) {
            const auto& boxes=geometry.joint_boxes;const auto& remap=input.palette_bindings[source.binding]->joints;
            const auto bound_group=[&](std::span<const JointBox> group,SkinBounds& out) {
                float low[3],high[3];
                if(!evaluate_joint_boxes(group,&remap.front().joint.x,sizeof(SkinBindJoint),scratch.joint_boxes,low,high))return false;
                out.minimum={low[0],low[1],low[2]};out.maximum={high[0],high[1],high[2]};out.valid=true;return true;
            };
            // Sections partition the drawn vertices, so their union bounds the mesh.
            SkinBounds bounds;
            skin.section_centers.resize(geometry.section_bounds.size());
            for(unsigned section=0;section<geometry.section_bounds.size();++section) {
                SkinBounds part;
                if(bound_group(boxes.sections() ? boxes.section(section) : boxes.whole(),part)) {
                    if(!bounds.valid)bounds=part;
                    else {
                        XMStoreFloat3(&bounds.minimum,XMVectorMin(XMLoadFloat3(&bounds.minimum),XMLoadFloat3(&part.minimum)));
                        XMStoreFloat3(&bounds.maximum,XMVectorMax(XMLoadFloat3(&bounds.maximum),XMLoadFloat3(&part.maximum)));
                    }
                }
                skin.section_centers[section]=center(part);
            }
            if(!bounds.valid)bound_group(boxes.whole(),bounds);
            require(bounds.valid,"Empty evaluated avatar bounds"); skin.bounds_center=center(bounds);
            skin.bounds_radius=XMVectorGetX(XMVector3Length(XMLoadFloat3(&bounds.maximum)-XMLoadFloat3(&skin.bounds_center)));
            check_bounds(skin);
            continue;
        }
        const auto bounds=evaluate_skin_bounds(geometry.bounds,*skin.palette);
        require(bounds.valid,"Empty evaluated avatar bounds"); skin.bounds_center=center(bounds);
        skin.bounds_radius=XMVectorGetX(XMVector3Length(XMLoadFloat3(&bounds.maximum)-XMLoadFloat3(&skin.bounds_center)));
        skin.section_centers.resize(geometry.section_bounds.size());
        for(unsigned section=0;section<geometry.section_bounds.size();++section)
            skin.section_centers[section]=center(evaluate_skin_bounds(geometry.section_bounds[section],*skin.palette));
        check_bounds(skin);
    }
    output.timings.bounds_ms=elapsed(started); started=Clock::now();
    output.attachments.resize(input.definition->attachments.size());
    for(unsigned i=0;i<output.attachments.size();++i) {
        if(stop.stop_requested()) return false;
        output.attachments[i]=attachment_transform(input.definition->attachments[i],scratch.locals,scratch.skeleton,input.overrides.attachment_position(i));
    }
    output.timings.attachment_ms=elapsed(started); output.complete=!stop.stop_requested(); return output.complete;
}
}
