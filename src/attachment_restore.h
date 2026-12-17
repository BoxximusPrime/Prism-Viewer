#pragma once
#include "session_messages.h"
#include <algorithm>
#include <chrono>
#include <set>

namespace prism::session {
// The outfit's attachments at login, asked for where the avatar does not have them. One pass, never started again: a
// later detach is never undone. Reliable UDP delivers each request, but the simulator can still drop one (the
// reference viewer notes failures when many are asked for together), so an item that has not shown on the avatar
// 10 s after it was asked for is asked for once more, and given up on 30 s after that.
class AttachmentRestoreQueue {
public:
    using Clock=std::chrono::steady_clock;
    bool set(std::vector<AttachmentItem> items,Clock::time_point now) {
        if (initialized_ || items.size()>64) return false;
        std::set<Uuid> unique;
        for (const auto& item:items) if (item.id==Uuid{} || !unique.insert(item.id).second) return false;
        for (auto& item:items) items_.push_back({std::move(item)});
        initialized_=true;open_=items_.size();due_=now+std::chrono::seconds(5);return true;
    }
    bool due(Clock::time_point now) const {return initialized_ && open_ && now>=due_;}
    void cancel(const Uuid& id) { canceled_.insert(id); }
    // `worn` is what the avatar has on; `complete` says that list can be trusted (every attachment identified, none
    // arriving just now).
    std::optional<AttachmentItem> next(Clock::time_point now,std::span<const Uuid> worn,bool complete) {
        if (!due(now)) return {};
        due_=now+std::chrono::milliseconds(250);
        if (!complete) return {};
        open_=0;
        for (auto& entry:items_) {
            if (entry.done) continue;
            if (canceled_.contains(entry.item.id)) {entry.done=true;continue;}
            if (std::find(worn.begin(),worn.end(),entry.item.id)!=worn.end()) {entry.done=true;if (!entry.asks) ++existing_;continue;}
            if (!entry.asks || (entry.asks==1 && now-entry.asked>=std::chrono::seconds(10))) {
                if (entry.asks) ++retried_; else ++requested_;
                ++entry.asks;entry.asked=now;++open_;return entry.item;
            }
            if (entry.asks>=2 && now-entry.asked>=std::chrono::seconds(30)) {entry.done=true;++missing_;continue;}
            ++open_;
        }
        return {};
    }
    // The list came and every item on it is on the avatar, was taken off by the person, or was given up on.
    bool finished() const {return initialized_ && !open_;}
    unsigned requested() const {return requested_;}
    unsigned existing() const {return existing_;}
    unsigned retried() const {return retried_;}
    unsigned missing() const {return missing_;}
private:
    struct Entry { AttachmentItem item; unsigned asks=0; Clock::time_point asked{}; bool done=false; };
    bool initialized_=false;
    std::vector<Entry> items_;
    std::set<Uuid> canceled_;
    std::size_t open_=0; // items not settled yet (exact after a pass that asked for nothing, at least 1 otherwise)
    unsigned requested_=0,existing_=0,retried_=0,missing_=0;
    Clock::time_point due_{};
};
}
