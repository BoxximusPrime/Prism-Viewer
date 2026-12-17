#pragma once
#include "session_capabilities.h"
#include "session_messages.h"
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>

namespace prism::session {
struct AvatarName { std::string display, username; bool display_is_default=false; };
// Session-scoped, bounded cache. Fetching never runs on the render thread. Ids the display-name service does not know,
// or keeps failing on, are asked for by legacy name over the circuit (take_legacy, set_legacy), as the reference viewer
// does; unresolved says that has gone unanswered too.
class AvatarNames {
public:
    std::optional<AvatarName> get(const Uuid& id);
    bool unresolved(const Uuid& id);
    std::vector<Uuid> take_legacy(std::size_t most);
    void set_legacy(const Uuid& id,const std::string& first,const std::string& last);
    void run(const HttpsUrl& endpoint,std::stop_token stop);
private:
    struct Entry { AvatarName value; std::chrono::steady_clock::time_point retry{}, last_seen{}, legacy_since{}; bool queued=false, legacy=false; int failures=0; };
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::map<Uuid,Entry> entries_;
    std::deque<Uuid> queue_, legacy_queue_;
};
// The names the service resolved; `bad` gets the requested ids it says are not agents.
std::map<Uuid,AvatarName> parse_avatar_names(std::string_view xml,std::span<const Uuid> requested,std::vector<Uuid>* bad=nullptr);
}
