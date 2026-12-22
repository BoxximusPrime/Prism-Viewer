#include "gestures.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace prism::gesture {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto max_wait_animations = std::chrono::seconds(30), max_wait_key = std::chrono::seconds(15);

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }
bool same(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}
bool begins(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && same(text.substr(0, prefix.size()), prefix);
}

struct Lines {
    std::string_view text;
    bool ok = true;
    std::string_view next() {
        if (text.empty()) { ok = false; return {}; }
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        while (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        return line;
    }
    template<class T> T number() {
        auto line = next(); while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
        T value{};
        const auto [end, error] = std::from_chars(line.data(), line.data() + line.size(), value);
        if (error != std::errc{} || line.empty()) ok = false;
        return value;
    }
    Uuid uuid() {
        const auto parsed = session::parse_uuid(std::string(next()));
        if (!parsed) ok = false;
        return parsed.value_or(Uuid{});
    }
};
}

std::uint8_t key_from_virtual(unsigned key) {
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::uint8_t(key);
    if (key >= 0x70 && key <= 0x7B) return std::uint8_t(0xA1 + (key - 0x70)); // VK_F1..VK_F12
    return no_key;
}

std::optional<Gesture> parse(std::string_view text) {
    if (text.size() > 1024 * 1024) return {};
    Lines lines{text};
    Gesture gesture;
    if (lines.number<int>() != 2 || !lines.ok) return {};
    const auto key = lines.number<unsigned>();
    gesture.key = key <= 255 ? std::uint8_t(key) : no_key;
    gesture.mask = lines.number<std::uint32_t>();
    gesture.trigger = std::string(lines.next());
    gesture.replace = std::string(lines.next());
    const auto count = lines.number<int>();
    if (!lines.ok || count < 0 || count > 1024) return {};
    for (int i = 0; i < count && lines.ok; ++i) {
        const auto type = lines.number<int>();
        Step step;
        switch (type) {
        case 0: case 1: step.type = Step::Type(type); step.text = std::string(lines.next()); step.asset = lines.uuid(); step.flags = lines.number<std::uint32_t>(); break;
        case 2: step.type = Step::Type::chat; step.text = std::string(lines.next()); step.flags = lines.number<std::uint32_t>(); break;
        case 3: step.type = Step::Type::wait; step.seconds = lines.number<float>(); step.flags = lines.number<std::uint32_t>();
                if (!std::isfinite(step.seconds)) step.seconds = 0; step.seconds = std::clamp(step.seconds, 0.f, 3600.f); break;
        default: return {};
        }
        if (lines.ok) gesture.steps.push_back(std::move(step));
    }
    if (!lines.ok) return {};
    // Older triggers kept spaces about them; a trigger is matched against one word.
    while (!gesture.trigger.empty() && gesture.trigger.back() == ' ') gesture.trigger.pop_back();
    while (!gesture.trigger.empty() && gesture.trigger.front() == ' ') gesture.trigger.erase(gesture.trigger.begin());
    return gesture;
}

std::optional<std::string> complete(const std::vector<Active>& active, std::string_view typed) {
    if (typed.empty()) return {};
    for (const auto& item : active) if (item.gesture && !item.gesture->trigger.empty() && same(item.gesture->trigger, typed))
        return item.gesture->trigger;
    std::optional<std::string> rest;
    for (const auto& item : active) {
        if (!item.gesture || !begins(item.gesture->trigger, typed)) continue;
        const auto tail = std::string_view(item.gesture->trigger).substr(typed.size());
        if (!rest) { rest = std::string(tail); continue; }
        std::size_t common = 0;
        while (common < rest->size() && common < tail.size() && (*rest)[common] == tail[common]) ++common;
        rest->resize(common);
        if (rest->empty()) return {};
    }
    if (!rest || rest->empty()) return {};
    return std::string(typed) + *rest;
}

std::vector<Suggestion> suggest(const std::vector<Active>& active, std::string_view typed, std::size_t limit) {
    std::vector<Suggestion> result;
    if (typed.empty()) return result;
    for (const auto& item : active) {
        if (!item.gesture || item.gesture->trigger.empty() || !begins(item.gesture->trigger, typed)) continue;
        if (std::any_of(result.begin(), result.end(), [&](const Suggestion& s) { return same(s.trigger, item.gesture->trigger); })) continue;
        result.push_back({item.gesture->trigger, item.gesture->replace});
    }
    std::sort(result.begin(), result.end(), [](const Suggestion& a, const Suggestion& b) {
        return std::lexicographical_compare(a.trigger.begin(), a.trigger.end(), b.trigger.begin(), b.trigger.end(),
                                            [](char x, char y) { return lower(x) < lower(y); });
    });
    if (result.size() > limit) result.resize(limit);
    return result;
}

