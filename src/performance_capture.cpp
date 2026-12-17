#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "performance_capture.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace prism {
using Json = nlohmann::json;
namespace {
void require(bool good, const char* message) { if (!good) throw std::runtime_error(message); }

void write_json(const std::filesystem::path& path, const Json& value) {
    std::ofstream file(path); file.exceptions(std::ios::badbit | std::ios::failbit);
    file << value.dump(2) << '\n'; file.close();
}
Json distribution(std::vector<double> values) {
    if (values.empty()) return nullptr;
    std::sort(values.begin(),values.end());
    const auto at=[&](double p) { return values[std::size_t(std::ceil(p*values.size()))-1]; };
    return {{"samples",values.size()},{"median",(values[(values.size()-1)/2]+values[values.size()/2])/2},
            {"p95",at(.95)},{"p99",at(.99)},{"max",values.back()}};
}
void save(std::filesystem::path directory, Json metadata, std::vector<Metrics> samples) {
    std::sort(samples.begin(),samples.end(),[](const auto& a,const auto& b){return a.frame<b.frame;});
    std::ofstream frames(directory / "frames.csv"); frames.exceptions(std::ios::badbit | std::ios::failbit);
    frames.imbue(std::locale::classic()); frames << std::setprecision(10); write_metrics_header(frames);
    std::map<std::string,std::vector<double>> columns;
    std::vector<const Metrics*> worst;
    std::size_t invalid_gpu=0, excluded=0;
    for (std::size_t i=0;i<samples.size();++i) {
        const auto& m=samples[i]; write_metrics_row(frames,m);
        invalid_gpu += m.gpu_stages_used!=m.gpu_stages_valid;
        // The first interval starts before recording. Screenshot readback contaminates two intervals.
        const bool eligible=i && m.app_timing_valid && !m.capture_frame && !m.interval_after_capture && m.interval_ms>0 && m.present_status==0;
        if (!eligible) ++excluded;
        const auto values=metric_values(m);
        for (const auto& [name,value]:values.items()) {
            if (!value.is_number() || !std::isfinite(value.get<double>())) continue;
            if (name=="frame_interval_ms" && !eligible) continue;
            if (name.ends_with("_ms") && (m.capture_frame || m.interval_after_capture)) continue;
            if (name.ends_with("_ms") || name.ends_with("_bytes")) columns[name].push_back(value.get<double>());
        }
        if (eligible) worst.push_back(&m);
    }
    frames.close();
    Json summary={{"schema",1},{"frames",samples.size()},{"excluded_intervals",excluded},
        {"invalid_gpu_stage_frames",invalid_gpu},{"percentiles","nearest rank; median averages the two middle samples"},
        {"statistics",Json::object()},{"slowest_frames",Json::array()}};
    for (auto& [name,values]:columns) summary["statistics"][name]=distribution(std::move(values));
    std::sort(worst.begin(),worst.end(),[](auto a,auto b){return a->interval_ms>b->interval_ms;});
    for (std::size_t i=0;i<std::min<std::size_t>(10,worst.size());++i) {
        const auto* m=worst[i];
        // An interval ends at this frame's start: its work is primarily in the previous row.
        const auto index=std::size_t(m-samples.data());
        summary["slowest_frames"].push_back({{"interval_ending_frame",m->frame},{"interval_ms",m->interval_ms},
            {"preceding_frame",index ? metric_values(samples[index-1]) : nlohmann::ordered_json(nullptr)}});
    }
    if (!samples.empty()) {
        summary["first_frame"]=samples.front().frame; summary["last_frame"]=samples.back().frame;
        for (const auto* name:{"codec_wait_total_us","codec_work_total_us","fetch_total_us","decode_total_us","fetch_queue_total_us","decode_queue_total_us",
                              "upload_prepare_total_us","upload_submit_total_us","upload_queue_total_us"}) {
            const auto first=metric_values(samples.front())[name].get<std::uint64_t>();
            const auto last=metric_values(samples.back())[name].get<std::uint64_t>();
            summary["worker_counter_deltas_us"][name]=last>=first ? Json(last-first) : Json(nullptr);
        }
    }
    if(!samples.empty()) {
        const auto first=metric_values(samples.front()),last=metric_values(samples.back());
        for(const auto& [key,value]:last.items())if((key.find("_http_")!=std::string::npos && !key.ends_with("_max_us")) ||
            key=="fetch_completed" || key=="decode_completed" || key=="codec_completed") {
            const auto a=first.at(key).get<std::uint64_t>(),b=value.get<std::uint64_t>();
            summary["streaming_counter_deltas"][key]=b>=a ? Json(b-a) : Json(nullptr);
        }
        for(const auto* key:{"material_binding_hits_total","material_binding_misses_total","material_binding_evictions_total",
                             "material_binding_invalidations_total","skin_palettes_prevalidated_total","skin_matrices_validated_total"}) {
            const auto a=first.at(key).get<std::uint64_t>(),b=last.at(key).get<std::uint64_t>();
            summary["renderer_counter_deltas"][key]=b>=a ? Json(b-a) : Json(nullptr);
        }
    }
    metadata["saved_frames"]=samples.size(); metadata["invalid_gpu_stage_frames"]=invalid_gpu;
    metadata["complete"]=!samples.empty() && metadata["expected_frames"]==samples.size() && invalid_gpu==0 && !metadata.value("overflow",false);
    metadata["files"]={"frames.csv","summary.json","manifest.json"};
    write_json(directory / "summary.json",summary);
    write_json(directory / "manifest.json",metadata); // Manifest is the completion marker.
}
}

