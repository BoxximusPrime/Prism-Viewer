#pragma once
#include <condition_variable>
#include "io_counters.h"
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <vector>

namespace prism {
// Destroys objects on a background thread. Releasing a GPU resource (a D3D12
// committed texture or buffer) costs a few hundred microseconds, and streaming
// retires dozens per frame; doing that on the render thread caused frame spikes.
// Objects must be safe to destroy off the owning thread and must be gone before
// what they depend on (the device): call drain() first, or destroy this first.
class DeferredRelease {
public:
    DeferredRelease() : worker_([this](std::stop_token stop) { counters::name_thread("Deferred release"); run(stop); }) {}
    DeferredRelease(const DeferredRelease&)=delete;
    DeferredRelease& operator=(const DeferredRelease&)=delete;
    ~DeferredRelease() { drain(); }
    // Takes ownership; the object's destructor runs on the worker.
    template<class T> void release(T&& value) {
        std::shared_ptr<void> holder=std::make_shared<std::decay_t<T>>(std::forward<T>(value));
        { std::lock_guard lock(mutex_); items_.push_back(std::move(holder)); }
        changed_.notify_one();
    }
    // Blocks until everything handed over so far is destroyed.
    void drain() {
        std::unique_lock lock(mutex_);
        idle_.wait(lock,[&] { return items_.empty() && !busy_; });
    }
private:
    void run(std::stop_token stop) {
        std::unique_lock lock(mutex_);
        for (;;) {
            if (!changed_.wait(lock,stop,[&] { return !items_.empty(); })) return;
            std::vector<std::shared_ptr<void>> batch; batch.swap(items_); busy_=true;
            lock.unlock(); batch.clear(); lock.lock();
            busy_=false; idle_.notify_all();
        }
    }
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::condition_variable idle_;
    std::vector<std::shared_ptr<void>> items_;
    bool busy_=false;
    std::jthread worker_; // last: joined before the queue is destroyed
};
}
