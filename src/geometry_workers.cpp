#include "geometry_workers.h"
#include "io_counters.h"
#include <stdexcept>

namespace prism::world {
GeometryWorkers::GeometryWorkers(unsigned count) {
    if(!count || count>8) throw std::invalid_argument("invalid geometry worker count");
    for(unsigned i=0;i<count;++i) threads_.emplace_back([this](std::stop_token stop) {
        counters::name_thread("Geometry");
        for(;;) {
            std::function<void()> job;
            std::stop_token batch_stop;
            {
                std::unique_lock lock(mutex_);
                if(!changed_.wait(lock,stop,[&]{return !jobs_.empty();})) return;
                job=std::move(jobs_.front());jobs_.pop_front();batch_stop=batch_stop_;
            }
            try {if(!batch_stop.stop_requested()) job();}
            catch(...) {std::lock_guard lock(mutex_);if(!error_) error_=std::current_exception();}
            job={};
            {std::lock_guard lock(mutex_);--remaining_;changed_.notify_all();}
        }
    });
}
GeometryWorkers::~GeometryWorkers() {
    for(auto& thread:threads_) thread.request_stop();
    changed_.notify_all();threads_.clear();
}
void GeometryWorkers::run(std::vector<std::function<void()>> jobs,std::stop_token stop) {
    if(jobs.size()>8) throw std::invalid_argument("geometry batch exceeds bound");
    // Most batches while a region loads have nothing to build or one shape: waking the workers and waiting for them
    // then cost more than the work (a fifth of the world worker's time, sampled).
    if(jobs.empty()) return;
    if(jobs.size()==1) {if(!stop.stop_requested()) jobs.front()();return;}
    std::unique_lock lock(mutex_);
    if(remaining_) throw std::logic_error("concurrent geometry coordinator");
    error_={};batch_stop_=stop;remaining_=jobs.size();
    for(auto& job:jobs) jobs_.push_back(std::move(job));
    changed_.notify_all();
    // Captured inputs must stay alive until even cancelled jobs have exited.
    changed_.wait(lock,[&]{return remaining_==0;});
    if(error_) std::rethrow_exception(error_);
}
}