PerformanceCapture::~PerformanceCapture() { finish(); }
bool PerformanceCapture::start(const std::filesystem::path& root, Json metadata, double seconds, Clock::time_point now) {
    if (busy()) return false;
    try {
        require(std::isfinite(seconds) && seconds>0 && seconds<=300,"Capture duration must be between 0 and 300 seconds");
        samples_.clear(); samples_.reserve(capacity); expected_=0; error_.clear();
        std::filesystem::create_directories(root);
        SYSTEMTIME time{}; GetSystemTime(&time);
        char name[80]; std::snprintf(name,sizeof(name),"%04u%02u%02u-%02u%02u%02u-%03u-%lu",time.wYear,time.wMonth,time.wDay,
                                    time.wHour,time.wMinute,time.wSecond,time.wMilliseconds,GetCurrentProcessId());
        bool created=false;
        for (unsigned i=0;i<1000 && !created;++i) {
            directory_=root / (std::string(name)+"-"+std::to_string(i)); created=std::filesystem::create_directory(directory_);
        }
        require(created,"Cannot create capture directory");
        directory_=std::filesystem::absolute(directory_);
        metadata_=std::move(metadata); metadata_["schema"]=1; metadata_["requested_seconds"]=seconds;
        char timestamp[40];std::snprintf(timestamp,sizeof(timestamp),"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
            time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds);
        metadata_["timestamp_utc"]=timestamp; metadata_["capacity_frames"]=capacity;
        metadata_["sample_capacity_bytes"]=capacity*sizeof(Metrics);
        metadata_["indirect_record_sample_stride"]=indirect_record_sample_stride;
        metadata_["overflow"]=false;
        for (unsigned i=0;i<gpu_stage_count;++i) metadata_["gpu_stage_bits"][gpu_stage_names[i]]=1ull<<i;
        metadata_["timing_contract"]={
            {"lighting_culling","gpu_light_culling_ms measures local-light grid rebuilds; cpu_record_light_culling_ms is nested in lighting_prepare_ms. Unchanged grids issue no dispatch. probe_shadow_reused skips probe-shadow draws and visibility dispatches; submitted map/draw/triangle counters exclude reuse, caster counts still describe the prepared view."},
            {"frame_interval_ms","Previous frame-start to this frame-start; includes intervening message handling and presentation. First and screenshot-affected intervals excluded from summary."},
            {"cpu","Wall time, including scheduling; nested scopes are inclusive. Worker totals overlap the main thread."},
            {"gpu","Graphics queue durations, read after normal frame fences. Copy-queue GPU execution is not timed. Unused passes are null, not zero."},
            {"counters","Worker *_total_us are process-cumulative wall durations, published when jobs complete; sums can exceed frame time. Resource counters are snapshots."},
            {"triangles","Main-view candidates and triangles after CPU frustum and occlusion culling, before optional GPU culling; probe triangles count submitted probe draws. main_visible_instances counts frustum survivors before occlusion. prepared_instances/faces count unique work shared by main, probe and shadow views. Shadow triangles/ranges count actual submitted caster work per cascade; batches count indirect API submissions."},
            {"shadows","shadow_cull_ms is cascade setup; caster tests run in the pooled per-instance pass (draw_prepare_instances_ms). shadow_prepare_ms includes shadow-only geometry/pose preparation and depth fitting, nested in draw_prepare_ms. shadow_submission_prepare_ms includes shadow-only indirect records (nested in indirect_prepare_ms), plus range sorting/merging and argument upload outside that scope. Do not add these detail scopes to their parents. shadow_upload_bytes excludes shared object/material/palette tables and counts only dedicated shadow uploads; shadow_argument_bytes is retained capacity across frame slots."},
            {"visibility","gpu_visibility_active selects retained GPU lists; fallback preserves whole-view CPU ordering at admission overflow or unversioned world inputs. Ready meshes without packed index pages use their original index buffers; visibility_unpaged_instances counts those instances in the coarse view union. index_page_budget_bytes and index_page_pending_meshes expose packing pressure. visibility_cpu_face_visits counts CPU section expansion, not logical visible faces. visibility_prepare_ms is disjoint buffer/binding/center-upload preparation. visibility_record_extent and visibility_sort_capacity include vacant retained slots. visibility_dispatches covers all views. gpu_visibility_ms/cpu_record_visibility_ms measure main list construction; visibility_shadow0/1, visibility_shadow_detail, visibility_probe_shadow and visibility_probe timers are nested in shadow_depth/probe_capture, so never add them to their parents. GPU counts and merged draw statistics arrive with the frame fence, without a visibility readback wait. Skin section-center uploads are separate from static draw records."},
            {"indirect","indirect_setup/objects/records/cleanup/buffers/upload_ms are disjoint phases within indirect_prepare_ms. Draw/object/material/order upload timings are nested within indirect_upload_ms and measure CPU recording, not GPU copy execution. Draw/material tables persist; objects contain dynamic data; order contains per-view commands. Probe/HUD pass-constant writes occur in those passes, outside indirect_upload_ms. *_sample_ms are raw, disjoint inner-loop durations for one eligible record per indirect_record_sample_stride, with the offset rotating each frame. They are null when no records were sampled. Use profile_candidates/samples/misses to interpret coverage; do not add samples or upload detail timings to their parents, or treat samples as full-frame costs."},
            {"skin_publication","skin_palette_bytes is logical output, not uploaded bytes. skin_cpu/joint/binding/job_upload_bytes count payloads. skin_gpu_palettes/matrices report expansion. gpu_skin_palette_expand_ms is a separate GPU pass; its CPU scope is nested in resource_prepare_ms. avatar_pose_palette/bounds_ms and avatar_render_records_ms sum worker wall durations; do not add them to frame CPU time. Bounds and section centers use the CPU reference palette; expansion adds no readback wait."},
            {"coverage","Stage timers only enabled during capture. Aggregate timers enabled during capture or --metrics logging; pending samples drain after recording stops."}};
        seconds_=seconds; started_=now; state_=State::recording; return true;
    } catch (const std::exception& e) { error_=e.what(); state_=State::failed; return false; }
}
bool PerformanceCapture::begin_frame(Clock::time_point now) {
    tick(now);
    if (!recording()) return false;
    if (expected_==capacity) { metadata_["overflow"]=true; stop("capacity"); return false; }
    ++expected_; return true;
}
void PerformanceCapture::complete(const Metrics& m) {
    if (!m.performance_sample) return;
    if (state_!=State::recording && state_!=State::draining) return;
    samples_.push_back(m); save_when_drained();
}
void PerformanceCapture::stop(const char* reason) {
    if (!recording()) return;
    metadata_["stop_reason"]=reason; metadata_["expected_frames"]=expected_;
    metadata_["elapsed_seconds"]=std::chrono::duration<double>(Clock::now()-started_).count();
    state_=State::draining; save_when_drained();
}
void PerformanceCapture::save_when_drained() {
    if (state_!=State::draining || samples_.size()!=expected_) return;
    try {
        writer_=std::async(std::launch::async,save,directory_,std::move(metadata_),std::move(samples_));
        state_=State::saving;
    } catch (const std::exception& e) { error_=e.what(); state_=State::failed; }
}
void PerformanceCapture::tick(Clock::time_point now) {
    if (recording() && std::chrono::duration<double>(now-started_).count()>=seconds_) stop("duration");
    if (state_==State::saving && writer_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try { writer_.get(); state_=State::saved; }
        catch (const std::exception& e) {error_=e.what(); state_=State::failed;}
    }
}
void PerformanceCapture::finish() {
    stop("shutdown");
    if (state_==State::draining) {
        metadata_["missing_frames"]=expected_-samples_.size(); expected_=samples_.size(); save_when_drained();
    }
    if (writer_.valid()) writer_.wait();
    tick();
}
void PerformanceCapture::fail(std::string error) {
    if (busy()) return;
    error_=std::move(error);state_=State::failed;
}
std::string PerformanceCapture::status() const {
    if (recording()) return "Recording " + std::to_string(std::min(unsigned(seconds_),unsigned(std::chrono::duration<double>(Clock::now()-started_).count()))) + " s";
    if (state_==State::draining) return "Finishing capture";
    if (state_==State::saving) return "Saving capture";
    if (state_==State::saved) return "Capture saved";
    if (state_==State::failed) return "Capture failed: " + error_;
    return {};
}