std::optional<Triggered> trigger_text(const std::vector<Active>& active, std::string_view chat, std::minstd_rand& random) {
    Triggered result;
    bool first = true;
    const auto append = [&](std::string_view word) { if (!first) result.revised += ' '; result.revised += word; };
    for (std::size_t at = 0; at < chat.size();) {
        if (chat[at] == ' ') { ++at; continue; }
        const auto end = std::min(chat.find(' ', at), chat.size());
        const auto word = chat.substr(at, end - at);
        at = end;
        if (!result.gesture) {
            std::vector<std::shared_ptr<const Gesture>> matching;
            for (const auto& item : active) if (item.gesture && same(item.gesture->trigger, word)) matching.push_back(item.gesture);
            if (!matching.empty()) {
                result.gesture = matching[std::uniform_int_distribution<std::size_t>(0, matching.size() - 1)(random)];
                // Keep the user's capitals when the replacement is the trigger itself.
                if (!result.gesture->replace.empty()) append(same(word, result.gesture->replace) ? word : std::string_view(result.gesture->replace));
                first = false;
                continue;
            }
        }
        append(word); first = false;
    }
    if (!result.gesture) return {};
    return result;
}

std::shared_ptr<const Gesture> trigger_key(const std::vector<Active>& active, std::uint8_t key, std::uint32_t mask, std::minstd_rand& random) {
    if (key == no_key) return {};
    std::vector<std::shared_ptr<const Gesture>> matching;
    for (const auto& item : active) if (item.gesture && item.gesture->key == key && item.gesture->mask == mask) matching.push_back(item.gesture);
    if (matching.empty()) return {};
    return matching[std::uniform_int_distribution<std::size_t>(0, matching.size() - 1)(random)];
}

void Player::play(std::shared_ptr<const Gesture> gesture, bool by_key, Clock::time_point now) {
    if (!gesture) return;
    std::erase_if(playing_, [&](const Run& run) { return run.gesture == gesture; });
    if (playing_.size() >= 32) playing_.erase(playing_.begin());
    Run run; run.gesture = std::move(gesture); run.by_key = by_key; run.since = now;
    playing_.push_back(std::move(run));
}

void Player::stop() {
    for (const auto& run : std::exchange(playing_, {})) for (const auto* ids : {&run.requested, &run.playing}) for (const auto& id : *ids) actions_.stop_animation(id);
}

void Player::key_released(std::uint8_t key, std::uint32_t mask) {
    for (auto& run : playing_) if (run.gesture->key == key && run.gesture->mask == mask) run.key_released = true;
}

bool Player::waiting_for_key(std::uint8_t key, std::uint32_t mask) const {
    return std::any_of(playing_.begin(), playing_.end(), [&](const Run& run) {
        return run.wait == Run::Wait::key && run.gesture->key == key && run.gesture->mask == mask;
    });
}

void Player::update(Clock::time_point now, const std::function<bool(const Uuid&)>& signaled) {
    std::erase_if(playing_, [&](Run& run) { return !advance(run, now, signaled); });
}

// Runs the gesture until it has to wait; false once it has finished.
bool Player::advance(Run& run, Clock::time_point now, const std::function<bool(const Uuid&)>& signaled) {
    // Animations asked for start counting once the simulator signals them, and stop when it no longer does.
    std::erase_if(run.playing, [&](const Uuid& id) { return !signaled(id); });
    for (auto it = run.requested.begin(); it != run.requested.end();)
        if (signaled(*it)) { run.playing.insert(*it); it = run.requested.erase(it); } else ++it;
    const bool animations_done = run.requested.empty() && run.playing.empty();
    const auto& steps = run.gesture->steps;
    for (unsigned guard = 0; guard < 4096; ++guard) {
        switch (run.wait) {
        case Run::Wait::end: return !animations_done;
        case Run::Wait::key:
            if (!run.key_released && now - run.since <= max_wait_key) return true;
            run.wait = Run::Wait::none; ++run.step; continue;
        case Run::Wait::animations:
            if (!animations_done && now - run.since <= max_wait_animations) return true;
            run.wait = Run::Wait::none; ++run.step; continue;
        case Run::Wait::time:
            if (std::chrono::duration<float>(now - run.since).count() <= steps[run.step].seconds) return true;
            run.wait = Run::Wait::none; ++run.step; continue;
        case Run::Wait::none: break;
        }
        if (run.step >= steps.size()) { run.wait = Run::Wait::end; continue; }
        const auto& step = steps[run.step];
        switch (step.type) {
        case Step::Type::animation:
            if (step.asset != Uuid{}) {
                if (step.flags & Step::stop) { if (actions_.stop_animation) actions_.stop_animation(step.asset); run.requested.erase(step.asset); }
                else { if (actions_.start_animation) actions_.start_animation(step.asset); run.requested.insert(step.asset); }
            }
            ++run.step; break;
        case Step::Type::sound:
            if (step.asset != Uuid{} && actions_.sound) actions_.sound(step.asset);
            ++run.step; break;
        case Step::Type::chat:
            if (!step.text.empty() && actions_.chat) actions_.chat(step.text);
            ++run.step; break;
        case Step::Type::wait:
            run.since = now;
            // Waiting for the key's release holds a gesture played by its key, once, so a held key does not repeat it.
            if (run.by_key && !run.key_wait_used && (step.flags & Step::wait_key_release)) { run.wait = Run::Wait::key; run.key_wait_used = true; run.key_released = false; }
            else if (step.flags & Step::wait_time) run.wait = Run::Wait::time;
            else if (step.flags & Step::wait_animations) run.wait = Run::Wait::animations;
            else ++run.step;
            break;
        }
    }
    return false;
}

