#pragma once
// Worker threads for the short parallel passes inside one frame's draw: several a frame, each a
// few hundred microseconds of work over the scene's instances, with the caller taking part.
//
// avatar::Pool, which these passes ran on until 2026-11-21, ends a batch only when every worker
// has woken and reported, so each pass cost the slowest worker's wake-up even when the work was
// already done: about 0.25 ms a pass, six passes a frame, on a render thread that limits the frame
// (sampled in a crowd: the scan for changed instances, 30,000 comparisons, took 0.3 ms). Here a
// batch ends when its chunks are done, whoever ran them. A worker that wakes late finds nothing
// and waits again, and a worker that has just finished watches for the next batch for a moment
// before it sleeps, because the passes of one draw follow each other closely.
#include "io_counters.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <immintrin.h>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace prism {
class ForkJoin {
public:
    ForkJoin(unsigned workers,const char* name) {
        threads_.reserve(workers);
        try {
            for(unsigned i=0;i<workers;++i)threads_.emplace_back([this,name] {counters::name_thread(name);work();});
        } catch(...) {stop();throw;}
    }
    ~ForkJoin() {stop();}
    ForkJoin(const ForkJoin&)=delete;
    ForkJoin& operator=(const ForkJoin&)=delete;
    // Starts fn(chunk) for every chunk in [0,chunks) on the workers. fn must stay alive until
    // finish(), which must follow before the next begin(); chunks may only write what is their own.
    template<class F> void begin(unsigned chunks,const F& fn) {
        batch_.run=[](const void* p,unsigned chunk) {(*static_cast<const F*>(p))(chunk);};
        batch_.fn=&fn;batch_.chunks=chunks;batch_.next.store(0);batch_.done.store(0);batch_.error=nullptr;
        current_.store(&batch_);
        generation_.fetch_add(1);
        // A worker about to sleep counts itself first and then sleeps only if the generation is still the one it saw.
        if(sleepers_.load())generation_.notify_all();
    }
    // Runs chunks nobody has taken on the caller, waits for those in flight, and rethrows the first
    // exception a chunk threw.
    void finish() {
        take(batch_);
        for(unsigned spins=0;batch_.done.load()!=batch_.chunks;++spins)relax(spins);
        // No worker may still hold the batch when the caller's fn goes away: a worker counts itself
        // in before it reads the pointer, so once the pointer is gone and the count is zero none does.
        current_.store(nullptr);
        for(unsigned spins=0;inside_.load();++spins)relax(spins);
        if(batch_.error)std::rethrow_exception(std::exchange(batch_.error,nullptr));
    }
    template<class F> void run(unsigned chunks,const F& fn) {begin(chunks,fn);finish();}
    // The workers one step above normal priority, from their next batch on.
    void set_raised(bool raised) {raised_.store(raised);}
private:
    using Clock=std::chrono::steady_clock;
    struct Batch {
        void (*run)(const void*,unsigned)=nullptr;
        const void* fn=nullptr;
        unsigned chunks=0;
        std::exception_ptr error;
        alignas(64) std::atomic<unsigned> next{0};
        alignas(64) std::atomic<unsigned> done{0};
    };
    // How long a worker watches for the next batch before it sleeps: longer than the gaps between
    // the passes that follow each other in a draw, short beside a frame.
    static constexpr std::chrono::microseconds watch{200};
    static void relax(unsigned spins) {if(spins<4096)_mm_pause();else std::this_thread::yield();}
    void take(Batch& batch) {
        for(;;) {
            const auto chunk=batch.next.fetch_add(1);
            if(chunk>=batch.chunks)return;
            try {batch.run(batch.fn,chunk);}
            catch(...) {std::lock_guard lock(error_mutex_);if(!batch.error)batch.error=std::current_exception();}
            batch.done.fetch_add(1);
        }
    }
    void work() {
        std::uint32_t seen=0;bool raised=false;
        for(;;) {
            auto generation=generation_.load();
            if(generation==seen) {
                const auto until=Clock::now()+watch;
                do {
                    for(unsigned i=0;i<32;++i)_mm_pause();
                    generation=generation_.load();
                } while(generation==seen && Clock::now()<until);
                if(generation==seen) {
                    sleepers_.fetch_add(1);generation_.wait(seen);sleepers_.fetch_sub(1);
                    continue;
                }
            }
            seen=generation;
            if(stopping_.load())return;
            if(const bool want=raised_.load();want!=raised) {counters::raise_thread(want);raised=want;}
            inside_.fetch_add(1);
            if(auto* batch=current_.load())take(*batch);
            inside_.fetch_sub(1);
        }
    }
    void stop() {
        stopping_.store(true);generation_.fetch_add(1);generation_.notify_all();
        for(auto& thread:threads_)thread.join();
        threads_.clear();
    }
    std::vector<std::thread> threads_;
    Batch batch_;
    std::mutex error_mutex_;
    std::atomic<Batch*> current_{nullptr};
    alignas(64) std::atomic<std::uint32_t> generation_{0};
    alignas(64) std::atomic<unsigned> inside_{0};
    std::atomic<unsigned> sleepers_{0};
    std::atomic<bool> stopping_{false},raised_{false};
};
}
