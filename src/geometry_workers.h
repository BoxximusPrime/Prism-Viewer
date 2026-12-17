#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace prism::world {
// Called by the world owner. Each bounded batch finishes before world state can
// change, so jobs read immutable inputs and never mutate the world concurrently.
class GeometryWorkers {
public:
    explicit GeometryWorkers(unsigned count=2);
    ~GeometryWorkers();
    void run(std::vector<std::function<void()>> jobs,std::stop_token stop={});
private:
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<std::function<void()>> jobs_;
    std::size_t remaining_=0;
    std::exception_ptr error_;
    std::stop_token batch_stop_;
    std::vector<std::jthread> threads_;
};
}
