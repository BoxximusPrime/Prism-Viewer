#pragma once
#include <array>
#include "asset_http_stats.h"
#include <cstdint>

namespace prism {
enum GpuStage : unsigned { graphics_uploads, visibility, probe_capture, probe_filter, opaque, transparent, tone_map, ui_copy, shadow_depth, visibility_shadow0, visibility_shadow1, visibility_probe, skin_palette_expand, visibility_probe_shadow, light_culling, impostor_capture, water_simulation, water_surface, taa_resolve, transparency_resolve, transparency_resolve_far, bloom, ambient_occlusion, contact_shadows, skin_diffusion, volumetric_fog, projector_shadow_depth, particle_draw, physical_sky, cloud_march, cloud_composite, water_reflection, screen_space_gi, screen_space_reflections, visibility_shadow_detail, photo_depth_of_field, exposure_meter, hair_depth_maps, shadow_rings, visibility_shadow_ring, motion_blur, cloud_reflection, gpu_stage_count };
inline constexpr std::array<const char*, gpu_stage_count> gpu_stage_names{
    "graphics_uploads", "visibility", "probe_capture", "probe_filter", "opaque", "transparent", "tone_map", "ui_copy", "shadow_depth", "visibility_shadow0", "visibility_shadow1", "visibility_probe", "skin_palette_expand", "visibility_probe_shadow", "light_culling", "impostor_capture", "water_simulation", "water_surface", "taa_resolve", "transparency_resolve", "transparency_resolve_far", "bloom", "ambient_occlusion", "contact_shadows", "skin_diffusion", "volumetric_fog", "projector_shadow_depth", "particle_draw", "physical_sky", "cloud_march", "cloud_composite", "water_reflection", "screen_space_gi", "screen_space_reflections", "visibility_shadow_detail", "photo_depth_of_field", "exposure_meter", "hair_depth_maps", "shadow_rings", "visibility_shadow_ring", "motion_blur", "cloud_reflection"};
inline constexpr unsigned indirect_record_sample_stride=64;
struct Metrics {
    unsigned impostor_full=0,impostor_cached=0,impostor_stale=0,impostor_held=0,impostor_away=0,impostor_pending=0,impostor_updates=0,impostor_fallbacks=0;
    std::uint64_t impostor_bytes=0;
    double impostor_prepare_ms=0;
    unsigned impostor_bounds_reused=0,impostor_bounds_rebuilt=0;
    std::uint64_t frame = 0;
    double interval_ms = 0, record_ms = 0, submit_ms = 0, present_ms = 0, wait_ms = 0, completion_ms = 0, gpu_ms = 0;
    double app_prepare_ms = 0, renderer_pre_present_ms = 0, pre_present_ms = 0;
    double scene_update_ms = 0;
    unsigned ready_meshes = 0, ready_textures = 0;
    double ui_update_ms = 0, ui_gpu_ms = 0, blur_gpu_ms = 0;
    double ui_session_ms=0,ui_controls_ms=0,ui_inventory_ms=0,ui_watch_ms=0,ui_context_ms=0;
    std::uint64_t upload_bytes = 0, mesh_bytes = 0, staging_bytes = 0, video_usage = 0, video_budget = 0;
    std::uint64_t upload_pool_peak_bytes=0,upload_pool_recycles=0,merged_draws=0;
    std::uint64_t material_binding_count=0,material_binding_limit=0,material_binding_bytes=0;
    std::uint64_t material_binding_hits_total=0,material_binding_misses_total=0,material_binding_evictions_total=0,material_binding_invalidations_total=0;
    std::uint64_t process_private_bytes=0,process_working_set_bytes=0,ram_available_bytes=0,ram_commit_available_bytes=0,ram_commit_growth_bytes=0;
    std::uint64_t ram_managed_bytes=0,ram_budget_bytes=0,video_shared_usage_bytes=0,video_shared_budget_bytes=0;
    unsigned process_memory_sampled=0,video_shared_sampled=0;
    std::uint64_t ui_scene_bytes = 0, ui_blur_bytes = 0;
    std::uint64_t texture_staging_bytes = 0, material_constant_bytes = 0;
    std::uint64_t hdr_scene_bytes = 0, light_constant_bytes = 0, index_page_copy_bytes = 0, index_page_allocation_bytes = 0;
    std::uint64_t index_page_budget_bytes=0,index_page_pending_meshes=0;
    std::uint64_t indirect_table_upload_bytes = 0, indirect_table_logical_bytes = 0, indirect_descriptor_payload_bytes = 0;
    std::uint64_t skin_palette_bytes = 0, skin_weight_bytes = 0;
    std::uint64_t skin_cpu_upload_bytes=0,skin_joint_upload_bytes=0,skin_binding_upload_bytes=0,skin_job_upload_bytes=0;
    unsigned skin_gpu_palettes=0,skin_gpu_matrices=0;
    std::uint64_t skin_palettes_prevalidated_total=0,skin_matrices_validated_total=0;
    std::uint64_t morph_parameter_bytes = 0;
    unsigned skin_draws = 0, invalid_skin_instances = 0;
    // Worn meshes' lower levels of detail that the shadow maps were given in place of their parts (ShadowSettings::avatar_lod).
    unsigned shadow_lod_instances = 0;
    double gpu_renderer_ms = 0;
    unsigned draws = 0, mesh_count = 0, retired_count = 0, in_flight = 0, viewport_width = 0, viewport_height = 0;
    unsigned foreground = 0, visible = 0, sync_interval = 0, tearing = 0, present_status = 0, video_sampled = 0;
    unsigned ui_draws = 0, app_timing_valid = 0, capture_frame = 0, interval_after_capture = 0;
    unsigned indirect_candidates = 0, indirect_nonzero = 0, indirect_visible_sampled = 0, indirect_batches = 0;
    double visibility_prepare_ms=0;
    unsigned visibility_sort_capacity=0,visibility_record_extent=0,visibility_dispatches=0;
    unsigned gpu_visibility_active=0,gpu_visibility_fallback=0;
    unsigned visibility_fallback_reasons=0,visibility_record_limit=0;
    unsigned visibility_unpaged_instances=0;
    std::uint64_t visibility_admission_sections=0,visibility_budget_bytes=0;
    std::uint64_t visibility_cpu_face_visits=0,visibility_center_upload_bytes=0,visibility_view_upload_bytes=0,visibility_scratch_bytes=0;
    unsigned indirect_submission_mode=0; // 0 direct, 1 page-bound, 2 index-buffer commands
    unsigned indirect_record_cache_hits=0,indirect_record_cache_misses=0;
    unsigned indirect_content_checks=0,indirect_content_reuses=0,indirect_content_updates=0;
    std::uint64_t indirect_retained_objects=0,indirect_texture_dependencies=0;
    std::uint64_t indirect_retained_draws=0,indirect_retained_materials=0;
    unsigned indirect_upload_ranges=0;
    unsigned indirect_auxiliary_draws=0;
    std::uint64_t indirect_order_upload_bytes=0;
    double indirect_order_upload_ms=0;
    // Exact transparency (per-pixel lists): fragments offered this frame, those lost to a full pool, and pixels
    // with more fragments than the resolve sorts. Read back from the GPU; valid when transparency_sampled is 1.
    unsigned transparency_fragments=0,transparency_dropped=0,transparency_unsorted_pixels=0,transparency_sampled=0,transparency_capacity=0;
    std::uint64_t transparency_bytes=0;
    // Draw calls of the depth-only pass over blended faces; not included in draws or indirect_batches.
    unsigned transparency_cover_draws=0;
    // What GPU visibility listed for the main view (read back with its counts): the blended faces and their triangles.
    unsigned blended_faces=0;
    std::uint64_t blended_triangles=0;
    unsigned opaque_direct_fallbacks = 0, transparent_direct_draws = 0, indirect_descriptor_updates = 0, indirect_descriptor_capacity = 0;
    // 1 when this frame re-walked every published object's meshes and textures for its slot; 0 when the slot's last walk was reused.
    unsigned indirect_descriptor_walks = 0;
    // Events since the previous frame that made the retained scene's resource set stale, by cause
    // (texture readiness or removal, mesh upload, index page, mesh removal, object departure,
    // object arrival or move in the list, object mesh or texture set, visibility mode), and
    // objects that were not at last frame's list position.
    std::array<unsigned,8> indirect_epoch_reasons{};
    unsigned indirect_position_misses = 0;
    bool performance_sample = false;
    unsigned ui_gpu_sampled=0, blur_gpu_sampled=0;
    std::uint64_t gpu_stages_used = 0, gpu_stages_valid = 0; // one bit per GpuStage
    std::array<double, gpu_stage_count> gpu_stages{};
    std::array<double, gpu_stage_count> cpu_passes{};
    double lighting_prepare_ms=0, draw_prepare_ms=0, sort_ms=0, indirect_prepare_ms=0;
    // Disjoint phases of draw_prepare_ms, in order: retained-object bookkeeping; the pooled
    // per-instance pass (transforms, bounds, frustum and shadow caster tests); visibility
    // admission; per-object and per-face preparation; shadow fitting. Occlusion runs between
    // the second and third and is timed separately.
    std::array<double,5> draw_prepare_phase_ms{};
    // Between retained-object bookkeeping and the pooled pass: clearing draw lists, expiring
    // cached surfaces, palette validations and skin bindings.
    double draw_prepare_setup_ms=0;
    // Inside the per-object phase (draw_prepare_phase_ms[3]): finding each skinned instance's outfit
    // openness slot before the pass, and the pooled pass after it that forms each object's constants.
    double draw_prepare_objects_open_ms=0,draw_prepare_objects_constants_ms=0;
    // Also inside it: the pooled pass that gathers what the walk needs of each instance, and the walk over
    // everything a view shows, which hands out palette, morph and section-centre slots (the shadow-only walk
    // after it is shadow_prepare_ms). Zero with the gather off.
    double draw_prepare_objects_gather_ms=0,draw_prepare_objects_walk_ms=0;
    // Instances matched to their retained objects this frame: all of them, or only those whose mesh
    // or content revision changed when the list was otherwise last frame's.
    unsigned indirect_matched_objects=0;
    // The pooled per-instance pass by its ranges: their times summed across threads, and the longest,
    // which is what the pass waits for.
    double draw_prepare_instances_work_ms=0,draw_prepare_instances_longest_ms=0;
    // 1 while the water is taken to be in view (the GPU's report of its surface, or no report yet): the
    // planar reflection is drawn only then.
    unsigned water_showing=0;
    // The pixels of water near enough to reflect the scene that the GPU counted in the frame this frame's
    // slot drew last (three frames back); zero also when there was no count.
    std::uint64_t water_pixels=0;
    // Contiguous segments of record_ms, in order: before draw preparation (command list,
    // uploads, lighting, cascade setup); draw preparation with occlusion; skin, morph and
    // motion resources; sorting and material bindings; indirect records (only split from the
    // next when GPU visibility is active); visibility lists and shadow submission; pass
    // recording including the UI. What follows the last one is command_close_ms.
    std::array<double,7> record_segment_ms{};
    // Disjoint phases within indirect_prepare_ms; upload details are nested in indirect_upload_ms.
    double indirect_setup_ms=0,indirect_objects_ms=0,indirect_records_ms=0,indirect_cleanup_ms=0,indirect_buffers_ms=0,indirect_upload_ms=0;
    double indirect_draw_upload_ms=0,indirect_object_upload_ms=0,indirect_material_upload_ms=0;
    std::uint64_t indirect_draw_upload_bytes=0,indirect_object_upload_bytes=0,indirect_material_upload_bytes=0;
    // Raw durations from a rotating subset of records, not estimates of the whole loop.
    unsigned indirect_record_profile_candidates=0,indirect_record_profile_samples=0,indirect_record_profile_misses=0;
    double indirect_cache_check_sample_ms=0,indirect_cache_resolve_sample_ms=0,indirect_record_update_sample_ms=0;
    double indirect_merge_sample_ms=0,indirect_batch_sample_ms=0;
    double resource_prepare_ms=0, command_open_ms=0, command_close_ms=0, ui_record_ms=0, ui_geometry_upload_ms=0, capture_collect_ms=0;
    std::uint64_t ui_geometry_pool_bytes=0;
    unsigned ui_geometry_allocations=0,ui_geometry_reuses=0;
    double world_update_ms=0, avatar_begin_ms=0, avatar_finish_ms=0, instance_gather_ms=0;
    // What the application thread waited for the scene copy after its own work beside it; instance_gather_ms is the copy itself.
    double instance_gather_wait_ms=0;
    // The application's loop outside cpu_pre_present_ms and Present. Before this frame started: the
    // message pump (and how many messages it dispatched), then the rest up to the frame's start.
    // After the frame before this one was drawn: the wait for the avatar thread, then the rest of
    // the loop body. Together with that frame's cpu_pre_present_ms and cpu_present_ms they make
    // up this frame's frame_interval_ms.
    double loop_pump_ms=0, loop_head_ms=0, loop_avatar_wait_ms=0, loop_tail_ms=0;
    unsigned loop_messages=0;
    // The longest single message of that pump and its Windows message number (512 is a mouse move,
    // 255 raw input, 275 a timer).
    double loop_slowest_message_ms=0;
    unsigned loop_slowest_message=0;
    // The pump split into taking messages from the queue, during which the system also calls the
    // window with what it sends (cursor requests, hit tests), and handing queued messages to the
    // window; and how many of the messages taken were mouse moves and raw input.
    double loop_peek_ms=0, loop_dispatch_ms=0;
    // The part of loop_peek_ms spent in this window's own handling of what the system sent it.
    double loop_sent_ms=0;
    unsigned loop_moves=0, loop_inputs=0;
    // Script particles: placing their sources, simulating them and building the frame's quads on the
    // application thread (inside cpu_app_prepare_ms), and what was drawn.
    double particles_ms=0;
    std::uint64_t particle_vertices=0, particle_runs=0;
    // Objects joining or leaving the scene that waited for its next batch (WorldScene::membership_cadence).
    unsigned scene_changes_held=0;
    // The render thread: how long the draw of the frame before ran beside the application thread, the parts
    // of that the application thread spent simulating particles and taking window messages, how many messages
    // it took, and how many times a message the system sent the window had it wait for the draw first.
    double overlap_ms=0, overlap_particles_ms=0, overlap_peek_ms=0;
    // Beside that draw as well: waiting for the avatar thread, then this row's world update and avatar content.
    double overlap_scene_ms=0;
    // The interface's layout update, also beside that draw, and the part of overlap_scene_ms spent waiting for the avatar thread.
    double overlap_layout_ms=0, overlap_avatar_wait_ms=0;
    // The rest of overlap_scene_ms: the world update (WorldScene::update), of which world_apply_ms is taking the
    // world worker's changes and the pending ones, and then the avatars' arrivals, departures and content.
    double overlap_world_ms=0, overlap_publish_ms=0, world_apply_ms=0;
    // A capture's counting of the pipeline, the world worker and the scene for the next frame, beside that
    // draw, after overlap_scene_ms. capture_collect_ms is what is still done before the draw.
    double overlap_collect_ms=0;
    // Whether this row's world update ran beside the draw before it (world_update_ms is then only handing removals back).
    unsigned scene_ahead=0;
    unsigned overlap_messages=0, overlap_syncs=0;
    // Parts of cpu_app_prepare_ms on the application thread, beside world_update_ms, ui_update_ms, particles_ms,
    // instance_gather_ms and capture_collect_ms: the avatar frame's begin, finish and publication done there (not
    // on the avatar thread); the view, audio and what the interface is told before it updates; cursor, status
    // and diagnostics; build mode; and gathering the frame's lights, probes and environment.
    double app_avatar_ms=0, app_view_ms=0, app_status_ms=0, app_build_ms=0, app_lighting_ms=0;
    // Nested in app_view_ms: telling the interface the look targets and nameplates, and placing and telling it the floating text.
    double app_nameplates_ms=0, app_hover_ms=0;
    double avatar_scene_ms=0; // Nested in avatar_finish_ms: scene publication only.
    double texture_visibility_ms=0;
    unsigned texture_visibility_objects=0;
    unsigned texture_visibility_textures=0,texture_visibility_lights=0;
    double avatar_worker_ms=0, avatar_join_ms=0, avatar_gather_ms=0, avatar_publication_ms=0;
    double avatar_pose_palette_ms=0,avatar_pose_bounds_ms=0,avatar_render_records_ms=0;
    // Summed across workers, like the three above: rebuilding avatars whose outfit, shape or meshes changed.
    double avatar_preparation_ms=0;
    std::uint64_t avatars=0, avatar_jobs=0, avatar_workers=0;
    std::uint64_t avatar_poses_reused=0;
    std::uint64_t avatar_async_jobs=0,avatar_async_pending=0,avatar_async_published=0,avatar_async_discarded=0;
    double avatar_async_worker_ms=0;
    std::uint64_t instances=0, opaque_candidates=0, transparent_candidates=0, candidate_triangles=0, probe_draws=0, probe_triangles=0;
    std::uint64_t main_visible_instances=0, main_culled_instances=0, main_direct_draws=0;
    double shadow_cull_ms=0,shadow_prepare_ms=0,shadow_submission_prepare_ms=0;
    unsigned shadow_mode=0,shadow_maps=0,shadow_missing_masks=0,shadow_capacity_failures=0;
    unsigned probe_shadow_reused=0;
    // Casters inside one of the view's own shadow maps that were left out because their shadow cannot reach
    // what the view shows (shadows::Receivers; agent switch debug.shadow_reach).
    unsigned shadow_reach_culled=0;
    // Cached shadow rings (shadows.h ring_radius; shadow_4_* counts the part drawn this frame). ring_drawn: the
    // ring a part of which was drawn, from 1, and 0 for none; ring_part of ring_parts, from 1; ring_whole: it was
    // drawn at once because nothing of it could be used; ring_finished: a drawing came into use. As bits by
    // ring: rings_valid, those with a drawing in use; rings_due, those waiting to be drawn again; rings_idle,
    // those whose interval passed with nothing changed in them. shadow_distance: how far shadows reach, metres.
    unsigned shadow_ring_drawn=0,shadow_ring_part=0,shadow_ring_parts=0,shadow_ring_whole=0,shadow_ring_finished=0;
    unsigned shadow_rings_valid=0,shadow_rings_due=0,shadow_rings_idle=0;
    float shadow_distance=0;
    // Probe face drawn this frame: 0 none, 1 a static probe's, 2 a dynamic probe's. Whether a change
    // to what static probes hold is waiting for the refresh hold. The revision static probes follow.
    unsigned probe_capture_kind=0,probe_refresh_held=0;
    std::uint64_t probe_revision=0;
    std::uint64_t shadow_map_bytes=0,shadow_map_allocation_bytes=0,shadow_argument_bytes=0,shadow_upload_bytes=0;
    std::array<std::uint64_t,5> shadow_casters{},shadow_draws{},shadow_triangles{},shadow_masked{},shadow_skinned{},shadow_batches{},shadow_fallbacks{};
    // Projector shadows (doc/projector-shadows.md), summed over this frame's tiles.
    unsigned projector_shadow_count=0,projector_shadow_candidates=0,projector_shadow_changes=0,projector_shadow_shrunk=0;
    unsigned projector_shadow_dropped=0,projector_shadow_capacity_failures=0,projector_shadow_texels=0;
    std::uint64_t projector_shadow_casters=0,projector_shadow_draws=0,projector_shadow_triangles=0,projector_shadow_skinned=0;
    std::uint64_t projector_shadow_masked=0,projector_shadow_batches=0,projector_shadow_fallbacks=0,projector_shadow_atlas_bytes=0;
    double occlusion_ms=0;
    unsigned occlusion_enabled=0,occlusion_tests=0,occlusion_culled_instances=0,occlusion_culled_draws=0;
    unsigned occlusion_occluders=0,occlusion_triangles=0,occlusion_raster_cells=0,occlusion_budget_exhausted=0;
    unsigned occlusion_depth_reused=0;
    // 1 on a frame occlusion culling sat out because it had been hiding next to nothing.
    unsigned occlusion_resting=0;
    std::uint64_t prepared_instances=0, prepared_faces=0;
    streaming::AssetHttpStats asset_http{};
    std::uint64_t codec_wait_total_us=0,codec_work_total_us=0,codec_completed=0;
    std::uint64_t fetch_completed=0,decode_completed=0,asset_reservation_limit_bytes=0;
    unsigned fetch_workers=0,decode_workers=0;
    std::uint64_t fetch_queued=0, decode_queued=0, fetching=0, decoding=0, asset_reserved_bytes=0;
    std::uint64_t fetch_total_us=0, decode_total_us=0, fetch_queue_total_us=0, decode_queue_total_us=0;
    std::uint64_t upload_prepare_total_us=0, upload_submit_total_us=0, upload_queue_total_us=0;
    std::uint64_t upload_pending_bytes=0, texture_pending_bytes=0, texture_live_bytes=0, texture_retired_bytes=0, texture_budget_bytes=0;
    std::uint64_t world_input_queued=0, world_output_queued=0, world_epoch=0, pending_resources=0, failed_resources=0;
    double world_iteration_ms=0; std::uint64_t world_dirty=0;
    std::uint64_t dropped_draws=0, selected_lights=0, ready_probes=0;
    double camera_x=0, camera_y=0, camera_z=0, camera_yaw=0, camera_pitch=0;
    // The agent's evaluated avatar root (what the camera follows and the body draws) and its simulator sample.
    double self_x=0, self_y=0, self_z=0, self_yaw=0, self_heading=0, self_speed=0, self_sample_time=0, self_root_target=0;
    // That sample vertically: its height, velocity and acceleration, the height under it of the simulator's
    // support plane (0 without one, or seated), and 1 while seated.
    double self_sample_z=0, self_velocity_z=0, self_acceleration_z=0, self_ground=0, self_seated=0;
    // That sample horizontally; the controls this viewer holds (AgentUpdate's ControlFlags); the movement states among
    // the animations the simulator signals for the agent (bit n: ao::Controller::state_for's state n, bit 30: any
    // other animation), how many it signals and the newest sequence among them; how many ended here this frame
    // (each is reported to the simulator); and 1 while the sample is off its support plane (self_in_air) and while
    // the controller has it resting on one (self_grounded).
    double self_sample_x=0, self_sample_y=0, self_velocity_x=0, self_velocity_y=0, self_acceleration_x=0, self_acceleration_y=0;
    double self_controls=0, self_animation_states=0, self_animation_count=0, self_animation_sequence=0, self_finished=0, self_in_air=0, self_grounded=0;
    // 1 while the avatar is drawn from the travel seen between samples in place of the simulator's velocity
    // (avatar::RootMotion::observed), and that travel horizontally.
    double self_observed=0, self_travel_x=0, self_travel_y=0;
};

}
