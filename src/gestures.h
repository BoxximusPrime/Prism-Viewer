#pragma once

#include "session_http.h"
#include "session_messages.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Gestures: the user's active gestures, played by typing their trigger in local chat or pressing their key.
// Behaviour follows the reference viewer (LLMultiGesture, LLGestureMgr); the code is Prism's own.
namespace prism::gesture {

using Uuid = session::Uuid;

struct Step {
    enum class Type : std::uint8_t { animation = 0, sound = 1, chat = 2, wait = 3 };
    // Animation: stop instead of start. Wait: for a time, for the gesture's animations, for the key's release.
    static constexpr std::uint32_t stop = 0x01, wait_time = 0x01, wait_animations = 0x02, wait_key_release = 0x04;
    Type type = Type::animation;
    std::string text;     // animation or sound name, or the chat line
    Uuid asset{};         // animation or sound
    std::uint32_t flags = 0;
    float seconds = 0;    // wait
    bool operator==(const Step&) const = default;
};

// Reference-viewer key codes: letters and digits as ASCII, F1..F12 as 0xA1..0xAC; 0xFF is none.
// Modifier mask: control 1, alt 2, shift 4.
inline constexpr std::uint8_t no_key = 0xFF;
inline constexpr std::uint32_t mask_control = 1, mask_alt = 2, mask_shift = 4;
// A Windows virtual key as a gesture key, or no_key for one gestures cannot use.
std::uint8_t key_from_virtual(unsigned virtual_key);

struct Gesture {
    std::uint8_t key = no_key;
    std::uint32_t mask = 0;
    std::string trigger, replace;
    std::vector<Step> steps;
    bool operator==(const Gesture&) const = default;
};

// A gesture asset (LLMultiGesture version 2, one value per line). Empty when it is not one.
std::optional<Gesture> parse(std::string_view text);

struct Active {
    Uuid item{}, asset{};
    std::shared_ptr<const Gesture> gesture;  // empty until its asset arrives (or when it could not be read)
};

// Typed chat against the active gestures, as the reference viewer's nearby chat bar.
struct Suggestion { std::string trigger, replace; };
// The whole trigger when the text is one (ignoring case), else the text extended by what every trigger it begins
// has in common. Empty when nothing matches or there is nothing to add.
std::optional<std::string> complete(const std::vector<Active>& active, std::string_view typed);
// Triggers that begin with the text, ignoring case, each once, in order; at most `limit`.
std::vector<Suggestion> suggest(const std::vector<Active>& active, std::string_view typed, std::size_t limit);
// The first word of the chat that is a trigger plays one of its gestures (chosen at random among equals); that word
// becomes the gesture's replacement text, or goes. Runs of spaces become one. Empty when no word is a trigger.
struct Triggered { std::shared_ptr<const Gesture> gesture; std::string revised; };
std::optional<Triggered> trigger_text(const std::vector<Active>& active, std::string_view chat, std::minstd_rand& random);
std::shared_ptr<const Gesture> trigger_key(const std::vector<Active>& active, std::uint8_t key, std::uint32_t mask, std::minstd_rand& random);

// Runs playing gestures step by step. Animations count as playing from the time the simulator signals them until
// it no longer does; waits for them give up after 30 s, waits for a key's release after 15 s.
class Player {
public:
    using Clock = std::chrono::steady_clock;
    struct Actions {
        std::function<void(const Uuid&)> start_animation, stop_animation, sound;
        std::function<void(const std::string&)> chat;
    };
    explicit Player(Actions actions) : actions_(std::move(actions)) {}
    // Starts the gesture from its first step (again, if it was playing).
    void play(std::shared_ptr<const Gesture> gesture, bool by_key, Clock::time_point now);
    void key_released(std::uint8_t key, std::uint32_t mask);
    // `signaled`: whether the simulator says the agent is playing that animation.
    void update(Clock::time_point now, const std::function<bool(const Uuid&)>& signaled);
    void clear() { playing_.clear(); }
    void stop(); // clear, and the animations they started with them
    std::size_t playing() const { return playing_.size(); }
    bool waiting_for_key(std::uint8_t key, std::uint32_t mask) const;
private:
    struct Run {
        std::shared_ptr<const Gesture> gesture;
        std::size_t step = 0;
        bool by_key = false, key_released = false;
        enum class Wait : std::uint8_t { none, time, animations, key, end } wait = Wait::none;
        bool key_wait_used = false;
        Clock::time_point since{};
        std::set<Uuid> requested, playing;
    };
    bool advance(Run& run, Clock::time_point now, const std::function<bool(const Uuid&)>& signaled);
    Actions actions_;
    std::vector<Run> playing_;
};

// Active gestures and their assets: the list arrives at login; assets are fetched on a thread of their own.
class Library {
public:
    using Fetch = std::function<session::HttpResult(const Uuid&, std::stop_token)>;
    explicit Library(Fetch fetch);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    // The active gestures as (item, asset) pairs; assets not held yet are fetched.
    void set_active(const std::vector<std::pair<Uuid, Uuid>>& items);
    // Takes fetched assets; true when any gesture changed.
    bool update();
    const std::vector<Active>& active() const { return active_; }
    bool is_active(const Uuid& item) const;
    // Activates a gesture (fetching its asset). Once it is read, other active gestures with its trigger or key are
    // deactivated, as the reference viewer does; take_displaced gives their items.
    void activate(const Uuid& item, const Uuid& asset);
    void deactivate(const Uuid& item);
    std::vector<Uuid> take_displaced() { return std::exchange(displaced_, {}); }
    // A gesture asset to play once (the inventory's Play): asked for when not held; empty until it has arrived.
    std::shared_ptr<const Gesture> asset(const Uuid& asset);
    // Changes whenever the active list or a gesture in it does.
    std::uint64_t revision() const { return revision_; }
private:
    void run(std::stop_token stop);
    Fetch fetch_;
    std::vector<Active> active_;
    std::map<Uuid, std::shared_ptr<const Gesture>> assets_;
    std::set<Uuid> displacing_;   // items just activated whose similar gestures are still to go
    std::vector<Uuid> displaced_;
    std::uint64_t revision_ = 0;
    void displace();
    void fetch(const Uuid& asset);
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<Uuid> queue_;
    std::vector<std::pair<Uuid, std::shared_ptr<const Gesture>>> done_;
    std::set<Uuid> asked_;
    std::jthread thread_; // last: joined first
};

}
