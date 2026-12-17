#include "avatar.h"
#include "io_counters.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace prism::avatar {
namespace {
using namespace DirectX;
using Clock = std::chrono::steady_clock;
void check(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
double ms(Clock::time_point a,Clock::time_point b) { return std::chrono::duration<double,std::milli>(b-a).count(); }
bool finite(float value) { return std::isfinite(value); }

void add_section(Rig& rig, const std::string& name, unsigned binding, unsigned anchor,
                 unsigned rings, unsigned segments, float radius, float height, float base)
{
    check(binding < rig.bindings.size() && anchor < rig.joints.size() && rings >= 2 && rings <= 64 &&
          segments >= 6 && segments <= 64 && finite(radius) && finite(height) && finite(base) && radius > 0 && height > 0,
          "invalid rig section");
    Section section{name,binding,anchor,static_cast<unsigned>(rig.indices.size()),0};
    const auto first = std::uint32_t(rig.vertices.size());
    for (unsigned y = 0; y <= rings; ++y) {
        const float t = float(y)/rings;
        for (unsigned x = 0; x <= segments; ++x) {
            const float angle = 2.f*std::numbers::pi_v<float>*float(x)/segments;
            const XMFLOAT3 normal{std::cos(angle),0,std::sin(angle)};
            Vertex vertex;
            vertex.position = {radius*normal.x,base+t*height,radius*normal.z};
            vertex.normal = normal;
            const float joint_position = std::clamp(vertex.position.y/.18f,0.f,14.999f);
            const unsigned first_joint = unsigned(joint_position);
            const auto& map = rig.bindings[binding].joints;
            const auto first = std::find(map.begin(),map.begin()+rig.joints.size(),first_joint);
            const auto second = std::find(map.begin(),map.begin()+rig.joints.size(),first_joint+1);
            check(first != map.begin()+rig.joints.size() && second != map.begin()+rig.joints.size(),"binding misses an influence");
            vertex.joints = {unsigned(first-map.begin()),unsigned(second-map.begin()),0,0};
            const float fraction = joint_position-float(first_joint);
            vertex.weights = {1.f-fraction,fraction,0,0};
            vertex.binding = binding;
            rig.vertices.push_back(vertex);
        }
    }
    for (unsigned y = 0; y < rings; ++y) for (unsigned x = 0; x < segments; ++x) {
        const std::uint32_t a = first + y*(segments+1)+x, b = a+segments+1;
        rig.indices.insert(rig.indices.end(),{a,b,a+1,a+1,b,b+1});
    }
    section.index_count = static_cast<unsigned>(rig.indices.size()) - section.first_index;
    rig.sections.push_back(section);
}
}

Rig load_rig(const std::filesystem::path& path)
{
    check(std::filesystem::file_size(path) <= 16384,"rig fixture exceeds size limit");
    std::ifstream file(path,std::ios::binary);
    check(bool(file),"cannot open rig fixture");
    std::string contents(16385,'\0');
    file.read(contents.data(),contents.size());
    const auto size = file.gcount();
    check(size <= 16384 && (file.eof() || !file.fail()),"invalid rig fixture read");
    contents.resize(static_cast<std::size_t>(size));
    std::istringstream input(std::move(contents));
    Rig rig;
    std::vector<XMFLOAT4X4> rest;
    std::string line;
    bool header = false, joints_done = false, bindings_done = false;
    while (std::getline(input,line)) {
        check(line.size() <= 512,"rig line exceeds size limit");
        std::istringstream fields(line);
        std::string kind;
        if (!(fields >> kind) || kind[0] == '#') continue;
        if (!header) {
            int version;
            check(kind == "PRISM_RIG" && bool(fields >> version) && version == 1,"invalid rig header");
            header = true;
        } else if (kind == "joint") {
            Joint joint{};
            check(!joints_done && rig.joints.size() < max_joints && bool(fields >> joint.parent >> joint.offset.x >> joint.offset.y >> joint.offset.z) &&
                  finite(joint.offset.x) && finite(joint.offset.y) && finite(joint.offset.z) &&
                  ((rig.joints.empty() && joint.parent == -1) || (joint.parent >= 0 && std::size_t(joint.parent) < rig.joints.size())),
                  "invalid joint hierarchy");
            const XMMATRIX parent = joint.parent < 0 ? XMMatrixIdentity() : XMLoadFloat4x4(&rest[joint.parent]);
            XMFLOAT4X4 transform;
            XMStoreFloat4x4(&transform,XMMatrixTranslation(joint.offset.x,joint.offset.y,joint.offset.z)*parent);
            rig.joints.push_back(joint);
            rest.push_back(transform);
        } else if (kind == "binding") {
            joints_done = true;
            Binding binding;
            unsigned multiplier, offset; float bias;
            check(!bindings_done && rig.bindings.size() < max_bindings && rig.joints.size() >= 2 &&
                  bool(fields >> binding.name >> multiplier >> offset >> bias) && finite(bias) &&
                  std::gcd(multiplier,unsigned(rig.joints.size())) == 1,"invalid binding");
            for (unsigned i = 0; i < rig.joints.size(); ++i) {
                const unsigned joint = (i*multiplier+offset) % unsigned(rig.joints.size());
                binding.joints[i] = joint;
                const auto inverse = XMMatrixInverse(nullptr,XMLoadFloat4x4(&rest[joint]));
                XMStoreFloat4x4(&binding.inverse_bind[i],XMMatrixTranslation(bias,0,0)*inverse);
            }
            rig.bindings.push_back(binding);
        } else if (kind == "section") {
            joints_done = bindings_done = true;
            std::string name; unsigned binding,anchor,rings,segments; float radius,height,base;
            check(rig.sections.size() < max_sections && bool(fields >> name >> binding >> anchor >> rings >> segments >> radius >> height >> base),
                  "invalid section declaration");
            add_section(rig,name,binding,anchor,rings,segments,radius,height,base);
        } else throw std::runtime_error("unknown rig entry");
    }
    check(header && rig.joints.size() == max_joints && rig.bindings.size() == max_bindings && rig.sections.size() >= 3,
          "incomplete rig fixture");
    for (const auto& v : rig.vertices) {
        float sum = 0;
        for (unsigned i = 0; i < 4; ++i) {
            check(v.joints[i] < rig.joints.size() && finite(v.weights[i]) && v.weights[i] >= 0,"invalid vertex influence");
            sum += v.weights[i];
        }
        check(std::abs(sum-1.f) < .00001f && v.binding < rig.bindings.size(),"invalid vertex weights");
        for (unsigned i = 0; i < 4; ++i) if (v.weights[i] > 0) {
            auto& bounds = rig.joint_bounds[v.binding*max_joints+v.joints[i]];
            if (!bounds.valid) { bounds.minimum = bounds.maximum = v.position; bounds.valid = true; }
            else {
                bounds.minimum.x = std::min(bounds.minimum.x,v.position.x); bounds.maximum.x = std::max(bounds.maximum.x,v.position.x);
                bounds.minimum.y = std::min(bounds.minimum.y,v.position.y); bounds.maximum.y = std::max(bounds.maximum.y,v.position.y);
                bounds.minimum.z = std::min(bounds.minimum.z,v.position.z); bounds.maximum.z = std::max(bounds.maximum.z,v.position.z);
            }
        }
    }
    for (auto index : rig.indices) check(index < rig.vertices.size(),"invalid rig index");
    return rig;
}

void evaluate(const Rig& rig, const Input& input, Pose& output)
{
    output.id = input.id;
    output.generation = input.generation;
    for (unsigned i = 0; i < rig.joints.size(); ++i) {
        const auto& joint = rig.joints[i];
        const float angle = std::sin(input.phase + float(i)*.37f + float(input.variant)*.13f) * (.025f + .003f*(i%5));
        const XMMATRIX parent = joint.parent < 0 ? XMMatrixIdentity() : XMLoadFloat4x4(&output.global[joint.parent]);
        XMStoreFloat4x4(&output.global[i],XMMatrixRotationZ(angle)*XMMatrixTranslation(joint.offset.x,joint.offset.y,joint.offset.z)*parent);
    }
    for (unsigned b = 0; b < rig.bindings.size(); ++b) for (unsigned i = 0; i < rig.joints.size(); ++i) {
        const auto& binding = rig.bindings[b];
        XMStoreFloat4x4(&output.palette[b*max_joints+i],XMLoadFloat4x4(&binding.inverse_bind[i])*XMLoadFloat4x4(&output.global[binding.joints[i]]));
    }
    for (unsigned i = 0; i < rig.sections.size(); ++i) output.attachments[i] = output.global[rig.sections[i].anchor];
    XMVECTOR minimum = XMVectorReplicate(std::numeric_limits<float>::infinity());
    XMVECTOR maximum = XMVectorReplicate(-std::numeric_limits<float>::infinity());
    for (unsigned i = 0; i < rig.joints.size()*rig.bindings.size(); ++i) {
        const auto& bounds = rig.joint_bounds[i];
        if (!bounds.valid) continue;
        const auto matrix = XMLoadFloat4x4(&output.palette[i]);
        for (unsigned corner = 0; corner < 8; ++corner) {
            const auto p = XMVectorSet(corner&1 ? bounds.maximum.x : bounds.minimum.x,
                                       corner&2 ? bounds.maximum.y : bounds.minimum.y,
                                       corner&4 ? bounds.maximum.z : bounds.minimum.z,1.f);
            const auto transformed = XMVector3TransformCoord(p,matrix);
            minimum = XMVectorMin(minimum,transformed);
            maximum = XMVectorMax(maximum,transformed);
        }
    }
    XMStoreFloat3(&output.bounds_min,minimum);
    XMStoreFloat3(&output.bounds_max,maximum);
}

Deformed deform(const Vertex& vertex, const Pose& pose)
{
    XMVECTOR position = XMVectorZero(), normal = XMVectorZero();
    for (unsigned i = 0; i < 4; ++i) if (vertex.weights[i] != 0) {
        const auto matrix = XMLoadFloat4x4(&pose.palette[vertex.binding*max_joints+vertex.joints[i]]);
        position += XMVector3TransformCoord(XMLoadFloat3(&vertex.position),matrix)*vertex.weights[i];
        normal += XMVector3TransformNormal(XMLoadFloat3(&vertex.normal),matrix)*vertex.weights[i];
    }
    Deformed result;
    XMStoreFloat3(&result.position,position);
    XMStoreFloat3(&result.normal,XMVector3Normalize(normal));
    return result;
}

bool publish(const Pose& candidate, std::uint32_t current_id, std::uint32_t current_generation, Pose& destination)
{
    if (candidate.id != current_id || candidate.generation != current_generation) return false;
    destination = candidate;
    return true;
}

struct Pool::State {
    std::mutex mutex;
    std::condition_variable ready, done;
    std::vector<std::thread> threads;
    std::vector<double> worker_ms;
    std::atomic<unsigned> next{0};
    std::span<const Rig> rigs;
    std::span<const Input> inputs;
    std::span<Pose> outputs;
    std::span<const PoseJob> work;
    unsigned jobs = 0, finished = 0,active_workers=0;
    std::uint64_t epoch = 0;
    bool stopping = false, active = false;
    std::stop_source cancel;
    std::exception_ptr error;
    double dispatch_ms = 0;