Library::Library(Fetch fetch) : fetch_(std::move(fetch)), thread_([this](std::stop_token stop) { run(stop); }) {}

Library::~Library() {
    thread_.request_stop(); changed_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool Library::is_active(const Uuid& item) const {
    return std::any_of(active_.begin(), active_.end(), [&](const Active& a) { return a.item == item; });
}

void Library::fetch(const Uuid& asset) {
    std::lock_guard lock(mutex_);
    if (asked_.insert(asset).second) { queue_.push_back(asset); changed_.notify_all(); }
}

std::shared_ptr<const Gesture> Library::asset(const Uuid& asset) {
    if (const auto found = assets_.find(asset); found != assets_.end()) return found->second;
    if (asset != Uuid{}) fetch(asset);
    return {};
}

void Library::activate(const Uuid& item, const Uuid& asset) {
    if (item == Uuid{} || asset == Uuid{}) return;
    std::erase_if(active_, [&](const Active& a) { return a.item == item; });
    if (active_.size() >= 1024) return;
    const auto held = assets_.find(asset);
    active_.push_back({item, asset, held == assets_.end() ? nullptr : held->second});
    if (!active_.back().gesture) fetch(asset);
    displacing_.insert(item);
    displace(); ++revision_;
}

void Library::deactivate(const Uuid& item) {
    if (std::erase_if(active_, [&](const Active& a) { return a.item == item; })) ++revision_;
    displacing_.erase(item);
}

void Library::displace() {
    for (auto it = displacing_.begin(); it != displacing_.end();) {
        const auto found = std::find_if(active_.begin(), active_.end(), [&](const Active& a) { return a.item == *it; });
        if (found == active_.end()) { it = displacing_.erase(it); continue; }
        if (!found->gesture) { ++it; continue; }
        const auto gesture = found->gesture; const auto item = *it;
        std::erase_if(active_, [&](const Active& other) {
            if (other.item == item || !other.gesture) return false;
            const bool similar = (!other.gesture->trigger.empty() && other.gesture->trigger == gesture->trigger) ||
                                 (other.gesture->key != no_key && other.gesture->key == gesture->key && other.gesture->mask == gesture->mask);
            if (similar) displaced_.push_back(other.item);
            return similar;
        });
        it = displacing_.erase(it);
    }
}

void Library::set_active(const std::vector<std::pair<Uuid, Uuid>>& items) {
    std::vector<Active> active;
    for (const auto& [item, asset] : items) {
        if (item == Uuid{} || asset == Uuid{} || active.size() >= 1024) continue;
        const auto held = assets_.find(asset);
        active.push_back({item, asset, held == assets_.end() ? nullptr : held->second});
    }
    displacing_.clear(); ++revision_;
    std::lock_guard lock(mutex_);
    for (const auto& item : active) if (!item.gesture && asked_.insert(item.asset).second) queue_.push_back(item.asset);
    active_ = std::move(active);
    changed_.notify_all();
}

bool Library::update() {
    std::vector<std::pair<Uuid, std::shared_ptr<const Gesture>>> done;
    { std::lock_guard lock(mutex_); done.swap(done_); }
    bool changed = false;
    for (auto& [asset, gesture] : done) {
        if (gesture) assets_[asset] = gesture;
        for (auto& item : active_) if (item.asset == asset && gesture) { item.gesture = gesture; changed = true; }
    }
    if (changed) { displace(); ++revision_; }
    return changed;
}

void Library::run(std::stop_token stop) {
    while (!stop.stop_requested()) {
        Uuid asset{};
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [&] { return !queue_.empty(); })) return;
            asset = queue_.front(); queue_.pop_front();
        }
        std::shared_ptr<const Gesture> gesture;
        for (int attempt = 0; attempt < 3 && !gesture && !stop.stop_requested(); ++attempt) {
            const auto response = fetch_(asset, stop);
            if (response.error == session::HttpError::none) {
                if (auto parsed = parse(std::string_view(reinterpret_cast<const char*>(response.body.data()), response.body.size())))
                    gesture = std::make_shared<const Gesture>(std::move(*parsed));
                break;
            }
            if (response.error == session::HttpError::cancelled) return;
            // Not yet connected: try again shortly.
            std::unique_lock lock(mutex_);
            changed_.wait_for(lock, stop, std::chrono::seconds(3), [] { return false; });
        }
        std::lock_guard lock(mutex_);
        if (!gesture) asked_.erase(asset);  // asked again when the active list next arrives
        done_.emplace_back(asset, std::move(gesture));
    }
}

}
