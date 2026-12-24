#pragma once

#include "scene.h"
#include "water_settings.h"
#include "bloom_settings.h"
#include "depth_of_field_settings.h"
#include "photo_grade.h"
#include "sun_flare_settings.h"
#include "ambient_occlusion_settings.h"
#include "screen_space_settings.h"
#include "volumetric_fog_settings.h"
#include "cloud_settings.h"
#include "shadow_settings.h"
#include "probe_settings.h"
#include "skin_settings.h"
#include "hair_settings.h"
#include "rez_settings.h"
#include "graphics_settings.h"
#include "transparency_settings.h"
#include "avatar_hud.h"
#include "shadows.h"
#include "performance_capture.h"
#include "resource_monitor.h"
#include "reflection_probes.h"
#include "camera.h"
#include "scene_lighting.h"
#include "image.h"
#include "gpu_uploads.h"
#include "deferred_release.h"
#include "pointer_offsets.h"
#include "texture_decode.h"
#include "session_touch.h"
#include "manipulator.h"
#include "particle_frame.h"
#include "avatar_picture.h"
#include "rlv_vision_frame.h"
#include <nvrhi/d3d12.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <fstream>
#include <list>
#include <memory>
#include <map>
#include <algorithm>
#include <optional>
#include <atomic>
#include <mutex>
#include <thread>
#include <span>
#include <unordered_map>
#include <vector>

