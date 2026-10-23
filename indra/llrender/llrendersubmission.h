/** Scoped main-thread draw observations. Does not retain render resources. */
#ifndef LL_LLRENDERSUBMISSION_H
#define LL_LLRENDERSUBMISSION_H
#include "llrendercontentrevision.h"
#include <array>
class LLRenderSubmission
{
public:
    static bool observing() { return sCallback != nullptr; }
    using Callback = void (*)(void*, LLRenderContentRevision::Watch, const std::array<unsigned, 6>&);
    class Scope
    {
        Callback previous;
        void* previousContext;
    public:
        Scope(Callback callback, void* context) : previous(sCallback), previousContext(sContext)
        { sCallback = callback; sContext = context; }
        ~Scope() { sCallback = previous; sContext = previousContext; }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };
    static void submit(const LLRenderContentRevision& resource, unsigned mode, unsigned start,
        unsigned end, unsigned count, unsigned offset, unsigned indexType)
    {
        if (sCallback && count) sCallback(sContext, resource.watch(), {mode, start, end, count, offset, indexType});
    }
private:
    inline static thread_local Callback sCallback = nullptr;
    inline static thread_local void* sContext = nullptr;
};
#endif