Json performance_build_fingerprint(const std::vector<std::filesystem::path>& files) {
    Json result=Json::array();
    for (const auto& path:files) {
        BCRYPT_HASH_HANDLE hash=nullptr;
        require(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash,nullptr,0,nullptr,0,0)>=0,"Cannot create build hash");
        struct Cleanup { BCRYPT_HASH_HANDLE hash; ~Cleanup(){BCryptDestroyHash(hash);} } cleanup{hash};
        std::ifstream input(path,std::ios::binary); require(bool(input),"Cannot read build fingerprint input");
        std::array<unsigned char,65536> buffer{}; std::uint64_t bytes=0;
        while (input) {
            input.read(reinterpret_cast<char*>(buffer.data()),buffer.size()); const auto count=input.gcount(); bytes+=count;
            require(BCryptHashData(hash,buffer.data(),ULONG(count),0)>=0,"Cannot hash build input");
        }
        require(input.eof(),"Cannot finish reading build input");
        std::array<unsigned char,32> digest{};
        require(BCryptFinishHash(hash,digest.data(),ULONG(digest.size()),0)>=0,"Cannot finish build hash");
        std::ostringstream hex; hex<<std::hex<<std::setfill('0'); for (auto b:digest) hex<<std::setw(2)<<unsigned(b);
        result.push_back({{"file",path.filename().string()},{"bytes",bytes},{"sha256",hex.str()}});
    }
    return result;
}