namespace prism {

class Ui;
class ShaderReload;

struct FrameLighting {
    lighting::Environment environment;
    std::span<const SceneLight> lights;
    std::span<const SceneProbe> probes{};
    std::uint64_t epoch=0;
    bool automatic_probes=false;
    // Callers without change tracking retain periodic static refreshes.
    std::optional<std::uint64_t> static_scene_revision;
    // Fixtures keep fixed exposure; normal viewing enables adaptation.
    bool automatic_exposure=false;
    bool reflection_probes=true;
    std::optional<float> water_height;
    WaterSettings water;
    bool temporal_aa=false;
    // Strength of the sharpening applied after temporal antialiasing, 0 (off) to 1.
    float sharpen=.5f;
    // Fixtures draw face glow only; normal viewing passes the user's settings.
    BloomSettings bloom{.automatic=false};
    // Darkens ambient light where nearby geometry hides the sky. Fixtures draw without it.
    AmbientOcclusionSettings ambient_occlusion{.enabled=false};
    // Fine sun shadows found in the opaque depth, where sun shadows are on. Fixtures draw without them.
    bool contact_shadows=false;
    // Light scattering inside avatar skin. Fixtures draw without it.
    SkinSettings skin{.enabled=false};
    // The region's haze through a volume, shadowed by the sun's shadows. Off by default and for fixtures.
    VolumetricFogSettings volumetric_fog{};
    // The sky's sun, moon and star sprite textures (SkyTextures order), where it names them and they have arrived.
    std::array<std::uint64_t,3> sky_textures{no_texture,no_texture,no_texture};
    // Seconds between refreshes of static reflection probes while what they hold keeps changing
    // (a day cycle, a turning lamp, content arriving). A change after a quiet spell is taken at
    // once. Zero takes every change at once, as fixtures expect.
    float probe_refresh_hold=0;
    // The sky's clouds (src/cloud_field.cpp): off by default and for fixtures.
    CloudFrame clouds{};
    // Under temporal antialiasing, the share of the window's width and height the scene is drawn at; the
    // resolve brings it up to the window's size. 1, the default, draws it at full size.
    float resolution_scale=1;
    // Light found on screen (shaders/screen_space.hlsl): bounced between nearby surfaces, and reflected by
    // smooth ones. Both off by default and for fixtures.
    ScreenGISettings screen_gi{};
    ScreenReflectionSettings screen_reflections{};
    // How faces look while their textures load, and how the textures arrive (shaders/scene.hlsl, rez_surface).
    // Off for fixtures.
    RezSettings rez{.style=RezStyle::off};
    // What stands in the water's surface this frame, for the wakes (WorldScene::water_wakes).
    std::span<const WaterWake> wakes{};
    // How photo mode's depth of field is drawn (Renderer::set_depth_of_field turns it on).
    DepthOfFieldSettings depth_of_field{};
    // The region's or parcel's own Second Life water (water_look), when one is in force; Prism's own water otherwise.
    std::optional<RegionWater> region_water{};
    // How avatar hair is shaded (shaders/scene.hlsl, hair_*). Fixtures draw without it.
    HairSettings hair{.enabled=false};
    // Blur along the camera's and objects' movement (shaders/motion_blur.hlsl). Off by default and for fixtures.
    MotionBlurSettings motion_blur{};
    // What RLV draws over the picture or leaves out of it (rlv_vision.h). Nothing as it stands.
    VisionFrame vision{};
    // The sun's lens flare (shaders/sun_flare.hlsl). Fixtures draw without it.
    SunFlareSettings sun_flare{.enabled=false};
};
struct LightingCounts {
    std::size_t inputs=0,candidates=0,selected=0,projectors=0,maps=0,culled=0,inactive=0,invalid=0,missing_maps=0,dropped=0;
};


class Renderer {
public:
    // Three frame tables, two descriptors per resource, two resource kinds.
    // Leave half the D3D12 heap for ordinary bindings and other passes.
    static constexpr unsigned resource_slot_ceiling=D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1/(3*2*2*2);
    static constexpr unsigned texture_slot_limit=resource_slot_ceiling;
    static constexpr unsigned texture_descriptor_count=2*texture_slot_limit+1;
    enum class Admission { accepted, upload_busy, residency_full, memory_pressure };
    Renderer(HWND window, unsigned width, unsigned height, const Scene& scene, const std::filesystem::path& metrics,
             bool permit_tearing = true, std::size_t mesh_limit = 0, bool indexed_indirect = false,
             bool shader_reload = false);  // rebuild and swap in shaders edited while running (shader_reload.h)
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    std::optional<std::uint64_t> add_mesh(const MeshData& mesh, Admission* admission = nullptr);
    // `skin_reach`: for a skinned mesh with faces of skin, how far behind each vertex its thickness
    // is measured, in mesh units (skin_thickness.h); zero measures none.
    std::optional<std::uint64_t> add_mesh(std::shared_ptr<const MeshData> mesh, Admission* admission = nullptr,
                                      std::shared_ptr<const std::vector<mesh::Influence>> influences = {},float skin_reach = 0);
    void remove_mesh(std::uint64_t handle);
    bool try_remove_mesh(std::uint64_t handle);
    bool has_mesh(std::uint64_t handle) const;
    bool mesh_ready(std::uint64_t handle) const;
    bool index_page_ready(std::uint64_t handle) const;
    bool same_index_page(std::uint64_t a,std::uint64_t b) const;
    std::uint64_t index_page_allocation_bytes() const { return index_page_allocation_bytes_; }
    std::size_t index_page_pending() const;
    void set_test_index_page_budget(std::uint64_t bytes) { index_page_budget_=bytes;test_index_page_budget_=true; }
    void set_test_upload_budget(std::optional<std::uint64_t> bytes) {test_upload_budget_=bytes;}
    std::uint64_t mesh_upload_budget() const {return test_upload_budget_.value_or(upload_memory_.limit()/3);}
    std::uint64_t texture_upload_budget() const {return test_upload_budget_ ? *test_upload_budget_*2 : upload_memory_.limit()/3*2;}
    // Conservative frustum test for streaming priority, not render culling.
    bool mesh_visible(const Instance& instance, const Camera& camera) const;
    unsigned texture_dimension(const Instance& instance,const Camera& camera) const;
    // texture_span: metres of surface one full texture width covers on this instance; 0 when not measured.
    struct StreamingBounds {DirectX::XMFLOAT3 center{};float radius=0;bool known=false;float texture_span=0;};
    StreamingBounds streaming_bounds(const Instance&) const;
    // The rez effect's arrival plays again on every texture shown (Settings > Graphics > Rez effect, Replay).
    void replay_texture_arrivals() {replay_arrivals_=true;}
    // `refines`: the image is a sharper one of a texture already shown, which eases in from it (the rez effect).
    std::optional<std::uint64_t> add_texture(std::shared_ptr<const texture::Image> image, Admission* admission = nullptr, bool urgent = false, bool refines = false);
    bool try_remove_texture(std::uint64_t handle);
    // A ready texture's next smaller copy: its own mips from the second down, copied on the GPU when the next
    // frame is recorded. As an upload is, it is ready once copied (texture_ready); until then the source shows.
    // freed: what removing the source then gives back. None for a texture with no second mip, or whose half
    // would not be whole BC7 blocks. As the old viewer lowers a texture's resolution under pressure, rather
    // than dropping it and asking again.
    struct TextureStep { std::uint64_t handle=0, freed=0; };
    std::optional<TextureStep> step_down_texture(std::uint64_t handle);
    bool texture_ready(std::uint64_t handle) const;
    // False when it is put off: behind the loading screen the swap chain is left alone. Ask again next frame.
    bool resize(unsigned width, unsigned height);
    // Settings > Graphics > Resolution > Frame generation: AMD's swap chain in place of DXGI's, which shows a frame it
    // generates between each two drawn (frame_generation.h), or with dlss_frames 1 to 3, NVIDIA's (streamline.h), which
    // shows that many. A change makes the swap chain again. DLSS falls back to AMD's where Streamline cannot run it; both
    // stay off without their libraries, or without temporal antialiasing and the interface on a frame.
    void set_frame_generation(bool enabled,unsigned dlss_frames=0);
    bool frame_generation() const {return frame_generation_on_ || dlssg_frames_;}
    // For the capture manifest: "fsr", "dlss 2x" and so on, or empty when off.
    std::string frame_generator() const;
    // Settings > Graphics > HDR (doc/hdr.md): scRGB to a display Windows has in HDR mode, the standard picture's white at
    // paper_white nits and the light past it easing toward peak nits (0: the display's own). Off where the window's display is not in HDR mode;
    // whether it is gets checked again as the window moves or the displays change. A change makes the swap chain again.
    void set_hdr(bool enabled,float paper_white,float peak);
    bool hdr() const {return hdr_on_;}
    // Reflex's wait and the frame's start, before the window's messages are taken; nothing unless DLSS frame generation is on.
    void begin_latency_frame();
    // AMD's own view of what it generated from, in place of the generated frames.
    void set_frame_generation_debug(bool on) {frame_generation_debug_=on;}
    void water_terrain(const MeshData&);
    void clear_water_terrain();
    std::optional<DirectX::XMFLOAT3> pick_surface(int x,int y);
    // `normal`: the surface's, facing the eye (renderer space), from a surface pick only.
    struct CameraPick {DirectX::XMFLOAT3 point{},origin{};CameraAnchor anchor;std::optional<DirectX::XMFLOAT3> normal;};
    void queue_camera_focus(int x,int y) {
        world_pointer_.camera_pixel=std::array{x,y};world_pointer_.focus.reset();++world_pointer_.camera_serial;
        world_pointer_.camera_surface=false;world_pointer_.camera_skip.clear();
    }
    // A camera pick (answered by take_camera_focus) that sees through the prims in `skip`, every avatar and the HUD, and
    // gives the surface's normal: build mode's surface snap, which must find what is under the object it is moving.
    void queue_surface_pick(int x,int y,std::vector<SceneId> skip) {
        queue_camera_focus(x,y);std::sort(skip.begin(),skip.end());
        world_pointer_.camera_skip=std::move(skip);world_pointer_.camera_surface=true;
    }
    void cancel_camera_focus() {world_pointer_.camera_pixel.reset();world_pointer_.focus.reset();++world_pointer_.camera_serial;}
    // A click or a camera pick is read back from the GPU. By default the frame that draws it waits
    // for that, twenty to thirty milliseconds with frames queued; with `wait` false the answer comes
    // with a later frame, and camera_focus_pending says whether one asked for is still on its way.
    void set_pointer_wait(bool wait) {pointer_wait_=wait;}
    // The physical sky's last summary read back from the GPU (physical_sky.hlsl, summary): first the sky's
    // gain, how far it falls back to Second Life's sky, and the glow's gain; then the mean brightness of the
    // raw physical sky over the upper half of the sky, Second Life's away from the sun, and the number of
    // samples on the glow's ring and away from the sun; then the sky's linear radiance averaged just above the
    // horizon and overhead; then the sky's gain per channel. Read from finished frames; zero until one has been.
    std::array<DirectX::XMFLOAT4,5> physical_sky_summary() const {return physical_sky_summary_;}
    // The cloud texture the last frame with clouds drew with: "asset" (the sky's own), "stand-in" (renderer_clouds.cpp,
    // until it arrives) or "none" when no frame has drawn clouds.
    const char* cloud_texture_source() const {return cloud_texture_source_ ? cloud_texture_source_ : "none";}
    bool camera_focus_pending() const {
        return world_pointer_.camera_pixel || (world_pointer_.pending && world_pointer_.camera_pick && world_pointer_.submitted_serial==world_pointer_.camera_serial);
    }
    std::optional<CameraPick> take_camera_focus();
    // The camera the last finished frame was drawn with (renderer space), for turning a pixel into a ray.
    std::optional<Camera> drawn_camera() const {return depth_camera_;}
    bool depth_visible(int x,int y,float depth);
    // Picks what is under a pixel. With `transparent` it takes the nearest face whatever its transparency, so a right click
    // reaches an invisible vendor or payment prim in front of what it stands for; without it, clicks pass through such faces.
    void select_object(int x,int y,bool transparent=false) { selection_pixel_=std::array{x,y};selection_transparent_=transparent; }
    void clear_selection() { highlight_object({});selected_part_=0; }
    void highlight_object(SelectionKey key) { selection_=key;selection_pixel_.reset(); }
    SelectionKey selected_object() const { return selection_; }
    SceneId selected_part() const {return selected_part_;}
    // Selects a linkset and the prim of it that was picked (as a click on that prim would).
    void highlight_part(SelectionKey key,SceneId part) {selection_=key;selected_part_=part;selection_pixel_.reset();}
    // The same, as a click resolved without the picture (a light's or probe's icon): take_selection_pick answers for it.
    void pick_part(SelectionKey key,SceneId part) {highlight_part(key,part);selection_picked_=true;}
    // Narrows the selection outline: to the picked faces (prim, face) when there are any, else to one prim, else none.
    void set_selection_filter(SceneId part,std::vector<std::pair<SceneId,std::uint32_t>> faces) {outline_part_=part;outline_faces_=std::move(faces);}
    // No selection outline in the next frame drawn (while a build handle is held, so the object is seen as it moves).
    void hide_selection_outline() {outline_hidden_=true;}
    // Other selected objects (Shift+click), outlined with the selection: linksets, or one prim of one when `part` is set.
    struct Selected {SelectionKey key;SceneId part=0;bool operator==(const Selected&) const = default;};
    // Kept by root, so each instance finds its own among thousands (About Land's Show).
    void set_more_selected(std::vector<Selected> more) {std::sort(more.begin(),more.end(),[](const Selected& a,const Selected& b){return a.key.root<b.key.root;});more_selected_=std::move(more);}
    // True once after a select_object click has been resolved, whatever it landed on (or nothing).
    bool take_selection_pick() {return std::exchange(selection_picked_,false);}
    // Build-mode handles (manipulator.h): triangles in world coordinates, drawn over every frame until replaced.
    void set_overlay(std::vector<build::OverlayVertex> vertices) {overlay_=std::move(vertices);}
    // The same for a HUD object's handles: in HUD space, drawn over the HUD with its projection.
    void set_hud_overlay(std::vector<build::OverlayVertex> vertices) {hud_overlay_=std::move(vertices);}
    // Scales the HUD about the screen's centre (avatar::hud::View::zoom). Below 1 the screen's edges are outlined.
    void set_hud_zoom(float zoom) {hud_zoom_=zoom;}
    // Attached HUDs are neither drawn nor picked while hidden.
    void set_huds_hidden(bool hidden) {huds_hidden_=hidden;}
    // Mouselook: the player's head (Instance::avatar_head) is left out of the view, its shadow kept.
    void set_first_person(bool on) {first_person_=on;}
    // Photo mode's transparent background: only the player's avatar is in the view (every avatar where the player has
    // none, and every object where there is no avatar), over a grid that stands for what the saved picture leaves transparent. Everything else
    // still casts its shadows and fills the reflection probes, so the avatar is lit as it was. A scene-only capture
    // (draw's capture_scene_only) then has the avatar's own colour, with how much of each pixel it covers as alpha.
    void set_cutout(bool on) {cutout_=on;}
    // Photo mode's lens (shaders/depth_of_field.hlsl): the view's focal length before a frame 24 mm tall, opened to
    // that f-number and focused `focus` metres along the view. What is nearer or farther is blurred as that lens
    // would blur it. An f-number of 0 is no lens: everything is sharp, as outside photo mode. It needs the
    // antialiasing and the transparency lists, and turns both on.
    void set_depth_of_field(float f_number,float focus) {lens_aperture_=f_number;lens_focus_=focus;}
    // Photo mode's look, applied as the frame is tone mapped (shaders/tonemap.hlsl); the defaults change nothing.
    void set_photo_grade(const PhotoGrade& grade) {photo_grade_=bounded_photo_grade(grade);}
    // Build > Show Transparent: blended faces are tinted red and fully transparent ones drawn, red, as well, and reflection
    // probes' volumes, blue.
    void set_show_transparent(bool show) {show_transparent_=show;}
    bool show_transparent() const {return show_transparent_;}
    // Script particles to draw in lit frames until replaced (renderer_particles.cpp). Swapped in: `frame` gets
    // back the previous frame's buffers to fill next time.
    void set_particles(ParticleFrame& frame) {std::swap(particles_,frame);}
    struct HudPick {SceneId id=0;unsigned face=0;};
    std::optional<HudPick> pick_hud(int x,int y);
    bool hover_hud(int x,int y);
    enum class WorldHover { none, touch, commerce, sit };
    struct WorldTouchPick {
        SceneId id=0;
        std::uint64_t identity=0;
        session::TouchSurface surface;
        WorldHover action=WorldHover::touch;
    };
    WorldHover hover_world_action(int x,int y);
    // What the last hover answer was for: its prim and surface, and the prim of a HUD. Nothing (id 0) when there was none.
    const WorldTouchPick& hovered_world() const {return world_pointer_.hovered;}
    SceneId hovered_hud() const {return attachment_hud_.hovered ? attachment_hud_.hovered_id : 0;}
    // `any_face`: the texture picker's eyedropper, which picks any face of a world object, touchable or not.
    // any_face picks any world face, touchable or not; worn adds the agent's own attachments (Select face).
    void queue_world_touch(int x,int y,bool any_face=false,bool worn=false) { world_pointer_.click_pixel=std::array{x,y}; world_pointer_.click_any=any_face; world_pointer_.click_worn=worn; }
    void cancel_world_touch();
    std::optional<WorldTouchPick> take_world_touch();
    avatar::hud::View hud_view() const {return attachment_hud_.view;}
    std::vector<std::uint8_t> draw(InstanceView instances, const Camera& camera,
                                   double seconds, double interval_ms, bool capture, bool vsync, Ui* ui = nullptr,
                                   bool capture_scene_only = false, const FrameLighting* lighting = nullptr,
                                   std::optional<std::chrono::steady_clock::time_point> app_prepare_start = std::nullopt);
    // Retire completed frames without submitting a new one (for minimized or idle windows).
    PerformanceCapture& performance_capture() { return performance_capture_; }
    // Detailed per-frame timing: during a capture, and while the resource monitor is open.
    bool diagnostics_enabled() const {return metrics_file_.is_open() || performance_capture_.recording() || monitor::ResourceMonitor::instance().active();}
    void set_shadow_mode(shadows::Mode mode) {if(shadow_mode_!=mode){shadow_mode_=mode;probe_content_pending_=true;}}
    void set_light_culling(bool enabled) {light_culling_enabled_=enabled;}
    void set_probe_shadow_reuse(bool enabled) {probe_shadow_reuse_enabled_=enabled;}
    // Projector shadows fade in and out as lights gain and lose a slot; fixtures that draw single
    // frames turn the fade off so a shadow is whole from its first frame.
    void set_projector_shadow_fade(bool enabled);
    // Which projectors get a shadow: by how much of the picture their light falls on (on), or by the size of their
    // lit volume on screen as before 2026-11-28 (off) (agent switch debug.projector_coverage; doc/projector-shadows.md).
    void set_projector_coverage(bool enabled);
    shadows::Mode shadow_mode() const {return shadow_mode_;}
    // Filtering of sun shadows on the main view's opaque faces, and what contact shadows spend.
    // Whether contact shadows run at all is the frame's (FrameLighting::contact_shadows).
    void set_shadow_settings(const ShadowSettings& settings) {shadow_settings_=bounded_shadow_settings(settings);}
    const ShadowSettings& shadow_settings() const {return shadow_settings_;}
    // What probe faces hold (ProbeSettings). A change has the static probes captured again.
    void set_probe_settings(const ProbeSettings& settings) {
        if(const auto bounded=bounded_probe_settings(settings);!(bounded==probe_settings_)) {probe_settings_=bounded;probe_content_pending_=true;}
    }
    // The diagnostic that leaves classes of blended face out of the main view (TransparencySettings).
    void set_transparency_settings(const TransparencySettings& settings) {transparency_settings_=bounded_transparency_settings(settings);}
    void set_occlusion_enabled(bool enabled) {occlusion_enabled_=enabled;occlusion_idle_=occlusion_rest_=0;}
    // Lets occlusion culling rest where it finds nothing to hide (Renderer::draw). Off for fixtures,
    // which expect it on every frame.
    void set_occlusion_adaptive(bool enabled) {occlusion_adaptive_=enabled;occlusion_idle_=occlusion_rest_=0;}
    void set_gpu_visibility(bool enabled) {gpu_visibility_=enabled;}
    // Off: every frame matches every instance to its retained object again, as before 2026-11-21.
    // For comparing the two in one session (agent switch debug.incremental_matching).
    void set_incremental_matching(bool enabled) {incremental_matching_=enabled;}
    // An impostor capture's parts at the end of the draw's list (on) or where they stood in the scene's (off, as
    // before 2026-11-23), for comparing the two in one session (agent switch debug.impostor_capture_tail).
    void set_impostor_capture_tail(bool enabled) {impostor_capture_tail_=enabled;}
    // Impostor preparation looks again only at the avatars whose parts the scene's list says changed (on), or at
    // every part of every avatar each frame (off) (agent switch debug.impostor_groups).
    void set_impostor_groups(bool enabled) {impostor_groups_=enabled;}
    // An impostor whose avatar changed, or has a part not ready, stays as it was last captured until it is
    // captured again (on), or is drawn as its parts meanwhile (off, as before 2026-11-23) (agent switch
    // debug.impostor_keep_stale).
    void set_impostor_keep_stale(bool enabled) {impostor_keep_stale_=enabled;}
    // Impostors that hold still while the camera moves (on): a capture's texture reused and not made again, a
    // quad that keeps its identity, a size that is not changed at every boundary, and an avatar out of view that
    // keeps its capture and stays out of the list. Off: as before 2026-11-23 (agent switch debug.impostor_steady).
    void set_impostor_steady(bool enabled) {impostor_steady_=enabled;}
    // An avatar out of view and more than 6 m away is out of the list whether or not it has a capture (on), or
    // only with one (off) (agent switch debug.impostor_away_hidden; needs debug.impostor_steady).
    void set_impostor_away_hidden(bool enabled) {impostor_away_hidden_=enabled;}
    // An avatar that comes into view with no capture to show (none, or one from the other side of it) is left
    // out for up to 0.3 s while it waits for one (on), or drawn as its parts meanwhile (off) (agent switch
    // debug.impostor_defer; needs debug.impostor_steady).
    void set_impostor_defer(bool enabled) {impostor_defer_=enabled;}
    // While the camera moves fast no avatar joins those in full (on), or the nearest in view are in full every
    // frame (off) (agent switch debug.impostor_settle; needs debug.impostor_steady).
    void set_impostor_settle(bool enabled) {impostor_settle_=enabled;}
    // A mesh that became ready, was paged or was removed has the places that use it matched again (on), or
    // every object (off, as before 2026-11-23) (agent switch debug.mesh_event_matching).
    void set_mesh_event_matching(bool enabled) {mesh_event_matching_=enabled;}
    // Off: the draw's pooled passes run on avatar::Pool, as before 2026-11-21 (fork_join.h says what changed).
    // For comparing the two in one session (agent switch debug.draw_fork_join).
    void set_draw_fork_join(bool enabled) {draw_fork_join_=enabled;}
    // Off: the draw's pooled passes divide the instances into equal ranges, not ranges of equal time
    // (agent switch debug.draw_balance).
    void set_draw_balance(bool enabled) {draw_balance_=enabled;}
    // Off: a diagnostic. The pooled per-instance pass runs twice and reports the second run, which reads what the
    // first has just read on the same thread (agent switch debug.instance_pass_once).
    void set_instance_pass_once(bool enabled) {instance_pass_once_=enabled;}
    // Off: the draw checks every skin pose's bounds and section centres finite, whether or not the pose's maker
    // already has (SkinPose::bounds_checked; agent switch debug.pose_bounds_check).
    void set_pose_bounds_check(bool enabled) {pose_bounds_check_=enabled;}
    // Off: every skinned instance's outfit openness slot is looked up in the table each frame, not taken from its
    // list place (agent switch debug.open_slot_places).
    void set_open_slot_places(bool enabled) {open_slot_places_=enabled;}
    // Off: where there is water, blended faces are drawn once for each side of its surface, as before 2026-11-22
    // (agent switch debug.blended_once).
    void set_blended_once(bool enabled) {blended_once_=enabled;}
    // Off: the main view's single-sided blended faces are drawn two-sided into the lists, their back faces dropped by
    // the shader, as before 2026-12-03 (agent switch debug.blend_cull).
    void set_blend_cull(bool enabled) {blend_cull_=enabled;}
    // Off: the far side's composite walks every pixel's list, not only where a fragment beyond the water was
    // stored, as before 2026-12-03 (agent switch debug.far_flags).
    void set_far_flags(bool enabled) {far_flags_=enabled;}
    // Off: High volumetric clouds march every pixel of their target each frame, not one of each 2 x 2 in turn, as
    // before 2026-12-03 (agent switch debug.cloud_high_quarter).
    void set_cloud_high_quarter(bool enabled) {cloud_high_quarter_=enabled;}
    // Off: every lit pixel works the physical sky's haze out from the sky tables itself and does not read the haze
    // table, as before 2026-12-04 (agent switch debug.haze_table).
    void set_haze_table(bool enabled) {haze_table_=enabled;}
    // Comparison switches of scene.hlsl's shade: rejected fragments leave before the lighting, and legacy faces
    // turned from the sun do not look for its shadow. Off puts back what ran before 2026-12-04.
    void set_reject_early(bool enabled) {reject_early_=enabled;}
    // Comparison switches of the sun's shadow maps (2026-12-04). shadow_reach off: every caster inside one of the
    // view's own maps is drawn into it, whether or not its shadow can reach what the view shows
    // (shadows::Receivers). shadow_ring_parts off: a cached ring is drawn whole in one frame, not a part of its
    // casters a frame. shadow_ring_idle off: a ring is drawn again at its interval whether or not anything in it
    // changed. shadow_ring_avatars off: an avatar past the first ring's radius has the rings it is in drawn again
    // at every interval, as before 2026-12-06, not when it leaves its place (settle_caster).
    void set_shadow_reach(bool enabled) {shadow_reach_=enabled;}
    void set_shadow_ring_parts(bool enabled) {shadow_ring_parts_=enabled;}
    void set_shadow_ring_idle(bool enabled) {shadow_ring_idle_=enabled;}
    void set_shadow_ring_avatars(bool enabled) {shadow_ring_avatars_=enabled;}
    // Off: a map's texels lie whole texels from the world's origin in the light's plane, as before 2026-12-13, and
    // slide across the world as the sun turns (shadows::Grid).
    void set_shadow_grid_hold(bool enabled) {shadow_grid_hold_=enabled;}
    void set_sun_skip(bool enabled) {sun_skip_=enabled;}
    // Measurement only (the opaque stage in Renderer::draw): false times the opaque pass with no hidden fragment
    // shaded, and with no fragment shaded at all.
    void set_opaque_hidden(bool enabled) {opaque_hidden_=enabled;}
    void set_opaque_shading(bool enabled) {opaque_shading_=enabled;}
    // Off: the blended faces' fill shades every pixel, not 2 x 2 blocks in the tiles where the last frame's lists
    // were deep (agent switch debug.blend_coarse).
    void set_blend_coarse(bool enabled) {blend_coarse_=enabled;}
    // Variable-rate shading of the main view's opaque faces (Settings > Graphics > Resolution): tiles where the last
    // frame's picture varied less than the threshold between neighbouring pixels are shaded 2 wide, 2 tall or both
    // (shaders/opaque_rate.hlsl). Nothing changes without hardware support for a shading rate image.
    void set_variable_rate_shading(bool enabled,float threshold) {variable_rate_shading_=enabled;shading_rate_threshold_=threshold;}
    // NVIDIA DLSS in place of temporal antialiasing's resolve (src/dlss.h, Settings > Graphics > Antialiasing), where the
    // GPU and driver have it; photo mode's cut-out and lens keep the viewer's own. Off until a frame asks for it.
    void set_dlss(bool enabled) {dlss_wanted_=enabled;}
    // Whether the last frame was upscaled by DLSS.
    bool dlss_active() const {return dlss_drawn_;}
    // On: the thread that draws and the draw's pool run one step above normal priority, ahead of the avatar pose
    // workers that run beside them (agent switch debug.draw_priority).
    void set_draw_priority(bool enabled) {draw_priority_=enabled;}
    // Off: the walk that hands out palette, morph and section-centre slots reads every instance in view, its mesh,
    // its pose and its retained object itself, not what a pooled pass gathered of them (agent switch debug.objects_gather).
    void set_objects_gather(bool enabled) {objects_gather_=enabled;}
    // Off: every palette's expansion job is found from its pose on the render thread, not by the gather (agent
    // switch debug.palette_gather; it needs the gather).
    void set_palette_gather(bool enabled) {palette_gather_=enabled;}
    // Off: the places that keep their openness slot are confirmed by a walk on the render thread, not in the
    // gather (agent switch debug.open_slots_pooled; it needs the gather and the slots by place).
    void set_open_slots_pooled(bool enabled) {open_slots_pooled_=enabled;}
    // Off: the sums that decide GPU visibility are taken by a walk on the render thread (agent switch debug.admit_pooled).
    void set_admit_pooled(bool enabled) {admit_pooled_=enabled;}
    // On: each instance's prepared record is reset by the pooled pass that fills it, not by a walk on the render
    // thread before it (agent switch debug.prepared_reset_in_pass).
    void set_prepared_reset_in_pass(bool enabled) {prepared_reset_in_pass_=enabled;}
    // Off: the water's planar reflection is drawn whenever the water plane is in view, whether or not any
    // water shows (agent switch debug.water_visibility).
    void set_water_visibility(bool enabled) {water_visibility_=enabled;}
    // Per-pixel sorted transparency in the lit main view; off restores per-face sorted blending.
    void set_exact_transparency(bool enabled) {exact_transparency_=enabled;}
    // The depth-only pass that hides fragments behind blended faces that are opaque where drawn.
    void set_transparency_cover(bool enabled) {transparency_cover_=enabled;}
    void set_gpu_skin_palettes(bool enabled) {gpu_skin_palettes_=enabled;}
    void set_cross_page_indirect(bool enabled) {cross_page_indirect_=enabled;}
    bool occlusion_enabled() const {return occlusion_enabled_;}
    // The scene objects the last frame's occlusion pass hid from the main view, sorted; none while it rests or is
    // off. The texture scan counts them out of view, as the old viewer gives an occluded drawable's faces no area.
    std::vector<SceneId> occluded_objects() const {std::lock_guard lock(occluded_lock_);return occluded_objects_;}
    nlohmann::json performance_device() const;
    // The graphics card for Help > About Prism: its name, driver version and dedicated memory in bytes.
    struct AdapterSummary {std::string name,driver;std::uint64_t memory=0;};
    AdapterSummary adapter_summary() const;
    GraphicsSupport graphics_support() const;
    void set_app_metrics(const Metrics& m) { app_metrics_=m; }
    void poll_completed();
    void finish();
    void set_scene_update_ms(double value) { scene_update_ms_=value; }
    unsigned width() const { return width_; }
    unsigned height() const { return height_; }
    std::uint64_t uploaded_bytes() const { return total_uploaded_; }
    std::uint64_t upload_latency_us() const { return upload_latency_us_; }
    std::uint64_t max_upload_latency_us() const { return max_upload_latency_us_; }
    std::uint64_t upload_deferrals() const { return upload_deferrals_; }
    std::uint64_t pending_upload_bytes() const { std::lock_guard lock(resources_); return pending_bytes_; }
    std::uint64_t remaining_upload_bytes() const { return remaining_upload_bytes_; }
    std::size_t retired_count() const { return retired_.size(); }
    std::uint64_t live_mesh_bytes() const { return live_bytes_; }
    std::uint64_t mesh_budget() const { return mesh_budget_; }
    void set_test_mesh_budget(std::optional<std::uint64_t> bytes) {
        test_mesh_budget_=bytes.has_value();if(bytes)mesh_budget_=*bytes;else next_texture_budget_sample_={};
    }
    std::uint64_t retired_mesh_bytes() const { return retired_bytes_; }
    std::size_t live_mesh_count() const;
    std::uint64_t live_texture_bytes() const { std::lock_guard lock(resources_); return live_texture_bytes_; }
    std::uint64_t retired_texture_bytes() const { return retired_texture_bytes_; }
    std::uint64_t live_texture_allocation_bytes() const { std::lock_guard lock(resources_); return live_texture_allocation_bytes_; }
    std::uint64_t retired_texture_allocation_bytes() const { return retired_texture_allocation_bytes_; }
    // `blocks`: BC1 or BC7 storage (see texture::compress_image) instead of RGBA8.
    std::uint64_t texture_allocation_bytes(unsigned width, unsigned height,unsigned mip_levels=1,texture::Blocks blocks=texture::Blocks::none) const;
    std::uint64_t queued_texture_bytes() const { std::lock_guard lock(resources_); return queued_texture_bytes_; }
    std::uint64_t texture_uploaded_bytes() const { return texture_uploaded_bytes_; }
    std::uint64_t last_texture_staging_reserved() const { return last_texture_staging_reserved_; }
    std::uint64_t texture_budget() const { std::lock_guard lock(resources_); return texture_budget_; }
    std::uint64_t texture_budget_usage() const { std::lock_guard lock(resources_); return texture_budget_usage_; }
    std::uint64_t texture_budget_reported() const { std::lock_guard lock(resources_); return texture_budget_reported_; }
    bool texture_budget_sampled() const { return texture_budget_sampled_; }
    bool can_admit_texture(std::uint64_t bytes) const;
    void set_test_texture_budget(std::optional<std::uint64_t> bytes);
    std::size_t live_texture_count() const;
    std::size_t texture_capacity() const {std::lock_guard lock(resources_);return texture_capacity_;}
    std::uint64_t dropped_draws() const { return dropped_draws_; }
    const LightingCounts& lighting_counts() const { return lighting_counts_; }
    unsigned ready_probe_count() const {return probes_->ready_count();}
    void set_max_full_avatars(unsigned count) {max_full_avatars_=count>64 ? 64 : count;}
    // stale: of `cached`, those shown as last captured while their avatar waits to be captured again. held: out
    // of view, their capture kept. away: out of view and out of the list, with a capture or without.
    // pending: in view and left out of the list until captured.
    struct ImpostorCounts {unsigned full=0,cached=0,stale=0,held=0,away=0,pending=0,captures=0,fallbacks=0,bounds_reused=0,bounds_rebuilt=0;std::uint64_t bytes=0;};
    const ImpostorCounts& impostor_counts() const {return impostor_counts_;}
    std::span<const SceneId> impostor_avatars() const;
    std::span<const SceneId> impostor_refreshes() const;
    // Pictures of avatar draw groups (avatar_picture.h), drawn over the next frames once the group's
    // meshes are resident; results arrive a frame or two later. Instances marked avatar_preview are
    // never drawn anywhere else. Any thread.
    void capture_avatar_pictures(std::vector<AvatarPictureCapture>);
    void cancel_avatar_pictures();
    std::vector<AvatarPictureResult> take_avatar_pictures();
    std::uint64_t completed_probe_captures() const {return probes_->completed_captures();}
    nvrhi::IDevice* device() const { return device_; }
    nvrhi::FramebufferInfo framebuffer_info() const { return framebuffers_[0]->getFramebufferInfo(); }
    // Pipelines being built on the workers: how many of how many are done. Any thread.
    std::optional<std::pair<std::size_t,std::size_t>> pipeline_progress() const;
    // The workers start on the pipelines the constructor queued. Called once the interface has made its own, which
    // would otherwise wait behind them (ShaderReload::hold_build); the first draw starts them if nothing else has.
    void start_pipelines();
    // Meanwhile draw shows the loading screen (interactive sessions) instead of waiting for them.
    void set_loading_screen(bool on) {loading_screen_=on;}
    // Dev > Rebuild shaders: every pipeline built again, from the next draw.
    void rebuild_shaders() {rebuild_requested_=true;}

private:
    bool finish_pipelines(bool wait);
    // Remaking the swap chain waits for every pipeline being built. Behind the loading screen that wait would be a
    // window with nothing drawn in it, so resize, frame generation and HDR leave it until the build is done.
    bool swap_chain_held() const;
    void start_rebuild();
    void draw_loading(Ui& ui,bool vsync);
    std::atomic<bool> rebuild_requested_{false};
    bool loading_screen_=false,rebuild_error_=false;
    unsigned cache_kinds_=0;  // driver shader caches turned off for a rebuild
    std::optional<float> sample_depth(int x,int y,nvrhi::ITexture* from);
    struct ImpostorState;
    InstanceView prepare_impostors(InstanceView,const Camera&,double,const FrameLighting*);
    struct PictureState;
    // renderer_pictures.cpp: take hidden avatars out of the view, add this frame's picture captures back
    // (as impostor captures), copy them out after the capture pass, and read finished ones back.
    InstanceView prepare_pictures(InstanceView);
    InstanceView add_picture_captures(InstanceView);
    void record_picture_readbacks(nvrhi::ICommandList*);
    void submit_pictures();
    void poll_pictures();
    unsigned max_full_avatars_=0;
    ImpostorCounts impostor_counts_;
    struct ShadowState;
    struct IndirectState;
    struct OcclusionState;
    struct Messages : nvrhi::IMessageCallback {
        std::atomic_bool error{false};
        void message(nvrhi::MessageSeverity severity, const char* text) override;
        // The failure to report: what was being checked, and the last error NVRHI gave, which says why.
        std::string describe(const char* what);
        std::mutex lock;std::string last;
    } messages_;
    // Whether a mesh or a texture has been uploaded: set by the thread that draws, asked by the
    // application's (mesh_ready, texture_ready), which may be working beside a draw.
    struct SharedFlag {
        std::atomic<bool> value{false};
        SharedFlag()=default;
        SharedFlag(bool v):value(v) {}
        SharedFlag(const SharedFlag& other):value(other.value.load(std::memory_order_relaxed)) {}
        SharedFlag& operator=(const SharedFlag& other) {value.store(other.value.load(std::memory_order_relaxed),std::memory_order_relaxed);return *this;}
        SharedFlag& operator=(bool v) {value.store(v,std::memory_order_release);return *this;}
        operator bool() const {return value.load(std::memory_order_acquire);}
    };
    struct IndexPage {
        struct Entry { std::uint64_t mesh=0; std::uint32_t offset=0, size=0, copied=0; };
        nvrhi::BufferHandle buffer;
        std::vector<Entry> entries;
        std::uint64_t allocation=0;
        DirectX::XMUINT4 view{};
        std::size_t current=0;
        // Live meshes whose indices are in this page. At none, frame slots let go of it.
        unsigned users=0;
    };
    struct GpuMesh {
        std::shared_ptr<GpuUploads::Request> upload;
        nvrhi::BufferHandle vertices, indices, weights;
        DirectX::XMUINT4 index_view{};
        unsigned palette_size=0;
        std::uint32_t morph_ranges=0,morph_deltas=0;
        std::shared_ptr<IndexPage> index_page;
        std::uint32_t page_first_index=0;
        std::uint32_t index_count = 0,vertex_count = 0;
        std::uint64_t bytes = 0;
        SharedFlag ready;
        std::vector<MeshSection> sections;
        std::vector<DirectX::XMFLOAT3> section_centers;
        std::vector<OccluderTriangle> occluders;
        DirectX::XMFLOAT3 bounds_center{};
        float bounds_radius = 0;
        float texture_span = 0;
    };
    struct PendingUpload {
        unsigned index; std::shared_ptr<GpuUploads::Request> request;
        std::chrono::steady_clock::time_point enqueued=std::chrono::steady_clock::now();
    };
    struct Retired { std::uint64_t serial; GpuMesh mesh; };
    struct MeshSlot { std::optional<GpuMesh> mesh; std::uint32_t generation = 0; };
    // The rez effect's view of a texture, kept by the thread that draws: world_clock::raw() when its upload
    // completed, and when a face first drew it (below zero: not yet). `refines`: add_texture's.
    struct GpuTexture { std::shared_ptr<GpuUploads::Request> upload; nvrhi::TextureHandle texture; std::uint64_t bytes = 0, allocation_bytes = 0; SharedFlag ready;
        float ready_at = 0, shown_at = -1; bool refines = false; };
    struct TextureSlot { std::optional<GpuTexture> texture; std::uint32_t generation = 0; };
    struct TextureUpload { unsigned index; std::shared_ptr<GpuUploads::Request> request;
        std::chrono::steady_clock::time_point enqueued=std::chrono::steady_clock::now(); };
    struct RetiredTexture { std::uint64_t serial; GpuTexture texture; };
    struct Frame {
        nvrhi::CommandListHandle commands;
        nvrhi::EventQueryHandle done;
        nvrhi::TimerQueryHandle timer, renderer_timer;
        nvrhi::TimerQueryHandle ui_timer, blur_timer;
        nvrhi::BindingSetHandle lighting_binding,terrain_binding;
        nvrhi::BufferHandle skin_palette;
        nvrhi::BufferHandle morph_buffer;
        std::vector<MorphParameters> morphs;
        std::vector<DirectX::XMFLOAT4X4> skin_matrices;
        struct SkinUpload {unsigned destination,source,count;};
        std::vector<SkinUpload> skin_uploads;
        unsigned skin_matrix_count=0;
        PointerOffsets skin_offsets; // palette vector -> first matrix in this frame's palette buffer
        std::map<std::uint64_t,nvrhi::BindingSetHandle> skin_bindings;
        std::vector<std::shared_ptr<IndexPage>> index_pages;
        std::vector<nvrhi::BufferHandle> visibility_index_buffers;
        std::vector<nvrhi::BufferHandle> index_copy_sources;
        std::array<nvrhi::TimerQueryHandle,gpu_stage_count> stage_timers;
        Metrics metrics;
        std::uint64_t upload_peak=0,upload_written=0;
        std::chrono::steady_clock::time_point upload_trim_at{};
        // timed: the frame, renderer and interface timers ran (diagnostics, or Settings > Graphics > Feature cost).
        bool pending = false, diagnostics = false, timed = false, ui_used = false, blur_used = false;
    };

