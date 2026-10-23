/** Main-thread conservative guard for casters entering/leaving a prepared view. */
#ifndef LL_LLSHADOWCASTERMEMBERSHIP_H
#define LL_LLSHADOWCASTERMEMBERSHIP_H
#include <array>
#include <cstdint>
#include <cmath>
class LLShadowCasterMembership
{
public:
    enum Reason { INSERT, REMOVE, MOVE, REBUILD, SHIFT, COUNT };
    using Stamp = std::array<uint64_t, COUNT>;
    struct Bounds
    {
        std::array<double, 3> min{}, max{};
        bool known = false;
        bool valid() const
        {
            if (!known) return false;
            for (unsigned i = 0; i < 3; ++i)
                if (!std::isfinite(min[i]) || !std::isfinite(max[i]) || min[i] > max[i]) return false;
            return true;
        }
        bool overlaps(const Bounds& b) const
        {
            if (!valid() || !b.valid()) return true;
            for (unsigned i = 0; i < 3; ++i)
                if (max[i] < b.min[i] || min[i] > b.max[i]) return false;
            return true;
        }
    };
    static constexpr uint64_t CAPACITY = 4096;
    static void changed(Reason reason) { changed(reason, Bounds{}); }
    static void changed(Reason reason, const Bounds& bounds)
    {
        ++sStamp[reason];
        sEvents[sCursor++ % CAPACITY] = {reason, bounds, bounds};
    }
    static Stamp stamp() { return sStamp; }
    static uint64_t cursor() { return sCursor; }
    static Stamp changes(uint64_t since, const Bounds& volume)
    {
        Stamp result{};
        if (sPendingMoves) result[MOVE] = sPendingMoves;
        if (since > sCursor || sCursor - since > CAPACITY) { result.fill(1); return result; }
        for (uint64_t i = since; i < sCursor; ++i)
        {
            const auto& event = sEvents[i % CAPACITY];
            if (event.reason == SHIFT || (event.before.overlaps(volume) || event.after.overlaps(volume))) ++result[event.reason];
        }
        return result;
    }
    static uint64_t pendingMoves() { return sPendingMoves; }
    class Movement
    {
    public:
        Movement() = default;
        Movement(const Movement&) = delete;
        Movement& operator=(const Movement&) = delete;
        ~Movement()
        {
            if (mPending) --sPendingMoves;
            if (mPublished || mPending) changed(REMOVE, mPending ? Bounds{} : currentBounds());
        }
        void begin()
        {
            if (mPending) return;
            mTicket = sCursor;
            changed(MOVE);
            mPending = true;
            ++sPendingMoves;
        }
        void publish(const Bounds& bounds)
        {
            const Bounds before = currentBounds();
            // Resolve queued uncertainty only while that exact event remains in the ring.
            if (mPending && sCursor - mTicket <= CAPACITY)
                sEvents[mTicket % CAPACITY] = {MOVE, before, bounds};
            if (mPending || !mPublished || before.min != bounds.min || before.max != bounds.max || before.known != bounds.known)
            {
                ++sStamp[MOVE];
                sEvents[sCursor++ % CAPACITY] = {MOVE, before, bounds};
            }
            if (mPending) { --sPendingMoves; mPending = false; }
            mBounds = bounds;
            mShift = sStamp[SHIFT];
            mPublished = true;
        }
    private:
        Bounds currentBounds() const { return mPublished && mShift == sStamp[SHIFT] ? mBounds : Bounds{}; }
        Bounds mBounds;
        uint64_t mTicket = 0, mShift = 0;
        bool mPending = false, mPublished = false;
    };
private:
    struct Event { Reason reason; Bounds before, after; };
    inline static uint64_t sPendingMoves = 0;
    inline static Stamp sStamp{};
    inline static uint64_t sCursor = 0;
    static std::array<Event, CAPACITY> sEvents;
};
inline std::array<LLShadowCasterMembership::Event, LLShadowCasterMembership::CAPACITY> LLShadowCasterMembership::sEvents{};
#endif
