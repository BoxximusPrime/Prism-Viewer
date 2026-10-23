/** Render-resource observations; raw external GL writes require separate coverage. */
#ifndef LL_LLRENDERCONTENTREVISION_H
#define LL_LLRENDERCONTENTREVISION_H
#include <atomic>
#include <cstdint>
#include <memory>
class LLRenderContentRevision
{
    inline static std::atomic<std::uint64_t> sEpoch{0};
    std::shared_ptr<std::atomic<std::uint64_t>> mRevision =
        std::make_shared<std::atomic<std::uint64_t>>(++sEpoch);
public:
    struct Watch
    {
        std::weak_ptr<std::atomic<std::uint64_t>> state;
        std::uint64_t revision = 0;
        bool changed() const
        {
            auto current = state.lock();
            return !current || current->load() != revision;
        }
        Watch refreshed() const
        {
            auto current = state.lock();
            return {state, current ? current->load() : 0};
        }
    };
    LLRenderContentRevision() = default;
    ~LLRenderContentRevision() { mRevision.reset(); ++sEpoch; }
    LLRenderContentRevision(const LLRenderContentRevision&) = delete;
    LLRenderContentRevision& operator=(const LLRenderContentRevision&) = delete;
    Watch watch() const { return {mRevision, get()}; }
    void changed() { mRevision->store(++sEpoch); }
    std::uint64_t get() const { return mRevision->load(); }
    static std::uint64_t epoch() { return sEpoch.load(); }
};
#endif