    void poll_uploads(nvrhi::ICommandList*);
    void make_targets();
    void release_targets();
    void make_temporal_aa();
    nvrhi::FramebufferHandle prepare_hud(nvrhi::IFramebuffer*,std::span<const nvrhi::BindingLayoutHandle>);
    void make_shadow_pipelines();
    // The projector shadow atlas at this size, and every binding that reads it.
    void make_projector_atlas(unsigned width,unsigned height);
    // The hair depth atlas (hair_depth.h) at full size or a texel, and every binding that reads it.
    void make_hair_depth_atlas(bool full);
    // The shadow receive set, wherever it is made: the sun's, the projectors' and hair's maps as receivers read them.
    void make_receive_bindings();
    nvrhi::BindingSetDesc shadow_receive_items() const;
    void make_tone_binding();
    void make_bloom();
    void draw_sun_flare(nvrhi::ICommandList*,const FrameLighting&,const DirectX::XMMATRIX& relative_view_projection,
        const DirectX::XMMATRIX& projection,nvrhi::ITexture* depth); // over the finished bloom
    void make_ambient_occlusion();
    void make_contact_shadows();
    // The window's swap chain: AMD's while frame generation is on, else DXGI's.
    void make_swapchain();
    void make_frame_generation_targets(nvrhi::ITexture* motion);
    void make_screen_space(bool bounce,bool reflections);
    void make_skin();
    void make_ui_target();
    void wait_for_present();
    double complete(Frame& frame, bool wait);
    void collect_retired();
    void collect_index_pages();
    void prepare_index_pages(Frame& frame,nvrhi::ICommandList* commands);
    void update_texture_budget();
    nvrhi::IBindingSet* material_binding(const FaceMaterial& material);
    void trim_material_bindings(std::size_t limit);
    void validate();
    // Ends the viewer with what failed and, in words a tester can pass on, why: the driver reset, the card ran out of
    // memory, and so on, from the device's removal reason where it was removed.
    [[noreturn]] void device_failed(const char* what,HRESULT result);
    bool valid_palette(const SkinPose&);
    void invalidate_indirect_texture(std::uint64_t handle);
    // A ready texture as a face draws it, for the rez effect: when it arrived (world_clock::raw(); far in the past
    // for one that waited unseen, so nothing plays) and 1 when it refines an image shown before. The first call
    // fixes the arrival: then, if the upload completed within a second, else long ago.
    DirectX::XMFLOAT2 texture_arrival(std::uint64_t handle);
    // The meshes, textures or index pages the retained indirect scene refers to changed.
    void invalidate_indirect_resources();
    void account_uploads();

