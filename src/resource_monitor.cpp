#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include "resource_monitor.h"
#include "memory_budget.h"
#include "io_counters.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace prism {
namespace monitor {
namespace {
std::uint64_t ticks(const FILETIME& t) {return (std::uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;}

Subsystem thread_subsystem(const std::string& name) {
    static const std::pair<const char*,Subsystem> table[]{
        {"Application",sub_other},{"Render",sub_rendering},{"Draw workers",sub_rendering},{"GPU uploads",sub_rendering},{"Deferred release",sub_rendering},
        {"Scene copy",sub_rendering},{"World",sub_scene},{"Scene streaming",sub_scene},{"Geometry",sub_scene},{"Snapshot workers",sub_scene},
        {"Avatar frame",sub_avatars},{"Avatar workers",sub_avatars},{"Avatar preparation",sub_avatars},{"Avatar outfits",sub_avatars},
        {"Layer composites",sub_avatars},{"Asset fetch",sub_assets},{"Asset decode",sub_assets},{"Asset maintenance",sub_assets},
        {"Legacy assets",sub_assets},{"Session",sub_network},{"Sounds",sub_audio}};
    for(const auto& [prefix,subsystem]:table)if(name==prefix)return subsystem;
    return name.empty() ? sub_driver : sub_other;
}

Frame frame_parts(const Metrics& m) {
    Frame f;
    const auto clamp=[](double v){return float(std::max(0.,v));};
    f.interval=float(m.interval_ms);
    auto& c=f.cpu;
    c[cpu_session]=clamp(m.ui_session_ms);
    c[cpu_scene]=clamp(m.world_update_ms+std::max(0.,m.overlap_scene_ms-m.overlap_avatar_wait_ms)+m.app_lighting_ms+m.particles_ms+m.overlap_particles_ms+m.instance_gather_wait_ms);
    c[cpu_avatars]=clamp(m.app_avatar_ms+m.app_view_ms);
    const double culling=std::min(m.record_ms,m.lighting_prepare_ms+m.draw_prepare_ms+m.occlusion_ms+m.sort_ms+m.indirect_prepare_ms+m.visibility_prepare_ms);
    c[cpu_culling]=clamp(culling);
    c[cpu_interface]=clamp(m.ui_update_ms-m.ui_session_ms+m.ui_record_ms);
    c[cpu_encoding]=clamp(m.record_ms-culling-m.ui_record_ms+m.submit_ms+m.completion_ms);
    c[cpu_other]=clamp(m.loop_pump_ms+m.loop_tail_ms+m.app_status_ms+m.app_build_ms+m.capture_collect_ms);
    float work=0;for(unsigned i=0;i<cpu_waiting;++i)work+=c[i];
    // Present (vertical sync, the frame limit), the frame slot and the avatar thread are waits; so is whatever the
    // interval holds beyond the work.
    const float waits=clamp(m.present_ms+m.wait_ms+m.loop_avatar_wait_ms+m.overlap_avatar_wait_ms);
    c[cpu_waiting]=std::max(waits,f.interval-work);
    f.work=work;
    f.gpu_wait=clamp(m.wait_ms);f.present=clamp(m.present_ms);f.vsync=m.sync_interval!=0;f.render_thread=m.overlap_ms>0;
    if(m.gpu_ms>0) {
        f.gpu_valid=true;f.gpu=float(m.gpu_ms);
        const auto stage=[&](GpuStage s){return (m.gpu_stages_valid>>s)&1u ? float(m.gpu_stages[s]) : 0.f;};
        auto& g=f.gpu_parts;
        g[gpu_shadows]=stage(shadow_depth)+stage(projector_shadow_depth);
        g[gpu_sky]=stage(physical_sky)+stage(cloud_march)+stage(cloud_reflection);
        g[gpu_water]=stage(water_simulation)+stage(water_surface)+stage(water_reflection);
        g[gpu_objects]=stage(opaque)+stage(visibility)+stage(skin_palette_expand)+stage(light_culling)+stage(impostor_capture)+stage(skin_diffusion);
        g[gpu_probes]=stage(graphics_uploads)+stage(probe_capture)+stage(probe_filter);
        g[gpu_transparent]=stage(transparent);
        g[gpu_effects]=stage(tone_map)+stage(taa_resolve)+stage(ambient_occlusion)+stage(contact_shadows)+stage(volumetric_fog)+stage(screen_space_gi)+stage(screen_space_reflections);
        g[gpu_interface]=stage(ui_copy)+(m.ui_gpu_sampled ? float(m.ui_gpu_ms) : 0.f);
        float known=0;for(unsigned i=0;i<gpu_other;++i)known+=g[i];
        g[gpu_other]=std::max(0.f,f.gpu-known);
    }
    return f;
}
float percentile(std::vector<float>& values,double fraction) {
    if(values.empty())return 0;
    const auto at=std::min(values.size()-1,std::size_t(fraction*double(values.size()-1)+.5));
    std::nth_element(values.begin(),values.begin()+std::ptrdiff_t(at),values.end());
    return values[at];
}
}

ResourceMonitor& ResourceMonitor::instance() {static ResourceMonitor monitor;return monitor;}
ResourceMonitor::ResourceMonitor() {
    SYSTEM_INFO info{};GetSystemInfo(&info);cores_=std::max(1ul,info.dwNumberOfProcessors);
}
ResourceMonitor::~ResourceMonitor() {set_active(false);}

void ResourceMonitor::set_active(bool active) {
    if(active==active_.load())return;
    if(!active) {
        active_=false;
        if(thread_.joinable()) {thread_.request_stop();wake_.notify_all();thread_.join();}
        return;
    }
    {
        std::lock_guard lock(mutex_);
        samples_.clear();threads_.clear();frames_.clear();pending_.clear();have_latest_=false;frame_count_=0;
    }
    thread_states_.clear();process_time_=system_idle_=system_total_=0;io_={};region_serial_=0;region_at_={};
    active_=true;
    thread_=std::jthread([this](std::stop_token stop){counters::name_thread("Resource monitor");run(stop);});
}

void ResourceMonitor::add(const Metrics& m) {
    if(!active())return;
    const auto frame=frame_parts(m);
    std::lock_guard lock(mutex_);
    pending_.push_back(frame);
    frames_.push_back(frame);if(frames_.size()>frame_history)frames_.pop_front();
    // Video memory and the caches' budget are read about once a second (Renderer::draw); keep the last reading.
    const auto usage=latest_.video_usage,budget=latest_.video_budget,shared=latest_.video_shared_usage_bytes;
    const auto managed=latest_.ram_managed_bytes,managed_budget=latest_.ram_budget_bytes;
    const bool had=have_latest_;
    ++frame_count_;latest_=m;have_latest_=true;
    if(had && !m.video_sampled) {latest_.video_usage=usage;latest_.video_budget=budget;}
    if(had && !m.video_shared_sampled)latest_.video_shared_usage_bytes=shared;
    if(had && !m.process_memory_sampled) {latest_.ram_managed_bytes=managed;latest_.ram_budget_bytes=managed_budget;}
}

void ResourceMonitor::copy(std::deque<Sample>& samples,std::vector<ThreadGroup>& threads) const {
    std::lock_guard lock(mutex_);samples=samples_;threads=threads_;
}

std::uint64_t ResourceMonitor::take_frames(std::uint64_t since,std::deque<Frame>& out) const {
    std::lock_guard lock(mutex_);
    if(since>frame_count_)since=0; // restarted
    const auto fresh=std::min<std::uint64_t>(frame_count_-since,frames_.size());
    for(auto it=frames_.end()-std::ptrdiff_t(fresh);it!=frames_.end();++it)out.push_back(*it);
    while(out.size()>frame_history)out.pop_front();
    return frame_count_;
}

void ResourceMonitor::run(std::stop_token stop) {
    using Clock=std::chrono::steady_clock;
    started_=Clock::now();auto last=started_;
    take_sample(0,0); // primes the running totals; the first real sample follows
    {std::lock_guard lock(mutex_);samples_.clear();}
    std::mutex wait_mutex;
    while(!stop.stop_requested()) {
        {std::unique_lock lock(wait_mutex);wake_.wait_for(lock,stop,period,[&]{return false;});}
        if(stop.stop_requested())break;
        const auto now=Clock::now();
        take_sample(std::chrono::duration<double>(now-last).count(),std::chrono::duration<double>(now-started_).count());
        last=now;
    }
}

void ResourceMonitor::take_sample(double elapsed,double time) {
    Sample s;s.time=time;
    std::vector<Frame> frames;Metrics m;bool have=false;
    {std::lock_guard lock(mutex_);frames.swap(pending_);have=have_latest_;if(have)m=latest_;}
    // Frames.
    s.frames=unsigned(frames.size());
    if(!frames.empty()) {
        std::vector<float> intervals;intervals.reserve(frames.size());
        double total=0,work=0,gpu=0,wait=0,present=0;unsigned gpu_frames=0,vsync=0,overlapped=0;
        for(const auto& f:frames) {
            intervals.push_back(f.interval);total+=f.interval;work+=f.work;wait+=f.gpu_wait;present+=f.present;vsync+=f.vsync;overlapped+=f.render_thread;
            for(unsigned i=0;i<cpu_part_count;++i)s.cpu[i]+=f.cpu[i];
            if(f.gpu_valid) {++gpu_frames;gpu+=f.gpu;for(unsigned i=0;i<gpu_part_count;++i)s.gpu[i]+=f.gpu_parts[i];}
        }
        const float n=float(frames.size());
        for(auto& v:s.cpu)v/=n;
        s.work_ms=float(work/n);s.gpu_wait_ms=float(wait/n);s.present_ms=float(present/n);
        s.vsync=2*vsync>frames.size();s.render_thread=2*overlapped>frames.size();
        if(gpu_frames) {s.gpu_valid=true;s.gpu_ms=float(gpu/gpu_frames);for(auto& v:s.gpu)v/=float(gpu_frames);}
        s.frame_max_ms=*std::max_element(intervals.begin(),intervals.end());
        s.frame_low_ms=percentile(intervals,.99);
        s.frame_ms=percentile(intervals,.5);
        for(const auto v:intervals)s.stutters+=v>2.f*s.frame_ms && v>8.f;
        s.fps=total>0 ? float(1000.*n/total) : 0.f;
    }
    // Processor: the process, the machine, and each thread.
    FILETIME creation,exit,kernel,user,idle,system_kernel,system_user;
    if(GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user)) {
        const auto t=ticks(kernel)+ticks(user);
        if(process_time_ && elapsed>0)s.cores=float(double(t-process_time_)/(elapsed*1e7));
        process_time_=t;
    }
    if(GetSystemTimes(&idle,&system_kernel,&system_user)) {
        const auto total=ticks(system_kernel)+ticks(system_user),idle_ticks=ticks(idle); // kernel includes idle
        if(system_total_ && total>system_total_)s.machine_percent=float(100.*(1.-double(idle_ticks-system_idle_)/double(total-system_total_)));
        system_total_=total;system_idle_=idle_ticks;
    }
    s.process_percent=100.f*s.cores/float(cores_);
    std::vector<ThreadGroup> groups;
    float application_cores=0;
    {
        for(auto& [id,state]:thread_states_)state.seen=false;
        const auto pid=GetCurrentProcessId();
        const HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        if(snapshot!=INVALID_HANDLE_VALUE) {
            THREADENTRY32 entry{};entry.dwSize=sizeof(entry);
            for(bool more=Thread32First(snapshot,&entry);more;more=Thread32Next(snapshot,&entry)) {
                if(entry.th32OwnerProcessID!=pid)continue;
                const HANDLE thread=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ThreadID);
                if(!thread)continue;
                auto& state=thread_states_[entry.th32ThreadID];
                float cores=0;
                if(GetThreadTimes(thread,&creation,&exit,&kernel,&user)) {
                    const auto t=ticks(kernel)+ticks(user);
                    if(state.time && elapsed>0 && t>=state.time)cores=float(double(t-state.time)/(elapsed*1e7));
                    state.time=t;
                }
                PWSTR description=nullptr;
                if(SUCCEEDED(GetThreadDescription(thread,&description)) && description) {
                    std::string name;for(const wchar_t* c=description;*c;++c)name+=*c<128 ? char(*c) : '?';
                    state.name=std::move(name);LocalFree(description);
                }
                CloseHandle(thread);state.seen=true;
                auto found=std::find_if(groups.begin(),groups.end(),[&](const ThreadGroup& g){return g.name==state.name;});
                if(found==groups.end()) {groups.push_back({state.name,thread_subsystem(state.name),0,0});found=groups.end()-1;}
                ++found->count;found->cores+=cores;
                if(state.name=="Application")application_cores+=cores;
            }
            CloseHandle(snapshot);
        }
        std::erase_if(thread_states_,[](const auto& entry){return !entry.second.seen;});
    }
    for(auto& g:groups)if(g.name.empty())g.name="Unnamed (driver, system)";
    std::sort(groups.begin(),groups.end(),[](const ThreadGroup& a,const ThreadGroup& b){return a.cores!=b.cores ? a.cores>b.cores : a.name<b.name;});
    for(const auto& g:groups)if(g.name!="Application")s.subsystem_cores[g.subsystem]+=g.cores;
    // The application thread's time goes to the subsystems by what its frames did.
    {
        const std::pair<CpuPart,Subsystem> parts[]{{cpu_session,sub_network},{cpu_scene,sub_scene},{cpu_avatars,sub_avatars},{cpu_culling,sub_rendering},
            {cpu_encoding,sub_rendering},{cpu_interface,sub_interface},{cpu_other,sub_other}};
        float busy=0;for(const auto& [part,sub]:parts)busy+=s.cpu[part];
        for(const auto& [part,sub]:parts) {
            s.subsystem_frame_ms[sub]+=s.cpu[part];
            s.subsystem_cores[sub]+=busy>0 ? application_cores*s.cpu[part]/busy : 0.f;
        }
        if(busy<=0)s.subsystem_cores[sub_other]+=application_cores;
        for(unsigned i=0;i<gpu_part_count;++i)s.subsystem_gpu_ms[i==gpu_interface ? sub_interface : sub_rendering]+=s.gpu[i];
    }
    // Memory.
    PROCESS_MEMORY_COUNTERS_EX process{};process.cb=sizeof(process);
    if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),sizeof(process))) {
        s.private_bytes=process.PrivateUsage;s.working_set=process.WorkingSetSize;
    }
    MEMORYSTATUSEX ram{};ram.dwLength=sizeof(ram);
    if(GlobalMemoryStatusEx(&ram)) {s.ram_total=ram.ullTotalPhys;s.ram_available=ram.ullAvailPhys;}
    if(prism::memory::simulated_ram()) {const auto host=prism::memory::status().host;s.ram_total=host.physical;s.ram_available=host.available;}
    if(have) {
        s.managed=m.ram_managed_bytes;s.managed_budget=m.ram_budget_bytes;
        s.vram=m.video_usage;s.vram_budget=m.video_budget;s.vram_shared=m.video_shared_usage_bytes;
        s.video[video_textures]=m.texture_live_bytes+m.texture_retired_bytes;
        s.video[video_geometry]=m.mesh_bytes+m.skin_weight_bytes;
        s.video[video_shadows]=m.shadow_map_bytes+m.projector_shadow_atlas_bytes;
        s.video[video_targets]=m.hdr_scene_bytes+m.ui_scene_bytes+m.ui_blur_bytes+m.transparency_bytes;
        std::uint64_t known=0;for(unsigned i=0;i<video_other;++i)known+=s.video[i];
        s.video[video_other]=s.vram>known ? s.vram-known : 0;
        s.avatars=m.avatars;s.instances=m.instances;s.visible_instances=m.main_visible_instances;s.occluded=m.occlusion_culled_instances;
        s.draws=m.draws ? m.draws : m.main_direct_draws+m.indirect_candidates;s.triangles=m.candidate_triangles;
        for(const auto draws:m.shadow_draws)s.shadow_draws+=draws;
        s.meshes=m.mesh_count;s.lights=m.selected_lights;s.particles=m.particle_vertices/4;s.pending=m.pending_resources;s.failed=m.failed_resources;
        s.probes=m.ready_probes;s.fetch_queued=m.fetch_queued;s.decode_queued=m.decode_queued;s.texture_pending_bytes=m.texture_pending_bytes;
    }
    // Network and disk, from the running totals.
    {
        auto& io=counters::io;
        const std::array<std::uint64_t,12> now{io.udp_in.load(),io.udp_out.load(),io.udp_packets_in.load(),io.udp_packets_out.load(),io.udp_resent.load(),
            io.http_in.load(),io.http_out.load(),io.http_requests.load(),io.disk_read.load(),io.disk_write.load(),0,0};
        if(elapsed>0) {
            const auto rate=[&](unsigned i){return float(double(now[i]-io_[i])/elapsed);};
            s.udp_in_kbps=rate(0)*8.f/1000.f;s.udp_out_kbps=rate(1)*8.f/1000.f;s.packets_in=rate(2);s.packets_out=rate(3);s.resent=rate(4);
            s.http_in_kbps=rate(5)*8.f/1000.f;s.http_out_kbps=rate(6)*8.f/1000.f;s.http_requests=rate(7);
            s.disk_read_kBps=rate(8)/1000.f;s.disk_write_kBps=rate(9)/1000.f;
            s.loss_percent=s.packets_out>0 ? std::min(100.f,100.f*s.resent/s.packets_out) : 0.f;
        }
        io_=now;
        s.ping_ms=io.ping_ms.load();s.cache_bytes=io.cache_bytes.load();s.cache_limit=io.cache_limit.load();
    }
    {
        std::lock_guard lock(counters::region_mutex);
        const auto& r=counters::region;
        if(r.serial) {
            if(r.serial!=region_serial_) {region_serial_=r.serial;region_at_=std::chrono::steady_clock::now();}
            s.region=r.stats;s.region_present=r.present|(std::uint64_t(r.present_high)<<32);s.object_capacity=r.object_capacity;
            s.region_age=float(std::chrono::duration<double>(std::chrono::steady_clock::now()-region_at_).count());
        }
    }
    std::lock_guard lock(mutex_);
    samples_.push_back(s);if(samples_.size()>history)samples_.pop_front();
    threads_=std::move(groups);
    serial_.fetch_add(1,std::memory_order_release);
}
}
}