    WorkStats collect(double waited,double coordinator) {
        WorkStats result{dispatch_ms,waited,std::accumulate(worker_ms.begin(),worker_ms.end(),0.),jobs,coordinator,cancel.stop_requested(),active_workers};
        const auto failure=error;
        active=false;work={};rigs={};inputs={};outputs={};
        if(failure)std::rethrow_exception(failure);
        return result;
    }

    void start(Clock::time_point started) {
        finished=0; next=0; active=true; cancel=std::stop_source{}; error=nullptr;
        std::fill(worker_ms.begin(),worker_ms.end(),0.);
        ++epoch; ready.notify_all(); dispatch_ms=ms(started,Clock::now());
    }
    double execute() {
        double useful=0;
        const auto stop=cancel.get_token();
        while(!stop.stop_requested()) {
            const unsigned job=next.fetch_add(1,std::memory_order_relaxed);
            if(job>=jobs) break;
            const auto start=Clock::now();
            try {
                if(!work.empty()) work[job].run(work[job].state,stop);
                else {
                    const auto first=inputs.size()*job/jobs,last=inputs.size()*(job+1)/jobs;
                    for(auto i=first;i<last && !stop.stop_requested();++i) evaluate(rigs[inputs[i].variant],inputs[i],outputs[i]);
                }
            } catch(...) {
                {std::lock_guard lock(mutex); if(!error) error=std::current_exception();}
                cancel.request_stop();
            }
            useful+=ms(start,Clock::now());
        }
        return useful;
    }
};

Pool::Pool(unsigned workers,const char* name) : state_(std::make_unique<State>())
{
    check(workers >= 1 && workers <= 32,"worker count must be 1..32");
    state_->worker_ms.resize(workers);
    try {
        for(unsigned worker=0;worker<workers;++worker) state_->threads.emplace_back([this,worker,name] {counters::name_thread(name);
            auto& s=*state_; std::uint64_t observed=0;
            for(;;) {
                std::unique_lock lock(s.mutex);
                s.ready.wait(lock,[&]{return s.stopping || s.epoch!=observed;});
                if(s.stopping) return;
                observed=s.epoch;if(worker>=s.active_workers)continue;lock.unlock();
                const auto useful=s.execute();
                lock.lock(); s.worker_ms[worker]=useful;
                if(++s.finished==s.active_workers) s.done.notify_one();
            }
        });
    } catch(...) {
        {std::lock_guard lock(state_->mutex); state_->stopping=true;}
        state_->ready.notify_all();
        for(auto& thread:state_->threads) thread.join();
        throw;
    }
}
Pool::~Pool()
{
    {
        std::lock_guard lock(state_->mutex);
        state_->stopping=true;
    }
    state_->cancel.request_stop(); state_->ready.notify_all();
    for(auto& thread:state_->threads) thread.join();
}

bool Pool::begin(std::span<const Rig> rigs,std::span<const Input> inputs,std::span<Pose> outputs)
{
    check(!inputs.empty() && inputs.size()==outputs.size() && inputs.size()<=64,"invalid pose batch");
    for(const auto& input:inputs) check(input.variant<rigs.size(),"invalid outfit variant");
    const auto start=Clock::now(); std::lock_guard lock(state_->mutex);
    if(state_->active) return false;
    state_->rigs=rigs; state_->inputs=inputs; state_->outputs=outputs; state_->work={};
    state_->jobs=std::min<unsigned>(unsigned(inputs.size()),unsigned(state_->threads.size())*4);
    state_->active_workers=unsigned(state_->threads.size());
    state_->start(start); return true;
}
bool Pool::begin(std::span<const PoseJob> jobs,unsigned active_workers)
{
    check(!jobs.empty() && jobs.size()<=32768,"invalid avatar job count");
    for(const auto& job:jobs) check(job.state && job.run,"invalid avatar job");
    const auto start=Clock::now(); std::lock_guard lock(state_->mutex);
    if(state_->active) return false;
    check(active_workers<=state_->threads.size(),"active worker count exceeds pool");
    state_->active_workers=active_workers ? active_workers : unsigned(state_->threads.size());
    state_->rigs={}; state_->inputs={}; state_->outputs={}; state_->work=jobs;
    state_->jobs=unsigned(jobs.size()); state_->start(start); return true;
}
void Pool::cancel()
{
    std::stop_source stop;
    {std::lock_guard lock(state_->mutex); if(!state_->active) return; stop=state_->cancel;}
    stop.request_stop();
}
WorkStats Pool::wait(bool assist)
{
    const auto start=Clock::now();
    {std::lock_guard lock(state_->mutex); check(state_->active,"no pose batch in flight");}
    const auto coordinator=assist ? state_->execute() : 0.;
    std::unique_lock lock(state_->mutex);
    state_->done.wait(lock,[&]{return state_->finished==state_->active_workers;});
    return state_->collect(ms(start,Clock::now()),coordinator);
}
std::optional<WorkStats> Pool::try_wait() {
    std::unique_lock lock(state_->mutex,std::try_to_lock);
    if(!lock || !state_->active || state_->finished!=state_->active_workers)return {};
    return state_->collect(0,0);
}
}
