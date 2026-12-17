#pragma once
#include "scene.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace prism {
// A private copy of the scene's instances for one frame, so the scene may be changed while
// that frame is drawn. It is kept between frames: an instance whose identity and content
// revision are unchanged is refreshed without touching its face list, which that pair
// certifies (see Instance). Everything else is copied whole.
class SceneSnapshot {
public:
    // Runs work(first,last) over [0,count), possibly split into ranges on several threads.
    using Ranges=std::function<void(std::size_t count,const std::function<void(std::size_t,std::size_t)>& work)>;
    // The scene must not be changing during the call. The view is valid until the next update.
    // Refreshing is independent per instance; `ranges` may spread it over threads.
    InstanceView update(std::span<const Instance* const> scene,const Ranges& ranges={}) {
        bool aligned=instances_.size()==scene.size();
        ++layout_.update;layout_.changed.resize(scene.size());
        if(aligned) {
            // Reading each scene instance is the cost, so the identity check rides along.
            std::atomic_bool moved=false;
            const std::function<void(std::size_t,std::size_t)> work=[&](std::size_t first,std::size_t last) {
                for(auto i=first;i<last;++i) {
                    if(instances_[i].render_identity!=scene[i]->render_identity) {moved=true;return;}
                    layout_.changed[i]=refresh(instances_[i],*scene[i]);
                }
            };
            if(ranges)ranges(scene.size(),work);else work(0,scene.size());
            aligned=!moved;
        }
        if(!aligned) {
            // Membership or order changed: carry over what can be found by identity. Nearly always a
            // few instances arrived or left and the rest kept their order, so the two lists are
            // walked together first: an instance is looked for a short way ahead of where the last
            // one was found. Only what that misses is looked up among the instances it passed over.
            // A table of every instance, built on each arrival, cost 3 to 7 ms at 13,000 instances.
            const auto& previous=instances_;
            ++layout_.serial;std::fill(layout_.changed.begin(),layout_.changed.end(),std::uint8_t(3));
            source_of_.assign(scene.size(),missing);taken_.assign(previous.size(),0);
            std::size_t next=0,unfound=0;
            // A list in a new order altogether is not worth walking: past this many misses the rest
            // goes to the table.
            const std::size_t patience=std::max<std::size_t>(256,scene.size()/8);
            for(std::size_t i=0;i<scene.size() && unfound<=patience;++i) {
                const auto identity=scene[i]->render_identity;
                if(!identity)continue;
                const auto end=std::min(previous.size(),next+reach);
                auto at=next;
                while(at<end && previous[at].render_identity!=identity)++at;
                if(at==end) {++unfound;continue;}
                source_of_[i]=at;taken_[at]=1;next=at+1;
            }
            if(unfound) {
                lookup_.clear();
                for(std::size_t i=0;i<previous.size();++i)if(!taken_[i] && previous[i].render_identity)lookup_.emplace(previous[i].render_identity,i);
                if(!lookup_.empty())for(std::size_t i=0;i<scene.size();++i)if(source_of_[i]==missing && scene[i]->render_identity) {
                    const auto found=lookup_.find(scene[i]->render_identity);
                    if(found==lookup_.end())continue;
                    source_of_[i]=found->second;taken_[found->second]=1;lookup_.erase(found);
                }
            }
            // The new list is put together in a second array kept for the purpose, and the two change
            // places. A fresh array each time (4.5 MB at 18,000 instances, moved into on one thread) left
            // an arrival at 2.7 ms after the table had gone. Moving an instance over and refreshing it
            // is independent per instance, as refreshing is when the list has not changed.
            spare_.resize(scene.size());
            const std::function<void(std::size_t,std::size_t)> work=[&](std::size_t first,std::size_t last) {
                for(auto i=first;i<last;++i) {
                    if(source_of_[i]==missing) {spare_[i]=*scene[i];++copied_;continue;}
                    spare_[i]=std::move(instances_[source_of_[i]]);
                    refresh(spare_[i],*scene[i]);
                }
            };
            if(ranges)ranges(scene.size(),work);else work(0,scene.size());
            instances_.swap(spare_);
            // What left the scene lets go of what it held; everything else in the spare was moved from.
            for(std::size_t i=0;i<taken_.size();++i)if(!taken_[i])spare_[i]=Instance{};
        }
        return InstanceView(instances_).with_layout(&layout_);
    }
    void clear() {instances_.clear();spare_.clear();++layout_.serial;}
    // Instances copied whole, face list included, since construction.
    std::uint64_t copied() const {return copied_.load();}
private:
    // Returns what changed, as SceneLayout::changed has it.
    std::uint8_t refresh(Instance& mine,const Instance& source) {
        if(!source.render_identity || !source.content_revision || mine.render_identity!=source.render_identity ||
           mine.content_revision!=source.content_revision) {mine=source;++copied_;return 3;}
        const auto differs=[](const auto& a,const auto& b) {return std::memcmp(&a,&b,sizeof(a))!=0;};
        const std::uint8_t changed=std::uint8_t((mine.mesh!=source.mesh || mine.id!=source.id || mine.avatar!=source.avatar ? 1 : 0) |
            (mine.skin!=source.skin || source.animated || mine.yaw!=source.yaw || mine.use_rotation!=source.use_rotation ||
             differs(mine.position,source.position) || differs(mine.scale,source.scale) || differs(mine.rotation,source.rotation) ||
             differs(mine.avatar_root,source.avatar_root) || differs(mine.avatar_rotation,source.avatar_rotation) ? 2 : 0));
        // Assign every field except the face list, without naming the fields: both lists are
        // set aside for the assignment and put back. The source is the scene's own object and
        // is left exactly as it was.
        auto& scene=const_cast<Instance&>(source);
        auto kept=std::move(mine.faces),held=std::move(scene.faces);
        scene.faces.clear();
        mine=scene;
        scene.faces=std::move(held);mine.faces=std::move(kept);
        return changed;
    }
    // How far ahead of the last match the walk looks: more than leave the scene together.
    static constexpr std::size_t reach=64,missing=~std::size_t(0);
    std::vector<Instance> instances_,spare_;
    std::vector<std::size_t> source_of_; // for each scene instance, its place in the last snapshot
    std::vector<unsigned char> taken_;
    std::unordered_map<std::uint64_t,std::size_t> lookup_;
    std::atomic_uint64_t copied_=0;
    SceneLayout layout_;
};
}