    PerformanceCapture performance_capture_;
    Metrics app_metrics_;
    double scene_update_ms_=0;
    HWND window_ = nullptr;
    unsigned width_ = 0, height_ = 0;
    // The scene's size: the window's, or smaller under resolution scaling (FrameLighting::resolution_scale),
    // which temporal antialiasing brings back up to the window. Everything up to its resolve is drawn at
    // this size; what follows it, and the interface, at the window's.
    unsigned scene_width_=0,scene_height_=0;
    float resolution_scale_=1;
    // Changes with the TAA sampler's mip bias, which follows the resolution scale; 0 stands for the plain sampler.
    std::uint32_t taa_sampler_generation_=1;
    void make_taa_sampler();
    std::size_t mesh_limit_=0,texture_capacity_=0;
    bool automatic_mesh_limit_=true;
    Microsoft::WRL::ComPtr<IDXGIFactory6> factory_;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> memory_adapter_;
    Microsoft::WRL::ComPtr<ID3D12Device> native_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_,copy_queue_;
    Microsoft::WRL::ComPtr<ID3D12Fence> present_fence_;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapchain_;
    struct Event { HANDLE handle = nullptr; ~Event() { if (handle) CloseHandle(handle); } } present_event_;
    nvrhi::DeviceHandle device_;
    std::unique_ptr<ShaderReload> shader_reload_;
    std::unique_ptr<GpuUploads> uploader_;
    std::unique_ptr<class GpuSkinPalette> gpu_skin_;
    bool gpu_skin_palettes_=true;
    struct PreparationState;
    std::unique_ptr<PreparationState> preparation_;
    std::unique_ptr<IndirectState> indirect_;
    std::unique_ptr<ReflectionProbes> probes_;
    std::unique_ptr<class WaterRenderer> water_;
    std::unique_ptr<ImpostorState> impostors_;
    // After device_: its GPU objects must go before the device does.
    std::unique_ptr<PictureState> pictures_;
    std::unique_ptr<OcclusionState> occlusion_;
    std::unique_ptr<ShadowState> shadows_;
    struct ProjectorShadowState;
    std::unique_ptr<ProjectorShadowState> projector_shadows_;
    struct HairDepthState;
    std::unique_ptr<HairDepthState> hair_depth_;
    struct TemporalAA;
    std::unique_ptr<TemporalAA> temporal_aa_;
    struct Bloom;
    std::unique_ptr<Bloom> bloom_;
    struct AmbientOcclusion;
    std::unique_ptr<AmbientOcclusion> ambient_occlusion_;
    struct ContactShadows;
    std::unique_ptr<ContactShadows> contact_shadows_;
    std::unique_ptr<class FrameGeneration> frame_generation_; // AMD's libraries, once loaded
    // wanted: what was last asked for, so a refusal is not tried again every frame.
    bool frame_generation_on_=false,frame_generation_wanted_=false,frame_generation_debug_=false;
    // NVIDIA's frame generation, on NVIDIA GPUs that run it: Streamline is loaded before the queues, which are made through it.
    std::unique_ptr<class Streamline> streamline_;std::string streamline_refusal_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> streamline_queues_[2]; // its proxies of queue_ and copy_queue_
    unsigned dlssg_frames_=0,dlssg_wanted_=0; // generated frames per drawn one while its swap chain is the window's
    unsigned dlssg_closing_=0; // frames its swap chain still presents, nothing generated, before it goes (set_frame_generation)
    // What frame generation reads each frame: the scene before the interface, and the motion and depth in AMD's formats.
    struct FrameGenerationTargets;
    std::unique_ptr<FrameGenerationTargets> frame_generation_targets_;
    // HDR output (set_hdr): the swap chain's buffers are then scRGB, and backbuffers_ one standard picture the frame is
    // drawn to as before; HdrOutput's pass makes the one from the other.
    struct HdrOutput;
    std::unique_ptr<HdrOutput> hdr_output_;
    std::array<nvrhi::TextureHandle,3> swap_buffers_;
    bool hdr_on_=false,hdr_wanted_=false,hdr_display_=false;
    bool hdr_refused_=false; // the swap chain would not take HDR's colour space: standard output until HDR is turned on again
    // HDR10 (10 bits, PQ, BT.2020) in place of scRGB while DLSS generates frames: it passes scRGB through ungenerated.
    bool hdr10_=false;
    DXGI_FORMAT swap_format() const {return !hdr_on_ ? DXGI_FORMAT_R8G8B8A8_UNORM : hdr10_ ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;}
    float hdr_paper_white_=200,hdr_peak_=1000,hdr_display_peak_=0; // nits; the last the display's own
    std::chrono::steady_clock::time_point hdr_checked_{};RECT hdr_window_{};
    std::pair<bool,float> display_in_hdr(); // in HDR mode, and its peak in nits
    void make_hdr_output();
    void draw_hdr_output(nvrhi::ICommandList*,nvrhi::IFramebuffer* target,nvrhi::IBindingSet* source,bool excess);
    struct ScreenSpace;
    std::unique_ptr<ScreenSpace> screen_space_;
    struct VolumetricFog;
    std::unique_ptr<VolumetricFog> volumetric_fog_;
    unsigned fog_idle_=0; // frames the fog volume has gone unused; it is let go after a while
    struct SkyBodies;
    std::unique_ptr<SkyBodies> sky_bodies_;
    void make_sky_bodies();
    struct PhysicalSky;
    std::unique_ptr<PhysicalSky> physical_sky_;
    void make_physical_sky();
    std::array<DirectX::XMFLOAT4,5> physical_sky_summary_{};
    nvrhi::TextureHandle fog_fallback_; // bound in the fog volume's place while the fog is off
    // How much of the light the cloud layer leaves the eye (1x1), written by the clouds for the next frame's
    // fog volume; set back to 1 when no cloud wrote it since the fog last read it.
    nvrhi::TextureHandle cloud_eye_light_;bool cloud_eye_light_written_=false;
    void make_volumetric_fog();
    struct SkinShading;
    std::unique_ptr<SkinShading> skin_;
    struct DepthOfField;
    std::unique_ptr<DepthOfField> depth_of_field_;
    void make_depth_of_field();
    void make_motion_blur(); // into temporal_aa_, whose motion it reads
    double motion_blur_interval_=1000./60; // the frame interval, smoothed, that sets the blur's length
    struct ShadingRates;
    std::unique_ptr<ShadingRates> shading_rates_;
    bool variable_rate_shading_=false;float shading_rate_threshold_=.02f;
    void make_shading_rates();
    struct DlssInputs;
    std::unique_ptr<DlssInputs> dlss_inputs_;
    std::unique_ptr<class Dlss> dlss_; // NVIDIA's runtime, once it has started
    bool dlss_wanted_=false,dlss_tried_=false,dlss_drawn_=false,dlss_refused_=false;
    std::atomic<bool> dlss_unavailable_{false}; // its runtime would not start or refused a frame; read from the main thread (graphics_support)
    void make_dlss_inputs();
    struct Transparency;
    std::unique_ptr<Transparency> transparency_;
    bool exact_transparency_=true,transparency_cover_=true;
    void make_transparency();
    void transparency_pool(Transparency&,unsigned layers);
    nvrhi::GraphicsPipelineHandle transparency_store(Transparency&,nvrhi::IGraphicsPipeline*,nvrhi::IFramebuffer*,const char*,bool cover,bool cull=false);
    // The passes made on first use in the world, also made while the startup build runs (warm_pipelines).
    void warm_pipelines();
    void make_transparency_temporal(Transparency&,TemporalAA&);
    void make_skin_temporal(SkinShading&,TemporalAA&);
    void make_impostor_pipelines(ImpostorState&);
    void make_picture_pipelines(ImpostorState&);
    std::array<nvrhi::BindingLayoutHandle,6> hud_layouts() const;
    void make_retained_hud(nvrhi::IFramebuffer* hud_framebuffer);
    void make_clouds();
    shadows::Mode shadow_mode_=shadows::Mode::on;
    ShadowSettings shadow_settings_;
    ProbeSettings probe_settings_;
    TransparencySettings transparency_settings_;
    // The last frame's SkinSettings::hair_shadows: a change refreshes reflection captures.
    bool hair_shadows_=true;
    bool shadow_grid_hold_=true;
    bool occlusion_enabled_=true,merge_faces_=true,incremental_matching_=true,draw_fork_join_=true,draw_balance_=true,instance_pass_once_=true,pose_bounds_check_=true,prepared_reset_in_pass_=true,open_slot_places_=true,objects_gather_=true,open_slots_pooled_=true,admit_pooled_=true,palette_gather_=true,draw_priority_=true,blended_once_=true,impostor_capture_tail_=true,impostor_groups_=true,impostor_keep_stale_=true,impostor_steady_=true,impostor_away_hidden_=true,impostor_defer_=true,impostor_settle_=true,mesh_event_matching_=true,blend_cull_=true,far_flags_=true,cloud_high_quarter_=true,blend_coarse_=true,haze_table_=true,reject_early_=true,sun_skip_=true,opaque_hidden_=true,opaque_shading_=true,shadow_reach_=true,shadow_ring_parts_=true,shadow_ring_idle_=true,shadow_ring_avatars_=true;
    // Occlusion culling while it rests: frames in a row that hid next to nothing, and frames left to rest.
    bool occlusion_adaptive_=false;
    unsigned occlusion_idle_=0,occlusion_rest_=0;
    bool force_direct_submission_=false; // Regression comparison on the same swapchain.
    bool cross_page_indirect_=true,gpu_visibility_=true;
    std::uint64_t scene_table_budget_=0;
    unsigned scene_table_limit_=0;
    std::uint64_t probe_content_revision_=0;
    // Something static probes hold has changed since the revision last advanced; when it advanced.
    bool probe_content_pending_=false;
    std::optional<double> probe_refresh_seconds_;
    std::optional<std::uint64_t> probe_scene_revision_;
    std::vector<std::byte> probe_lighting_state_;
    std::vector<std::uint64_t> probe_projector_maps_;
    std::array<nvrhi::TextureHandle, 3> backbuffers_;
    nvrhi::TextureHandle depth_;
    // Under resolution scaling, the scene's depth brought up to the window's size after the resolve, for what
    // is drawn over the finished image: the interface's depth test, build handles, the selection outline and
    // depth picks. display_depth() is it, or the scene's own depth when that is the window's size.
    nvrhi::TextureHandle display_depth_;
    nvrhi::ITexture* display_depth() const {return display_depth_ ? display_depth_.Get() : depth_.Get();}
    std::optional<Camera> depth_camera_;
    DirectX::XMFLOAT2 depth_jitter_{};
    nvrhi::BindingLayoutHandle pick_layout_;
    nvrhi::ComputePipelineHandle pick_pipeline_;
    SelectionKey selection_;
    SceneId selected_part_=0,outline_part_=0;
    bool outline_hidden_=false;
    // The selection's arrival (selection_outline.hlsl): what it last played for, and when it began.
    SelectionKey arrival_key_;SceneId arrival_part_=0;std::size_t arrival_faces_=0;
    std::chrono::steady_clock::time_point arrival_start_{};
    std::array<float,2> arrival_pixel_{-1,-1}; // the pointer as it began (window pixels), where it starts from
    std::vector<Selected> more_selected_;
    bool selection_picked_=false;
    std::vector<std::pair<SceneId,std::uint32_t>> outline_faces_;
    std::optional<std::array<int,2>> selection_pixel_;
    bool selection_transparent_=false;
    nvrhi::TextureHandle selection_mask_,selection_depth_;
    nvrhi::FramebufferHandle selection_framebuffer_;
    nvrhi::GraphicsPipelineHandle selection_pipeline_,selection_shape_pipeline_,outline_pipeline_;
    nvrhi::BindingLayoutHandle outline_layout_;
    nvrhi::BindingSetHandle outline_binding_;
    struct WorldPointer {
        std::optional<std::array<int,2>> hover_pixel,click_pixel,camera_pixel;
        std::array<int,2> sample_pixel{},completed_pixel{};
        Camera camera;
        std::chrono::steady_clock::time_point hover_started{},hover_completed{};
        bool pending=false,click=false,camera_pick=false,click_any=false,click_worn=false;
        // A surface pick (queue_surface_pick): asked for, and (`surface`) the one being read back.
        bool camera_surface=false,surface=false;std::vector<SceneId> camera_skip;
        // Advances when a camera pick is asked for or called off; the answer to an older one is dropped.
        std::uint64_t camera_serial=0,submitted_serial=0;
        WorldHover hover_action=WorldHover::none;
        WorldTouchPick hovered;
        std::optional<WorldTouchPick> result;
        std::optional<CameraPick> focus;
        std::vector<WorldTouchPick> faces;
        std::vector<CameraPick> focus_objects;
        nvrhi::TextureHandle sample,depth,normal;
        nvrhi::FramebufferHandle framebuffer;
        nvrhi::GraphicsPipelineHandle pipeline;
        nvrhi::StagingTextureHandle readback,normal_readback;
        nvrhi::EventQueryHandle done;
    } world_pointer_;
    void prepare_world_pointer();
    void poll_world_pointer(bool wait);
    bool pointer_wait_=true;
    void prepare_selection();
    std::vector<build::OverlayVertex> overlay_,hud_overlay_;
    float hud_zoom_=1;
    std::atomic<bool> huds_hidden_{false},show_transparent_{false},first_person_{false},cutout_{false};
    bool cutout_drawn_=false; // the last frame was drawn that way
    std::atomic<float> lens_aperture_{0},lens_focus_{0};
    std::atomic<PhotoGrade> photo_grade_{};
    unsigned grain_seed_=0; // another grain each frame
    nvrhi::BufferHandle overlay_buffer_,hud_overlay_buffer_;
    std::size_t overlay_capacity_=0,hud_overlay_capacity_=0;
    nvrhi::BindingSetHandle hud_outline_binding_;nvrhi::ITexture* hud_outline_depth_=nullptr;
    nvrhi::BindingSetHandle hud_overlay_binding_;nvrhi::ITexture* hud_overlay_depth_=nullptr;
    nvrhi::InputLayoutHandle overlay_input_;
    nvrhi::BindingLayoutHandle overlay_layout_;
    nvrhi::BindingSetHandle overlay_binding_;
    nvrhi::GraphicsPipelineHandle overlay_pipeline_;
    void prepare_overlay(nvrhi::IFramebuffer* target);
    void draw_overlay(nvrhi::ICommandList*,nvrhi::IFramebuffer*,const DirectX::XMMATRIX& relative_view_projection,const Camera&);
    // Triangles relative to `origin`, with `clip`, dimmed where `binding`'s depth is nearer, through `buffer`.
    void draw_overlay_vertices(nvrhi::ICommandList*,nvrhi::IFramebuffer*,const DirectX::XMMATRIX& clip,const DirectX::XMFLOAT3& origin,
                               const std::vector<build::OverlayVertex>&,nvrhi::IBindingSet* binding,nvrhi::BufferHandle& buffer,std::size_t& capacity);
    ParticleFrame particles_;
    struct Particles;
    std::shared_ptr<Particles> particle_state_; // shared_ptr: defined only in renderer_particles.cpp
    // RLV's hold on the picture (renderer_rlv.cpp): the frame being drawn's values, and what draws them, made with the first.
    VisionFrame vision_frame_;
    struct Vision;
    std::shared_ptr<Vision> vision_;
    bool vision_blank_=false;std::uint64_t vision_blank_texture_=no_texture; // as the retained faces were last made
    Vision& vision_state();
    void age_vision(); // a frame without a sphere, an overlay or plain textures
    // The spheres over the finished scene, before anything is drawn on it. Depth is the scene's, `jitter` in its pixels;
    // the lists are exact transparency's, or none.
    void draw_vision(nvrhi::ICommandList*,nvrhi::ITexture* target,const VisionFrame&,const DirectX::XMMATRIX& relative_view_projection,const Camera&,
                     const DirectX::XMFLOAT2& jitter,bool smooth,nvrhi::ITexture* heads,nvrhi::IBuffer* nodes);
    void draw_vision_overlays(nvrhi::ICommandList*,nvrhi::ITexture* target,const VisionFrame&);
    // The face as it is drawn while every world texture gives way to one (VisionFrame::blank). Good until the next call.
    const FaceMaterial& blank_face(const FaceMaterial&);
    // An avatar shown as a black shape: further from the agent than VisionFrame::avatar_detail, and not `spared` as the
    // agent's own and Animesh objects are.
    bool silhouette(const DirectX::XMFLOAT3& root,bool spared) const {
        if(vision_frame_.avatar_detail==std::numeric_limits<float>::infinity() || spared)return false;
        const float x=root.x-vision_frame_.self.x,y=root.y-vision_frame_.self.y,z=root.z-vision_frame_.self.z;
        return x*x+y*y+z*z>vision_frame_.avatar_detail*vision_frame_.avatar_detail;
    }
    // Clouds (renderer_clouds.cpp, shaders/clouds.hlsl). prepare_clouds works out the frame's and says what
    // is drawn; march_clouds runs the volumetric march (and first uploads the noise); composite_clouds lays
    // the clouds over the scene target.
    struct Clouds;
    std::shared_ptr<Clouds> clouds_; // shared_ptr: defined only in renderer_clouds.cpp
    nvrhi::ITexture* volumetric_clouds() const; // this frame's, light and transmittance; null when it has none
    // The water's planar reflection (renderer.cpp): its picture, and whose turn the extra view is while a
    // reflection probe capture is waiting for it too.
    struct PlanarReflection;
    std::shared_ptr<PlanarReflection> planar_;
    bool planar_turn_=false;
    float planar_minimum_=2; // WaterSettings::planar_minimum as the last frame drawn had it
    // Whether the water's surface drew a pixel, asked of the GPU on every frame that draws it (Renderer::draw):
    // one occlusion query a frame slot, read when the slot comes round again. water_query_frame_ is the
    // frame number plus one of the query a slot holds (zero: none), water_shown_ that of the last frame
    // reported to show water.
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> water_query_heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> water_query_results_;
    const std::uint64_t* water_query_data_=nullptr;
    std::array<std::uint64_t,3> water_query_frame_{};
    std::uint64_t water_shown_=0,water_pixels_=0;
    bool water_reported_=false,water_query_failed_=false,water_visibility_=true,water_gated_in_=false;
    bool water_query_ready();
    // The clouds in reflections: small pictures of the whole sky's, of which draw_cloud_panorama marches one tile a frame
    // (march_clouds has it do so beside its own march, where volumetric clouds are drawn).
    // prepare_cloud_panorama picks the two that are shown and what the shaders need of them (scene.hlsl, cloudReflection
    // and cloudDrift); false when there are none to show, or neither shiny surfaces nor the water (`water`) show clouds.
    std::array<nvrhi::TextureHandle,2> cloud_panorama_;
    bool prepare_cloud_panorama(const FrameLighting*,const Camera&,bool water,DirectX::XMFLOAT4& reflection,DirectX::XMFLOAT4& drift);
    void draw_cloud_panorama(nvrhi::ICommandList*,nvrhi::IBindingSet* lighting);
    void finish_cloud_panorama(nvrhi::ICommandList*); // the mips, once all its tiles are drawn
    bool cloud_panorama_waiting() const; // this frame's tile, or all of them, is still to be drawn
    void upload_cloud_textures(nvrhi::ICommandList*);
    void choose_cloud_textures(const CloudFrame&);
    nvrhi::BindingSetHandle cloud_binding(nvrhi::IBuffer* constants,nvrhi::ITexture* depth,nvrhi::ITexture* t4,nvrhi::ITexture* t5,nvrhi::ITexture* t6,nvrhi::ITexture* t7);
    CloudMode prepare_clouds(const FrameLighting*,const Camera&,const DirectX::XMMATRIX& relative_view_projection,const DirectX::XMMATRIX& projection,bool taa);
    void march_clouds(nvrhi::ICommandList*,nvrhi::IBindingSet* lighting);
    const char* cloud_texture_source_=nullptr;
    void composite_clouds(nvrhi::ICommandList*,nvrhi::IBindingSet* lighting);
    // Into `target` (width by height): the scene target, or under temporal antialiasing the resolved image, which
    // the particles are kept out of. Each is dimmed by the blended faces in front of it in exact transparency's
    // lists (`heads`, `nodes`; none without it).
    void draw_particles(nvrhi::ICommandList*,nvrhi::IBindingSet* lighting,const DirectX::XMMATRIX& clip,nvrhi::IFramebuffer* target,
                        unsigned width,unsigned height,float eye_height,nvrhi::ITexture* heads,nvrhi::IBuffer* nodes,nvrhi::IFramebuffer* depth_target=nullptr);
    std::uint32_t read_selection(int x,int y);
    nvrhi::TextureHandle hdr_scene_;
    nvrhi::FramebufferHandle hdr_framebuffer_;
    // The normal each of the main view's opaque faces was lit with (scene.hlsl, packed_normal), for the screen-space
    // reflections: the last target of every framebuffer those faces draw into. normal_framebuffer_ is the scene target
    // with it, for the main view without temporal antialiasing or skin.
    nvrhi::TextureHandle shading_normal_;
    nvrhi::FramebufferHandle normal_framebuffer_;
    nvrhi::TextureHandle ui_scene_;
    nvrhi::FramebufferHandle ui_scene_framebuffer_;
    std::array<nvrhi::FramebufferHandle, 3> framebuffers_;
    nvrhi::ShaderHandle vertex_shader_, pixel_shader_;
    struct HudProbe {
        nvrhi::BufferHandle result,readback;
        nvrhi::BindingSetHandle binding;
        nvrhi::CommandListHandle commands;
        nvrhi::EventQueryHandle done;
        int x=-1,y=-1;
        bool pending=false;
    };
    void sample_hud(HudProbe&,int x,int y);
    std::uint32_t read_hud(HudProbe&);
    struct AttachmentHud {
        nvrhi::TextureHandle depth,picks;
        nvrhi::ShaderHandle pixel;
        nvrhi::GraphicsPipelineHandle opaque,blend;
        nvrhi::ComputePipelineHandle pick_pipeline;
        nvrhi::BindingLayoutHandle pick_layout;
        std::map<nvrhi::ITexture*,nvrhi::FramebufferHandle> framebuffers;
        std::vector<HudPick> records;
        avatar::hud::View view;
        HudProbe hover;
        std::chrono::steady_clock::time_point hover_sample{},hover_completed{};
        bool hovered=false;SceneId hovered_id=0;
        bool valid=false;
    } attachment_hud_;
    nvrhi::InputLayoutHandle input_layout_;
    nvrhi::BindingLayoutHandle binding_layout_;
    nvrhi::BindingLayoutHandle material_sampler_layout_;
    nvrhi::BindingSetHandle material_sampler_binding_,material_sampler_binding_taa_;
    nvrhi::BindingLayoutHandle terrain_layout_;
    nvrhi::BufferHandle terrain_buffer_;
    nvrhi::BindingLayoutHandle lighting_layout_;
    nvrhi::BindingLayoutHandle skin_layout_;
    nvrhi::BufferHandle zero_weights_;
    // Avatar skin openness measured against whole outfits (Instance::skin_open), in one buffer bound
    // with the skin weights. Word 0 means none; each set of values starts at the word its slot
    // holds, found again every frame, so packing them anew is safe (shaders/scene.hlsl, skin_thickness).
    // `seen` is stored from the draw's pool: places that share a slot each store the same frame.
    struct SkinOpenSlot {std::shared_ptr<const SkinOpenness> values;std::uint32_t word=0;std::atomic<std::uint64_t> seen{0};};
    std::unordered_map<const SkinOpenness*,SkinOpenSlot> skin_open_slots_;
    nvrhi::BufferHandle skin_open_buffer_;
    std::uint32_t skin_open_words_=1,skin_open_capacity_=1;
    using MaterialBindingKey=std::array<std::uint64_t,7>;
    struct MaterialBindingHash {
        std::size_t operator()(const MaterialBindingKey& key) const {
            std::size_t hash=0;for(auto word:key)hash^=std::hash<std::uint64_t>{}(word)+0x9e3779b97f4a7c15ull+(hash<<6)+(hash>>2);
            return hash;
        }
    };
    struct MaterialBinding {nvrhi::BindingSetHandle binding;std::list<MaterialBindingKey>::iterator used;};
    std::unordered_map<MaterialBindingKey,MaterialBinding,MaterialBindingHash> material_bindings_;
    std::list<MaterialBindingKey> material_binding_lru_;
    // Approximate CPU metadata and descriptor storage; referenced textures have their own accounting.
    static constexpr std::size_t material_binding_bytes=1024;
    memory::Account material_binding_memory_{memory::Pool::material};
    std::size_t material_binding_limit_=1;
    std::uint64_t material_binding_hits_=0,material_binding_misses_=0,material_binding_evictions_=0,material_binding_invalidations_=0;
    nvrhi::GraphicsPipelineHandle pipeline_, blend_pipeline_;
    nvrhi::GraphicsPipelineHandle probe_pipeline_,probe_blend_pipeline_;
    nvrhi::GraphicsPipelineHandle hdr_pipeline_, hdr_blend_pipeline_, tone_pipeline_;
    nvrhi::GraphicsPipelineHandle normal_pipeline_; // hdr_pipeline_ writing shading_normal_ (normal_framebuffer_)
    nvrhi::BindingLayoutHandle tone_layout_;
    nvrhi::BindingSetHandle tone_binding_;
    nvrhi::BindingLayoutHandle exposure_layout_;
    nvrhi::BindingSetHandle exposure_binding_;
    // The meter's bindings with the depth from before the water surface (WaterRenderer::scene_depth), for that texture.
    nvrhi::BindingSetHandle exposure_water_binding_;nvrhi::ITexture* exposure_water_depth_=nullptr;
    nvrhi::ComputePipelineHandle exposure_meter_,exposure_adapt_;
    nvrhi::BufferHandle exposure_luminance_,exposure_value_;
    nvrhi::SamplerHandle exposure_sampler_;
    bool exposure_initialized_=false,exposure_automatic_=false;
    std::uint64_t exposure_epoch_=0;
    nvrhi::BufferHandle material_buffer_;
    nvrhi::BufferHandle lighting_buffer_;
    nvrhi::BufferHandle light_grid_,light_grid_constants_;
    nvrhi::ComputePipelineHandle light_grid_pipeline_;
    nvrhi::BindingSetHandle light_grid_binding_;
    std::vector<std::byte> light_grid_state_;
    bool light_culling_enabled_=true,probe_shadow_reuse_enabled_=true;
    nvrhi::SamplerHandle texture_sampler_,texture_sampler_taa_; // _taa: sharper mips, for temporal antialiasing to average
    nvrhi::SamplerHandle projector_sampler_;
    nvrhi::SamplerHandle legacy_sampler_;
    nvrhi::SamplerHandle wrap_sampler_; // the water's caustics, which tile
    nvrhi::TextureHandle white_texture_;
    // texture_arrival's values by texture slot, for the indirect renderer's faces (scene.hlsl, textureArrivals),
    // and the slots changed since they were last uploaded.
    nvrhi::BufferHandle texture_arrivals_;
    std::vector<DirectX::XMFLOAT2> texture_arrival_values_;
    std::vector<std::uint32_t> texture_arrivals_changed_;
    std::atomic<bool> replay_arrivals_{false};
    nvrhi::TextureHandle brdf_lut_;
    nvrhi::TextureHandle legacy_lut_;
    nvrhi::ComputePipelineHandle lighting_lut_pipeline_;
    nvrhi::BindingSetHandle lighting_lut_binding_;
    bool white_uploaded_ = false;
    bool brdf_uploaded_ = false;
    std::array<Frame, 3> frames_;
    std::vector<MeshSlot> meshes_;
    // The application thread may work beside a draw on the render thread (the frame loop in main.cpp):
    // it adds meshes and textures and asks whether they are ready, and removes nothing. This guards what
    // the two then share: which slots are taken, the upload lists, the byte counts and the budgets. Both
    // slot tables are reserved in full, so a slot the draw reads never moves, and a new one is not in
    // any frame being drawn. Removal beside a draw is refused (try_remove_mesh, try_remove_texture
    // return false, as when too much is retired) and made between draws. Taken again by the same
    // thread where one guarded function calls another.
    mutable std::recursive_mutex resources_;
    std::atomic<bool> drawing_{false};
    std::thread::id draw_thread_{};
    bool beside_draw() const {return drawing_.load(std::memory_order_acquire) && std::this_thread::get_id()!=draw_thread_;}
    // Terrain for the water, set or cleared by the scene; taken up when the next frame begins.
    std::vector<std::optional<MeshData>> water_changes_;
    // Textures removed since the last frame began. Material bindings that name one are dropped together
    // when the next begins: dropping them at each removal walked every binding once per texture, and a
    // frame that handed back sixty-four took 16 ms. A removed handle is never issued again, so a
    // binding left until then is not found by anything; it only keeps its textures alive that long.
    std::vector<std::uint64_t> dead_textures_;
    void drop_dead_bindings();
    std::deque<std::uint64_t> index_page_pending_;
    std::vector<std::shared_ptr<IndexPage>> index_pages_;
    std::shared_ptr<IndexPage> index_page_building_;
    std::uint64_t index_page_allocation_bytes_ = 0;
    std::uint64_t index_page_budget_ = 128ull * 1024 * 1024;
    bool test_index_page_budget_=false;
    memory::Account upload_memory_{memory::Pool::upload};
    struct PaletteValidation {
        std::weak_ptr<const std::vector<DirectX::XMFLOAT4X4>> owner;
        std::uint64_t revision=0,seen=0;
        bool valid=false;
    };
    std::unordered_map<const std::vector<DirectX::XMFLOAT4X4>*,PaletteValidation> palette_validation_;
    std::uint64_t skin_palettes_prevalidated_total_=0,skin_matrices_validated_total_=0;
    std::uint64_t upload_pool_bytes_=0,upload_pool_peak_bytes_=0,upload_pool_recycles_=0;
    std::chrono::steady_clock::time_point next_diagnostic_memory_sample_{};
    std::optional<std::uint64_t> test_upload_budget_;
    std::deque<PendingUpload> uploads_;
    std::deque<Retired> retired_;
    std::vector<TextureSlot> textures_;
    std::deque<TextureUpload> texture_uploads_;
    mutable std::mutex occluded_lock_; std::vector<SceneId> occluded_objects_;
    struct TextureStepCopy { unsigned index; nvrhi::TextureHandle source; };
    std::vector<TextureStepCopy> texture_steps_; // step_down_texture's, copied in poll_uploads
    std::deque<RetiredTexture> retired_textures_;
    std::uint64_t live_texture_bytes_ = 0, retired_texture_bytes_ = 0, queued_texture_bytes_ = 0, texture_uploaded_bytes_ = 0;
    std::uint64_t live_texture_allocation_bytes_ = 0, retired_texture_allocation_bytes_ = 0;
    std::size_t live_textures_ = 0; // slots of textures_ that hold one (live_texture_count)
    std::uint64_t last_texture_staging_reserved_ = 0;
    std::uint64_t texture_budget_ = 256ull*1024*1024, texture_budget_usage_ = 0, texture_budget_reported_ = 0;
    std::chrono::steady_clock::time_point next_texture_budget_sample_{};
    bool texture_budget_sampled_ = false, test_texture_budget_ = false;
    std::uint64_t dropped_draws_ = 0;
    LightingCounts lighting_counts_;
    std::uint64_t pending_bytes_ = 0, remaining_upload_bytes_ = 0, live_bytes_ = 0, retired_bytes_ = 0;
    std::uint64_t mesh_budget_=256ull*1024*1024;
    bool test_mesh_budget_=false;
    std::uint64_t total_uploaded_ = 0, upload_deferrals_ = 0, submitted_ = 0, completed_ = 0;
    std::uint64_t upload_latency_us_=0,max_upload_latency_us_=0;
    std::uint64_t present_value_ = 0;
    std::ofstream metrics_file_;
    bool finished_ = false, allow_tearing_ = false, previous_frame_capture_ = false, indexed_indirect_ = false;
    // Retired meshes, textures and bindings are destroyed off the render thread.
    // Declared last so it is drained and joined before the device goes away.
    DeferredRelease deferred_release_;
};

}