nlohmann::ordered_json metric_values(const Metrics& m) {
    nlohmann::ordered_json row;
    row["frame"]=m.frame;
    row["frame_interval_ms"]=m.interval_ms;
    row["cpu_record_ms"]=m.record_ms;
    row["cpu_submit_ms"]=m.submit_ms;
    row["cpu_present_ms"]=m.present_ms;
    row["frame_slot_wait_ms"]=m.wait_ms;
    row["completion_cpu_ms"]=m.completion_ms;
    row["gpu_scene_ms"]=m.gpu_ms;
    row["draws"]=m.draws;
    row["meshes"]=m.mesh_count;
    row["logical_mesh_bytes"]=m.mesh_bytes;
    row["upload_bytes"]=m.upload_bytes;
    row["upload_pool_bytes"]=m.staging_bytes;
    row["retired_meshes"]=m.retired_count;
    row["in_flight"]=m.in_flight;
    row["viewport_width"]=m.viewport_width;
    row["viewport_height"]=m.viewport_height;
    row["foreground"]=m.foreground;
    row["visible"]=m.visible;
    row["sync_interval"]=m.sync_interval;
    row["tearing"]=m.tearing;
    row["present_status"]=m.present_status;
    row["video_memory_sampled"]=m.video_sampled;
    row["video_shared_sampled"]=m.video_shared_sampled;
    row["video_shared_usage_bytes"]=m.video_shared_sampled ? Json(m.video_shared_usage_bytes) : Json(nullptr);
    row["video_shared_budget_bytes"]=m.video_shared_sampled ? Json(m.video_shared_budget_bytes) : Json(nullptr);
    row["process_memory_sampled"]=m.process_memory_sampled;
    row["process_private_bytes"]=m.process_memory_sampled ? Json(m.process_private_bytes) : Json(nullptr);
    row["process_working_set_bytes"]=m.process_memory_sampled ? Json(m.process_working_set_bytes) : Json(nullptr);
    row["ram_available_bytes"]=m.process_memory_sampled ? Json(m.ram_available_bytes) : Json(nullptr);
    row["ram_commit_available_bytes"]=m.process_memory_sampled ? Json(m.ram_commit_available_bytes) : Json(nullptr);
    row["ram_commit_growth_bytes"]=m.process_memory_sampled ? Json(m.ram_commit_growth_bytes) : Json(nullptr);
    row["ram_managed_bytes"]=m.process_memory_sampled ? Json(m.ram_managed_bytes) : Json(nullptr);
    row["ram_budget_bytes"]=m.process_memory_sampled ? Json(m.ram_budget_bytes) : Json(nullptr);
    row["upload_pool_peak_bytes"]=m.upload_pool_peak_bytes;row["upload_pool_recycles"]=m.upload_pool_recycles;
    row["merged_draws"]=m.merged_draws;
    row["material_binding_count"]=m.material_binding_count;row["material_binding_limit"]=m.material_binding_limit;
    row["material_binding_bytes"]=m.material_binding_bytes;
    row["material_binding_hits_total"]=m.material_binding_hits_total;row["material_binding_misses_total"]=m.material_binding_misses_total;
    row["material_binding_evictions_total"]=m.material_binding_evictions_total;row["material_binding_invalidations_total"]=m.material_binding_invalidations_total;
    row["video_local_usage_bytes"]=m.video_usage;
    row["video_local_budget_bytes"]=m.video_budget;
    row["ui_update_ms"]=m.ui_update_ms;
    row["ui_session_ms"]=m.ui_session_ms;row["ui_controls_ms"]=m.ui_controls_ms;
    row["ui_inventory_ms"]=m.ui_inventory_ms;row["ui_watch_ms"]=m.ui_watch_ms;row["ui_context_ms"]=m.ui_context_ms;
    row["gpu_ui_ms"]=m.ui_gpu_ms;
    row["gpu_blur_ms"]=m.blur_gpu_ms;
    row["ui_draws"]=m.ui_draws;
    row["ui_scene_logical_bytes"]=m.ui_scene_bytes;
    row["ui_blur_logical_bytes"]=m.ui_blur_bytes;
    row["texture_staging_reserved_bytes"]=m.texture_staging_bytes;
    row["material_constant_bytes"]=m.material_constant_bytes;
    row["scene_update_ms"]=m.scene_update_ms;
    row["ready_meshes"]=m.ready_meshes;
    row["ready_textures"]=m.ready_textures;
    row["hdr_scene_logical_bytes"]=m.hdr_scene_bytes;
    row["light_constant_bytes"]=m.light_constant_bytes;
    row["cpu_renderer_pre_present_ms"]=m.renderer_pre_present_ms;
    row["app_timing_valid"]=m.app_timing_valid;
    row["cpu_app_prepare_ms"]=m.app_prepare_ms;
    row["cpu_pre_present_ms"]=m.pre_present_ms;
    row["capture_frame"]=m.capture_frame;
    row["interval_after_capture"]=m.interval_after_capture;
    row["gpu_renderer_ms"]=m.gpu_renderer_ms;
    row["index_page_copy_bytes"]=m.index_page_copy_bytes;
    row["index_page_allocation_bytes"]=m.index_page_allocation_bytes;
    row["index_page_budget_bytes"]=m.index_page_budget_bytes;
    row["index_page_pending_meshes"]=m.index_page_pending_meshes;
    row["indirect_candidates"]=m.indirect_candidates;
    row["indirect_nonzero"]=m.indirect_nonzero;
    row["indirect_visible_sampled"]=m.indirect_visible_sampled;
    row["indirect_batches"]=m.indirect_batches;
    row["indirect_record_cache_hits"]=m.indirect_record_cache_hits;
    row["indirect_record_cache_misses"]=m.indirect_record_cache_misses;
    row["indirect_content_checks"]=m.indirect_content_checks;
    row["indirect_content_reuses"]=m.indirect_content_reuses;
    row["indirect_content_updates"]=m.indirect_content_updates;
    row["indirect_retained_objects"]=m.indirect_retained_objects;
    row["indirect_retained_draws"]=m.indirect_retained_draws;
    row["indirect_retained_materials"]=m.indirect_retained_materials;
    row["indirect_texture_dependencies"]=m.indirect_texture_dependencies;
    row["indirect_upload_ranges"]=m.indirect_upload_ranges;
    row["indirect_auxiliary_draws"]=m.indirect_auxiliary_draws;
    row["visibility_prepare_ms"]=m.visibility_prepare_ms;
    row["visibility_sort_capacity"]=m.visibility_sort_capacity;
    row["visibility_record_extent"]=m.visibility_record_extent;
    row["visibility_dispatches"]=m.visibility_dispatches;
    row["gpu_visibility_active"]=m.gpu_visibility_active;
    row["gpu_visibility_fallback"]=m.gpu_visibility_fallback;
    row["visibility_fallback_reasons"]=m.visibility_fallback_reasons;
    row["visibility_unpaged_instances"]=m.visibility_unpaged_instances;
    row["visibility_record_limit"]=m.visibility_record_limit;
    row["visibility_admission_sections"]=m.visibility_admission_sections;
    row["visibility_budget_bytes"]=m.visibility_budget_bytes;
    row["visibility_cpu_face_visits"]=m.visibility_cpu_face_visits;
    row["visibility_center_upload_bytes"]=m.visibility_center_upload_bytes;row["visibility_view_upload_bytes"]=m.visibility_view_upload_bytes;
    row["visibility_scratch_bytes"]=m.visibility_scratch_bytes;
    row["indirect_submission_mode"]=m.indirect_submission_mode;
    row["indirect_order_upload_bytes"]=m.indirect_order_upload_bytes;
    row["indirect_order_upload_ms"]=m.indirect_order_upload_ms;
    row["opaque_direct_fallbacks"]=m.opaque_direct_fallbacks;
    row["transparent_direct_draws"]=m.transparent_direct_draws;
    row["blended_faces"]=m.blended_faces;row["blended_triangles"]=m.blended_triangles;
    row["transparency_cover_draws"]=m.transparency_cover_draws;row["transparency_bytes"]=m.transparency_bytes;row["transparency_capacity"]=m.transparency_capacity;
    row["transparency_fragments"]=m.transparency_sampled ? Json(m.transparency_fragments) : Json(nullptr);
    row["transparency_dropped"]=m.transparency_sampled ? Json(m.transparency_dropped) : Json(nullptr);
    row["transparency_unsorted_pixels"]=m.transparency_sampled ? Json(m.transparency_unsorted_pixels) : Json(nullptr);
    row["indirect_descriptor_updates"]=m.indirect_descriptor_updates;row["indirect_descriptor_walks"]=m.indirect_descriptor_walks;
    {const char* reasons[]{"texture","mesh_ready","page","mesh_removed","departed","placed","resources","mode"};
     for(unsigned i=0;i<8;++i)row[std::string("indirect_stale_")+reasons[i]]=m.indirect_epoch_reasons[i];}
    row["indirect_position_misses"]=m.indirect_position_misses;
    row["indirect_table_upload_bytes"]=m.indirect_table_upload_bytes;
    row["indirect_table_logical_bytes"]=m.indirect_table_logical_bytes;
    row["indirect_descriptor_capacity"]=m.indirect_descriptor_capacity;
    row["indirect_descriptor_payload_bytes"]=m.indirect_descriptor_payload_bytes;
    row["skin_palette_bytes"]=m.skin_palette_bytes;
    row["skin_cpu_upload_bytes"]=m.skin_cpu_upload_bytes;
    row["skin_joint_upload_bytes"]=m.skin_joint_upload_bytes;
    row["skin_binding_upload_bytes"]=m.skin_binding_upload_bytes;
    row["skin_job_upload_bytes"]=m.skin_job_upload_bytes;
    row["skin_gpu_palettes"]=m.skin_gpu_palettes;
    row["skin_gpu_matrices"]=m.skin_gpu_matrices;
    row["avatar_pose_palette_ms"]=m.avatar_pose_palette_ms;
    row["avatar_pose_bounds_ms"]=m.avatar_pose_bounds_ms;
    row["avatar_render_records_ms"]=m.avatar_render_records_ms;row["avatar_preparation_ms"]=m.avatar_preparation_ms;
    row["skin_palettes_prevalidated_total"]=m.skin_palettes_prevalidated_total;
    row["skin_matrices_validated_total"]=m.skin_matrices_validated_total;
    row["skin_weight_bytes"]=m.skin_weight_bytes;
    row["skin_draws"]=m.skin_draws;
    row["impostor_full"]=m.impostor_full;row["impostor_cached"]=m.impostor_cached;row["impostor_stale"]=m.impostor_stale;row["impostor_held"]=m.impostor_held;row["impostor_away"]=m.impostor_away;row["impostor_pending"]=m.impostor_pending;
    row["impostor_prepare_ms"]=m.impostor_prepare_ms;
    row["impostor_bounds_reused"]=m.impostor_bounds_reused;row["impostor_bounds_rebuilt"]=m.impostor_bounds_rebuilt;
    row["impostor_updates"]=m.impostor_updates;row["impostor_fallbacks"]=m.impostor_fallbacks;row["impostor_bytes"]=m.impostor_bytes;
    row["invalid_skin_instances"]=m.invalid_skin_instances;row["shadow_lod_instances"]=m.shadow_lod_instances;
    row["morph_parameter_bytes"]=m.morph_parameter_bytes;
    row["lighting_prepare_ms"]=m.lighting_prepare_ms;
    row["draw_prepare_ms"]=m.draw_prepare_ms;
    {const char* names[]{"retain","instances","admit","objects","fit"};
     for(unsigned i=0;i<5;++i)row[std::string("draw_prepare_")+names[i]+"_ms"]=m.draw_prepare_phase_ms[i];}
    row["draw_prepare_setup_ms"]=m.draw_prepare_setup_ms;
    row["draw_prepare_objects_open_ms"]=m.draw_prepare_objects_open_ms;
    row["draw_prepare_objects_constants_ms"]=m.draw_prepare_objects_constants_ms;
    row["draw_prepare_objects_gather_ms"]=m.draw_prepare_objects_gather_ms;
    row["draw_prepare_objects_walk_ms"]=m.draw_prepare_objects_walk_ms;
    row["indirect_matched_objects"]=m.indirect_matched_objects;
    row["draw_prepare_instances_work_ms"]=m.draw_prepare_instances_work_ms;
    row["draw_prepare_instances_longest_ms"]=m.draw_prepare_instances_longest_ms;
    row["water_showing"]=m.water_showing;
    row["water_pixels"]=m.water_pixels;
    {const char* names[]{"before_prepare","draw_prepare","skin_resources","sort_bindings","indirect","visibility_shadows","passes"};
     for(unsigned i=0;i<7;++i)row[std::string("record_segment_")+names[i]+"_ms"]=m.record_segment_ms[i];}
    row["sort_ms"]=m.sort_ms;
    row["indirect_prepare_ms"]=m.indirect_prepare_ms;
    row["indirect_setup_ms"]=m.indirect_setup_ms;
    row["indirect_objects_ms"]=m.indirect_objects_ms;
    row["indirect_records_ms"]=m.indirect_records_ms;
    row["indirect_cleanup_ms"]=m.indirect_cleanup_ms;
    row["indirect_buffers_ms"]=m.indirect_buffers_ms;
    row["indirect_upload_ms"]=m.indirect_upload_ms;
    row["indirect_draw_upload_ms"]=m.indirect_draw_upload_ms;
    row["indirect_object_upload_ms"]=m.indirect_object_upload_ms;
    row["indirect_material_upload_ms"]=m.indirect_material_upload_ms;
    row["indirect_draw_upload_bytes"]=m.indirect_draw_upload_bytes;
    row["indirect_object_upload_bytes"]=m.indirect_object_upload_bytes;
    row["indirect_material_upload_bytes"]=m.indirect_material_upload_bytes;
    row["indirect_record_profile_candidates"]=m.indirect_record_profile_candidates;
    row["indirect_record_profile_samples"]=m.indirect_record_profile_samples;
    row["indirect_record_profile_misses"]=m.indirect_record_profile_misses;
    row["indirect_cache_check_sample_ms"]=m.indirect_record_profile_samples ? Json(m.indirect_cache_check_sample_ms) : Json(nullptr);
    row["indirect_cache_resolve_sample_ms"]=m.indirect_record_profile_samples ? Json(m.indirect_cache_resolve_sample_ms) : Json(nullptr);
    row["indirect_record_update_sample_ms"]=m.indirect_record_profile_samples ? Json(m.indirect_record_update_sample_ms) : Json(nullptr);
    row["indirect_merge_sample_ms"]=m.indirect_record_profile_samples ? Json(m.indirect_merge_sample_ms) : Json(nullptr);
    row["indirect_batch_sample_ms"]=m.indirect_record_profile_samples ? Json(m.indirect_batch_sample_ms) : Json(nullptr);
    row["resource_prepare_ms"]=m.resource_prepare_ms;
    row["command_open_ms"]=m.command_open_ms;
    row["command_close_ms"]=m.command_close_ms;
    row["ui_record_ms"]=m.ui_record_ms;
    row["ui_geometry_upload_ms"]=m.ui_geometry_upload_ms;
    row["ui_geometry_allocations"]=m.ui_geometry_allocations;
    row["ui_geometry_reuses"]=m.ui_geometry_reuses;
    row["ui_geometry_pool_bytes"]=m.ui_geometry_pool_bytes;
    row["capture_collect_ms"]=m.capture_collect_ms;
    row["world_update_ms"]=m.world_update_ms;
    row["loop_pump_ms"]=m.loop_pump_ms;row["loop_messages"]=m.loop_messages;row["loop_head_ms"]=m.loop_head_ms;
    row["loop_slowest_message_ms"]=m.loop_slowest_message_ms;row["loop_slowest_message"]=m.loop_slowest_message;
    row["loop_peek_ms"]=m.loop_peek_ms;row["loop_dispatch_ms"]=m.loop_dispatch_ms;row["loop_sent_ms"]=m.loop_sent_ms;row["loop_moves"]=m.loop_moves;row["loop_inputs"]=m.loop_inputs;
    row["loop_avatar_wait_ms"]=m.loop_avatar_wait_ms;row["loop_tail_ms"]=m.loop_tail_ms;
    row["particles_ms"]=m.particles_ms;row["particle_vertices"]=m.particle_vertices;row["particle_runs"]=m.particle_runs;
    row["scene_changes_held"]=m.scene_changes_held;
    row["overlap_ms"]=m.overlap_ms;row["overlap_particles_ms"]=m.overlap_particles_ms;row["overlap_peek_ms"]=m.overlap_peek_ms;
    row["overlap_messages"]=m.overlap_messages;row["overlap_syncs"]=m.overlap_syncs;row["overlap_scene_ms"]=m.overlap_scene_ms;
    row["overlap_collect_ms"]=m.overlap_collect_ms;
    row["overlap_layout_ms"]=m.overlap_layout_ms;row["overlap_avatar_wait_ms"]=m.overlap_avatar_wait_ms;row["overlap_world_ms"]=m.overlap_world_ms;row["overlap_publish_ms"]=m.overlap_publish_ms;row["world_apply_ms"]=m.world_apply_ms;row["scene_ahead"]=m.scene_ahead;
    row["app_avatar_ms"]=m.app_avatar_ms;row["app_view_ms"]=m.app_view_ms;row["app_status_ms"]=m.app_status_ms;
    row["app_build_ms"]=m.app_build_ms;row["app_lighting_ms"]=m.app_lighting_ms;
    row["app_nameplates_ms"]=m.app_nameplates_ms;row["app_hover_ms"]=m.app_hover_ms;
    row["texture_visibility_ms"]=m.texture_visibility_ms;
    row["texture_visibility_objects"]=m.texture_visibility_objects;
    row["texture_visibility_textures"]=m.texture_visibility_textures;
    row["texture_visibility_lights"]=m.texture_visibility_lights;
    row["avatar_begin_ms"]=m.avatar_begin_ms;
    row["avatar_finish_ms"]=m.avatar_finish_ms;
    row["avatar_scene_ms"]=m.avatar_scene_ms;
    row["instance_gather_ms"]=m.instance_gather_ms;row["instance_gather_wait_ms"]=m.instance_gather_wait_ms;
    row["avatar_worker_ms"]=m.avatar_worker_ms;
    row["avatar_join_ms"]=m.avatar_join_ms;
    row["avatar_gather_ms"]=m.avatar_gather_ms;
    row["avatar_publication_ms"]=m.avatar_publication_ms;
    row["avatars"]=m.avatars;
    row["avatar_jobs"]=m.avatar_jobs;
    row["avatar_workers"]=m.avatar_workers;
    row["avatar_poses_reused"]=m.avatar_poses_reused;
    row["avatar_async_jobs"]=m.avatar_async_jobs;
    row["avatar_async_pending"]=m.avatar_async_pending;
    row["avatar_async_published"]=m.avatar_async_published;
    row["avatar_async_discarded"]=m.avatar_async_discarded;
    row["avatar_async_worker_ms"]=m.avatar_async_worker_ms;
    row["instances"]=m.instances;
    row["opaque_candidates"]=m.opaque_candidates;
    row["main_visible_instances"]=m.main_visible_instances;
    row["shadow_cull_ms"]=m.shadow_cull_ms;row["shadow_prepare_ms"]=m.shadow_prepare_ms;
    row["shadow_submission_prepare_ms"]=m.shadow_submission_prepare_ms;row["shadow_mode"]=m.shadow_mode;row["shadow_maps"]=m.shadow_maps;
    row["probe_shadow_reused"]=m.probe_shadow_reused;
    row["shadow_reach_culled"]=m.shadow_reach_culled;row["shadow_distance"]=m.shadow_distance;
    row["shadow_ring_drawn"]=m.shadow_ring_drawn;row["shadow_ring_part"]=m.shadow_ring_part;row["shadow_ring_parts"]=m.shadow_ring_parts;
    row["shadow_ring_whole"]=m.shadow_ring_whole;row["shadow_ring_finished"]=m.shadow_ring_finished;
    row["shadow_rings_valid"]=m.shadow_rings_valid;row["shadow_rings_due"]=m.shadow_rings_due;row["shadow_rings_idle"]=m.shadow_rings_idle;
    row["probe_capture_kind"]=m.probe_capture_kind;row["probe_refresh_held"]=m.probe_refresh_held;row["probe_revision"]=m.probe_revision;
    row["shadow_missing_masks"]=m.shadow_missing_masks;row["shadow_capacity_failures"]=m.shadow_capacity_failures;
    row["shadow_map_bytes"]=m.shadow_map_bytes;row["shadow_argument_bytes"]=m.shadow_argument_bytes;row["shadow_upload_bytes"]=m.shadow_upload_bytes;
    row["shadow_map_allocation_bytes"]=m.shadow_map_allocation_bytes;
    for(unsigned i=0;i<m.shadow_casters.size();++i) {
        const auto prefix="shadow_"+std::to_string(i)+"_";
        row[prefix+"casters"]=m.shadow_casters[i];row[prefix+"draws"]=m.shadow_draws[i];row[prefix+"triangles"]=m.shadow_triangles[i];
        row[prefix+"masked"]=m.shadow_masked[i];row[prefix+"skinned"]=m.shadow_skinned[i];
        row[prefix+"batches"]=m.shadow_batches[i];row[prefix+"fallbacks"]=m.shadow_fallbacks[i];
    }
    row["projector_shadows"]=m.projector_shadow_count;row["projector_shadow_candidates"]=m.projector_shadow_candidates;
    row["projector_shadow_changes"]=m.projector_shadow_changes;row["projector_shadow_shrunk"]=m.projector_shadow_shrunk;
    row["projector_shadow_dropped"]=m.projector_shadow_dropped;row["projector_shadow_capacity_failures"]=m.projector_shadow_capacity_failures;
    row["projector_shadow_kilotexels"]=m.projector_shadow_texels;row["projector_shadow_atlas_bytes"]=m.projector_shadow_atlas_bytes;
    row["projector_shadow_casters"]=m.projector_shadow_casters;row["projector_shadow_draws"]=m.projector_shadow_draws;
    row["projector_shadow_triangles"]=m.projector_shadow_triangles;row["projector_shadow_skinned"]=m.projector_shadow_skinned;
    row["projector_shadow_masked"]=m.projector_shadow_masked;row["projector_shadow_batches"]=m.projector_shadow_batches;
    row["projector_shadow_fallbacks"]=m.projector_shadow_fallbacks;
    row["occlusion_ms"]=m.occlusion_ms;row["occlusion_enabled"]=m.occlusion_enabled;
    row["occlusion_tests"]=m.occlusion_tests;row["occlusion_culled_instances"]=m.occlusion_culled_instances;
    row["occlusion_culled_draws"]=m.occlusion_culled_draws;row["occlusion_occluders"]=m.occlusion_occluders;
    row["occlusion_triangles"]=m.occlusion_triangles;row["occlusion_raster_cells"]=m.occlusion_raster_cells;
    row["occlusion_budget_exhausted"]=m.occlusion_budget_exhausted;
    row["occlusion_depth_reused"]=m.occlusion_depth_reused;row["occlusion_resting"]=m.occlusion_resting;
    row["main_culled_instances"]=m.main_culled_instances;
    row["main_direct_draws"]=m.main_direct_draws;
    row["prepared_instances"]=m.prepared_instances;
    row["prepared_faces"]=m.prepared_faces;
    row["transparent_candidates"]=m.transparent_candidates;
    row["candidate_triangles"]=m.candidate_triangles;
    row["probe_draws"]=m.probe_draws;
    row["probe_triangles"]=m.probe_triangles;
    for(std::size_t i=0;i<m.asset_http.size();++i) {
        const auto prefix=std::string(streaming::http_asset_names[i])+"_http_";const auto& h=m.asset_http[i];
        row[prefix+"requests"]=h.requests;row[prefix+"received_bytes"]=h.bytes;row[prefix+"total_us"]=h.request_us;
        row[prefix+"max_us"]=h.max_request_us;row[prefix+"cache_hits"]=h.cache_hits;row[prefix+"cache_bytes"]=h.cache_bytes;
        row[prefix+"cache_total_us"]=h.cache_us;row[prefix+"retries"]=h.retries;row[prefix+"retry_wait_total_us"]=h.retry_wait_us;
    }
    row["fetch_completed"]=m.fetch_completed;row["decode_completed"]=m.decode_completed;
    row["fetch_workers"]=m.fetch_workers;row["decode_workers"]=m.decode_workers;
    row["asset_reservation_limit_bytes"]=m.asset_reservation_limit_bytes;
    row["fetch_queued"]=m.fetch_queued;
    row["decode_queued"]=m.decode_queued;
    row["fetching"]=m.fetching;
    row["decoding"]=m.decoding;
    row["asset_reserved_bytes"]=m.asset_reserved_bytes;
    row["codec_wait_total_us"]=m.codec_wait_total_us;
    row["codec_work_total_us"]=m.codec_work_total_us;
    row["codec_completed"]=m.codec_completed;
    row["fetch_total_us"]=m.fetch_total_us;
    row["decode_total_us"]=m.decode_total_us;
    row["fetch_queue_total_us"]=m.fetch_queue_total_us;
    row["decode_queue_total_us"]=m.decode_queue_total_us;
    row["upload_prepare_total_us"]=m.upload_prepare_total_us;
    row["upload_submit_total_us"]=m.upload_submit_total_us;
    row["upload_queue_total_us"]=m.upload_queue_total_us;
    row["upload_pending_bytes"]=m.upload_pending_bytes;
    row["texture_pending_bytes"]=m.texture_pending_bytes;
    row["texture_live_bytes"]=m.texture_live_bytes;
    row["texture_retired_bytes"]=m.texture_retired_bytes;
    row["texture_budget_bytes"]=m.texture_budget_bytes;
    row["world_input_queued"]=m.world_input_queued;
    row["world_output_queued"]=m.world_output_queued;
    row["world_iteration_ms"]=m.world_iteration_ms;
    row["world_dirty"]=m.world_dirty;
    row["world_epoch"]=m.world_epoch;
    row["pending_resources"]=m.pending_resources;
    row["failed_resources"]=m.failed_resources;
    row["dropped_draws"]=m.dropped_draws;
    row["selected_lights"]=m.selected_lights;
    row["ready_probes"]=m.ready_probes;
    row["camera_x"]=m.camera_x;
    row["camera_y"]=m.camera_y;
    row["camera_z"]=m.camera_z;
    row["camera_yaw"]=m.camera_yaw;
    row["camera_pitch"]=m.camera_pitch;
    row["self_x"]=m.self_x;
    row["self_y"]=m.self_y;
    row["self_z"]=m.self_z;
    row["self_yaw"]=m.self_yaw;
    row["self_heading"]=m.self_heading;
    row["self_speed"]=m.self_speed;
    row["self_sample_time"]=m.self_sample_time;
    row["self_root_target"]=m.self_root_target;
    row["self_sample_z"]=m.self_sample_z;
    row["self_velocity_z"]=m.self_velocity_z;
    row["self_acceleration_z"]=m.self_acceleration_z;
    row["self_ground"]=m.self_ground;
    row["self_seated"]=m.self_seated;
    row["self_sample_x"]=m.self_sample_x;
    row["self_sample_y"]=m.self_sample_y;
    row["self_velocity_x"]=m.self_velocity_x;
    row["self_velocity_y"]=m.self_velocity_y;
    row["self_acceleration_x"]=m.self_acceleration_x;
    row["self_acceleration_y"]=m.self_acceleration_y;
    row["self_controls"]=m.self_controls;
    row["self_animation_states"]=m.self_animation_states;
    row["self_animation_count"]=m.self_animation_count;
    row["self_animation_sequence"]=m.self_animation_sequence;
    row["self_finished"]=m.self_finished;
    row["self_in_air"]=m.self_in_air;
    row["self_grounded"]=m.self_grounded;
    row["self_observed"]=m.self_observed;
    row["self_travel_x"]=m.self_travel_x;
    row["self_travel_y"]=m.self_travel_y;
    row["gpu_stages_used"]=m.gpu_stages_used;
    row["gpu_stages_valid"]=m.gpu_stages_valid;
    if (!m.app_timing_valid) {
        for (const auto* name:{"cpu_app_prepare_ms","cpu_pre_present_ms","world_update_ms","texture_visibility_ms","avatar_begin_ms",
                              "avatar_finish_ms","avatar_scene_ms","instance_gather_ms","avatar_worker_ms","avatar_join_ms","avatar_async_worker_ms",
                              "avatar_gather_ms","avatar_publication_ms","avatar_pose_palette_ms","avatar_pose_bounds_ms","avatar_render_records_ms","capture_collect_ms",
                              "loop_pump_ms","loop_messages","loop_head_ms","loop_avatar_wait_ms","loop_tail_ms","particles_ms",
                              "overlap_ms","overlap_particles_ms","overlap_peek_ms","app_avatar_ms","app_view_ms","app_status_ms",
                              "app_build_ms","app_lighting_ms"}) row[name]=nullptr;
    }
    if (!m.video_sampled) {row["video_local_usage_bytes"]=nullptr;row["video_local_budget_bytes"]=nullptr;}
    row["ui_gpu_sampled"]=m.ui_gpu_sampled;row["blur_gpu_sampled"]=m.blur_gpu_sampled;
    if (!m.ui_gpu_sampled) {row["gpu_ui_ms"]=nullptr;row["ui_update_ms"]=nullptr;}
    if (!m.ui_gpu_sampled) {row["ui_record_ms"]=nullptr;row["ui_geometry_upload_ms"]=nullptr;}
    if (!m.ui_gpu_sampled) for(const auto* name:{"ui_session_ms","ui_controls_ms","ui_inventory_ms","ui_watch_ms","ui_context_ms"}) row[name]=nullptr;
    if (!m.blur_gpu_sampled) row["gpu_blur_ms"]=nullptr;
    if (!m.indirect_visible_sampled) row["indirect_nonzero"]=nullptr;
    for (unsigned i=0;i<gpu_stage_count;++i) {
        row[std::string("gpu_")+gpu_stage_names[i]+"_ms"]=(m.gpu_stages_valid&(1ull<<i)) ? Json(m.gpu_stages[i]) : Json(nullptr);
        row[std::string("cpu_record_")+gpu_stage_names[i]+"_ms"]=(m.gpu_stages_used&(1ull<<i)) ? Json(m.cpu_passes[i]) : Json(nullptr);
    }
    return row;
}

void write_metrics_header(std::ostream& out) {
    bool first=true;
    for (const auto& [name,value]:metric_values(Metrics{}).items()) {if (!first) out<<',';first=false;out<<name;}
    out<<'\n';
}
void write_metrics_row(std::ostream& out,const Metrics& m) {
    bool first=true;
    for (const auto& [name,value]:metric_values(m).items()) {if (!first) out<<',';first=false;if (!value.is_null()) out<<value;}
    out<<'\n';
}
}
