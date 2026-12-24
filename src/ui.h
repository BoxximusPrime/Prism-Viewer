#pragma once
#include "string_utils.h"

#include "ui_renderer.h"
#include "graphics_settings.h"
#include "session.h"
#include "login_storage.h"
#include "login_cards.h"
#include "grid_status.h"
#include "release_check.h"
#include "frame_stats.h"
#include "resource_monitor.h"
#include "feature_costs.h"
#include "animation_overrider.h"
#include "asset_streamer.h"
#include "ui_sound.h"
#include "photo_grade.h"
#include "build_editor.h"
#include "land_tool.h"
#include "build_general.h"
#include "build_object.h"
#include "build_contents.h"
#include "texture_picker.h"
#include "matball.h"
#include <future>
#include "local_textures.h"
#include "translate.h"
#include "particle_readout.h"
#include "shape_editor.h"
#include "ui_chat_selection.h"
#include "inventory_keywords.h"
#include "layer_composites.h"
#include "compare_items.h"
#include "teleport_history.h"
#include "area_search.h"
#include "inventory_manager.h"
#include "world_map_tiles.h"
#include "link_previews.h"
#include "voice.h"
#include "keymap.h"
#include "test_scenes.h"
#include <RmlUi/Core/EventListener.h>
#include <nlohmann/json_fwd.hpp>
#include <RmlUi/Core/ObserverPtr.h>
#include <unordered_map>
#include <mutex>
#include <RmlUi_Platform_Win32.h>

#include <filesystem>
#include <chrono>
#include <tuple>
#include <vector>
#include <future>
#include <memory>
#include <set>
#include <array>
#include <utility>
#include "system_info.h"

namespace Rml { class ElementDocument; }

namespace prism::pose {class Studio;}
namespace prism::rlv {class Engine;struct Parts;class WorldActions;enum class Behaviour : std::uint8_t;}
namespace prism {

class PerformanceCapture;
class AgentControl;
class ParcelMusic;
class UiWindow;
class UiSliderReach;
class ColorPicker;
class ScriptEditor;
class NotecardEditor;
class EnvironmentWindow;
struct EnvironmentLand;
class EnvironmentEditor;
struct Camera;
namespace environment {class Control;struct Layer;}
namespace avatar {struct LookTarget;struct NameplateAnchor;struct WornAttachment;struct SoleMeasurement;struct HeldAvatar;class AvatarPreviews;}
namespace avatar::hud {struct View;}
namespace world {struct HoverTextPlacement;}

class UiSystem final : public SystemInterface_Win32 {
public:
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;
    void SetClipboardText(const Rml::String& text) override;
    Rml::Context* context = nullptr;
    bool loading = false, invalid = false;
};

class UiProbeRenderer final : public Rml::RenderInterface {
public:
    explicit UiProbeRenderer(UiRenderer& renderer) : renderer_(renderer) {}
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override { return 1; }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override {}
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override { return 1; }
    void ReleaseTexture(Rml::TextureHandle) override {}
    void EnableScissorRegion(bool) override {}
    void SetScissorRegion(Rml::Rectanglei) override {}
    Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary&) override { return name == "prism-glass" ? 1 : 0; }
    void RenderShader(Rml::CompiledShaderHandle, Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override {}
    void ReleaseShader(Rml::CompiledShaderHandle) override {}
    bool invalid = false;
private:
    UiRenderer& renderer_;
};

class Ui final : public Rml::EventListener {
public:
    Ui(HWND window, nvrhi::IDevice* device, const nvrhi::FramebufferInfo& framebuffer, unsigned width, unsigned height,
       std::filesystem::path document, session::Session* session = nullptr, CredentialStore* credentials = nullptr);
    ~Ui() override;
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    bool message(UINT message, WPARAM wparam, LPARAM lparam);
    // A SLURL from outside the viewer (slurl_handoff.h). Nothing happens without a click: online, a place opens the place
    // window and a person or group their profile; at the login screen, a place becomes where the login starts.
    void open_url(const std::string& url);
    // Adds the interface's actions to the window's keymap; the Keybindings page of Settings edits it (ui_keybindings.cpp).
    void bind_keys(Keymap&);
    void cancel_input();
    bool keyboard_captured() const;
    // Ctrl+Alt+F2: attached HUDs are not drawn (or touched) while this is set.
    bool huds_hidden() const {return huds_hidden_;}
    // Build > Show Transparent (Ctrl+Alt+T): blended and fully transparent faces are drawn red.
    bool show_transparent() const {return show_transparent_;}
    // Build > Show Lights and Show Probes: an icon where each light and reflection probe is.
    bool show_lights() const {return show_lights_;}
    bool show_probes() const {return show_probes_;}
    void hide_transparent() {if(show_transparent_)toggle_show_transparent();}
    // World > Property Lines and Parcel Walls; Settings > General > Ban lines: 0 off, 1 when entering was refused, 2 nearby.
    bool property_lines() const {return property_lines_;}
    bool parcel_walls() const {return parcel_walls_;}
    int ban_lines() const {return ban_lines_;}
    // E or T would act on the inventory under the mouse rather than reach gestures or movement.
    bool inventory_hotkey_ready(WPARAM key) const;
    // The Inventory window can take keys: focused or under the mouse, nothing typed in (Keymap::Scope::inventory).
    bool inventory_keys() const;
    bool shoulder_camera() const;
    // Camera Controls (ui_camera_controls.cpp): what its pads hold this frame, -1 to 1 each, x to the right and y up
    // (zoom: up is in), and a click in a pad's middle, taken once.
    struct CameraPads {
        float orbit_x=0,orbit_y=0,pan_x=0,pan_y=0,zoom=0;
        bool any() const {return orbit_x || orbit_y || pan_x || pan_y || zoom;}
    };
    enum class CameraReset {none,pan,all};
    CameraPads camera_pads() const;
    CameraReset take_camera_reset() {return std::exchange(camera_reset_,CameraReset::none);}
    // Its Select pivot: the next left click in the world becomes the point the camera orbits (as an Alt-click focus).
    bool camera_pivot_picking() const {return camera_pivot_picking_ && camera_controls_visible_;}
    void end_camera_pivot();
    // Whether a right click takes fully transparent objects too (invisible vendor and payment prims).
    bool right_click_transparent() const;
    float camera_smoothing() const {return camera_smoothing_;}
    // Photo mode's Freeze world: the scene holds still while it is set. F toggles it while the mode is open (it flies otherwise).
    bool world_frozen() const {return world_frozen_;}
    // Photo mode (ui_photo.cpp): the lens the view is drawn through while it is open (vertical field of view and roll,
    // radians), and the shutter: while photo_wanted(), the frame drawn next is drawn without the interface and handed
    // to photo_frame(), which saves it.
    bool photo_mode() const {return photo_document_!=nullptr;}
    float photo_fov() const;
    float photo_roll() const;
    // Turns of the picture from where the camera looks (radians): yaw positive to the right, pitch positive up.
    float photo_yaw() const;
    float photo_pitch() const;
    // The look panel; the defaults outside photo mode.
    PhotoGrade photo_grade() const; // in photo mode
    // Every avatar's eyes on the camera while photo mode is open with Eye contact on.
    bool photo_eye_contact() const {return photo_mode() && photo_.eyes;}
    bool photo_wanted() const {return photo_.shot;}
    // Its Full resolution: the scene at the window's size while the mode is open, whatever resolution scaling says.
    // Antialiasing runs as it did, DLSS as DLAA. Saved, since it is a choice about the machine and not one picture.
    bool photo_full_resolution() const {return photo_mode() && photo_.full;}
    // RLV (ui_rlv.cpp, doc/rlv.md): the engine and its parts, which main.cpp owns and which outlive the Ui's use of them, and
    // what only the main loop knows: that the agent's avatar stands in the region it is in, and the time the engine runs on.
    struct RlvAccess {
        std::function<bool()> arrived;
        std::function<std::chrono::steady_clock::time_point()> now;
        // The agent's own, in the world and not worn. None while the scene doesn't have it yet: one just rezzed can speak first.
        std::function<std::optional<bool>(const session::Uuid& object)> own_unworn;
    };
    void set_rlv(rlv::Engine*,rlv::Parts*,RlvAccess);
    void hold_rlv(bool on); // on or off for this run whatever the setting says, which stays as it is (--rlv-script)
    bool rlv_held(rlv::Behaviour) const; // Engine::held, false without an engine
    bool place_hidden() const; // the region, the parcel and where the person stands are not to be shown (@showloc)
    void refuse_rlv(const char* title); // says that an object forbids it
    std::string listed_name(const session::Uuid& person,const std::string& real) const; // see person_name, below
    // Whether an item may be worn (plain: by Wear alone, not as part of a folder), taken off, or leave the inventory, as
    // far as the objects worn say. InventoryManager asks again.
    bool may_wear(const std::string& item,std::uint8_t point=0,bool plain=true) const;
    bool may_take_off(const std::string& item) const;
    bool may_let_go(const std::string& item) const;
    const rlv::WorldActions* rlv_world() const; // what may be done in the world (rlv_world.h); null without an engine
    void allow_object_edit(bool);               // the open object menu offers Edit
    // Pose studio (ui_pose_studio.cpp): the window over the studio main.cpp owns, refreshed once a frame after the studio
    // has the frame's skeleton; the handles' tool and axes, and whether they show.
    void set_pose_studio(pose::Studio*);
    void update_pose_studio();
    bool pose_local() const {return pose_.local;}
    bool pose_handles() const {return pose_.handles;}
    // Its transparent background: the renderer draws the avatar alone (Renderer::set_cutout) and the picture keeps
    // what it leaves uncovered transparent.
    bool photo_cutout() const {return photo_mode() && photo_.cutout;}
    // Its lens's depth of field (Renderer::set_depth_of_field): the f-number, 0 while the aperture control is at Off
    // or outside the mode, and what the lens focuses on: what the camera looks at, a point of the world chosen by a
    // click in the picture, or a distance set on the control. main.cpp finds the distance and shows it here.
    enum class PhotoFocus {automatic,point,manual};
    float photo_aperture() const;
    PhotoFocus photo_focus() const {return photo_.focus_mode;}
    float photo_focus_distance() const {return photo_.focus;}
    void show_photo_focus(float metres);
    // A click in the picture, at that pixel, found a surface to focus on, or none: the sky, as far as the lens goes.
    void photo_focus_picked(int x,int y,bool surface);
    void photo_frame(std::span<const std::uint8_t> rgba,unsigned width,unsigned height);
    bool sun_shadows() const;
    void set_sun_shadows(bool enabled);
    GraphicsSettings graphics_settings() const;
    void follow_day_position(float position); // the sky's place in the day this frame, for the Time of Day window
    void set_graphics_settings(const GraphicsSettings&);
    void show_graphics_preset(const GraphicsSettings&);
    // Settings offers only what the GPU can run (Renderer::graphics_support); cheap when nothing changed, so each frame.
    // scaling_follows: resolution scaling nobody has chosen is on at half size while DLSS is the method and runs.
    void set_graphics_support(const GraphicsSupport&,bool scaling_follows=true);
    void show_running_generator();
    bool show_look_targets() const;
    // Settings > Performance > Render thread: draw each frame on its own thread (the frame loop in main.cpp).
    bool render_thread() const;
    void set_look_targets(std::span<const avatar::LookTarget>,const Camera&,const session::Uuid& self);
    void set_depth_hit_test(std::function<bool(int,int,float)> test) {depth_hit_test_=std::move(test);}
    // Exact transparency's lists for the next render (UiRenderer::set_world_lists).
    void set_world_lists(nvrhi::ITexture* heads,nvrhi::IBuffer* nodes,const std::array<float,4>& projection,const std::array<float,2>& scale) {
        renderer_.set_world_lists(heads,nodes,projection,scale);
    }
    void set_nameplates(std::span<const avatar::NameplateAnchor>,const Camera&,unsigned width,unsigned height,const session::Uuid& self);
    // The anchors of the avatars around you, for the radar; `self` is the own avatar.
    // typing: the avatars typing in local chat now (the mini radar marks their lines).
    void set_radar(std::span<const avatar::NameplateAnchor>,const Camera&,const session::Uuid& self,std::span<const session::Uuid> typing={});
    // Floating text over prims (llSetText). Sized and placed in fractions of the window's height, so the
    // text covers the same part of the view at any resolution or DPI; HUD text also follows the HUD zoom.
    void set_hover_texts(std::span<const world::HoverTextPlacement>,const Camera&,const avatar::hud::View&,unsigned width,unsigned height);
    // points: each worn attachment item's attachment point id (1-55, as avatar_lad.xml numbers them).
    void set_attached_items(std::set<std::string> ids,bool ready,std::map<std::string,unsigned> points={});
    void update_ao(ao::Controller::Context);
    // Auto hover height from shoes, in the hover height window (ui_hover_height.cpp). While the window is
    // open the owner lists the player's worn attachments, and measures the one asked for between frames.
    bool shoe_height_open() const {return hover_visible_;}
    void set_worn_attachments(std::span<const avatar::WornAttachment>);
    // The worn attachments window: the avatar it shows (the main loop lists that avatar's attachments for it each frame),
    // the properties the simulator sent, and the attachment under the pointer in its list (avatar and scene id) to outline.
    std::optional<session::Uuid> worn_attachments_avatar() const {return worn_avatar_;}
    void set_avatar_attachments(std::span<const avatar::WornAttachment>);
    void note_object_properties(const session::ObjectProperties&);
    std::optional<std::pair<session::Uuid,std::uint64_t>> hovered_attachment() const;
    // Area Search (World menu, ui_area_search.cpp). While it is open the main loop lists the world's roots within its
    // radius once a second (`selected`: what the person has selected in build mode, never let go of), outlines the one
    // under the pointer, and opens the object menu its rows ask for. Replies to its own property requests are not
    // the Build window's: area_search_only says which those are.
    bool area_search_scan_due();
    float area_search_radius() const {return area_search_.radius;}
    void set_area_objects(std::vector<area_search::Object>,std::uint64_t agent_region,const SelectionKey& selected);
    std::optional<SelectionKey> hovered_area_object() const;
    // The object menu asked for from a list: an Area Search row, or an object's name in chat. `held`: by a right press still down.
    struct AreaMenu {SelectionKey key;int x=0,y=0;bool held=false;};
    std::optional<AreaMenu> take_object_menu_request() {
        auto menu=std::exchange(area_search_.menu,std::nullopt);auto chat=std::exchange(chat_menu_request_,std::nullopt);
        return chat ? chat : menu;
    }
    bool area_search_only(const session::Uuid&,const SelectionKey& selected) const;
    std::optional<std::uint32_t> take_shoe_request() {return std::exchange(shoe_request_,std::nullopt);}
    void finish_shoe_height(const avatar::SoleMeasurement&);
    // The shape editor (ui_shape_editor.cpp): edits the player's shape live on the own avatar and shows
    // each slider's minimum and maximum as pictures, both through the owner's AvatarPreviews.
    void set_avatar_previews(avatar::AvatarPreviews*,std::shared_ptr<const avatar::AvatarDefinition>);
    bool shape_editor_open() const {return shape_visible_;}
    // The shared colour picker window (ui_color_picker.h): open it with a ColorPickerRequest.
    ColorPicker& color_picker();
    // The person's own environment layers and settings items (environment_control.h); main.cpp draws its layers.
    environment::Control& environment();
    // Opens a settings file in the environment editor (offline checks: --environment-edit).
    bool edit_environment_file(const std::filesystem::path&);
    // Build mode lasts exactly as long as the build window is open.
    bool build_mode() const {return build_visible_;}
    void set_build_mode(bool on,const char* tool="edit");
    // The edit tool's handles, or none when build mode is off, another tool is chosen, or faces are being selected.
    std::optional<build::Tool> build_tool() const;
    // Edit linked parts: the edit tool acts on the one prim clicked, not its whole linkset.
    bool build_edit_parts() const;
    // Ticks Edit linked parts, now in build mode or else when the open object menu's Edit is chosen (a child prim's icon).
    void edit_linked_part();
    void forget_linked_part() {edit_part_next_=false;}
    // The edit tool's Select face: clicks pick faces for the Texture tab instead of objects for the handles.
    bool build_face_mode() const;
    // How many faces Select face has picked (shown on the selection line).
    void set_build_faces(std::size_t faces) {build_faces_=faces;}
    // How many objects Shift+click has selected in all (shown on the selection line when more than one).
    void set_build_selected(std::size_t count) {build_selected_=count;}
    // Link (false) and Unlink (true): the buttons, Ctrl+L and Ctrl+Shift+L.
    void set_build_link_handler(std::function<void(bool unlink)> handler) {build_link_=std::move(handler);}
    void set_build_duplicate_handler(std::function<void()> handler) {build_duplicate_=std::move(handler);}
    // A short message on the selection line in place of the selection, for a few seconds (why a link was refused).
    void set_build_message(std::string text) {build_message_=std::move(text);build_message_until_=std::chrono::steady_clock::now()+std::chrono::seconds(4);}
    // The Create tool's shape while that tool is in use, and whether it stays in use after a click.
    std::optional<std::string> build_create_shape() const;
    bool build_keep_create() const;
    // The Create tool's Copy selection: a click copies the selection there instead of making a prim, the copy's centre on
    // the point clicked (Center copy) and turned to the surface (Rotate copy).
    struct CreateCopy {bool centers=false,rotates=false;};
    std::optional<CreateCopy> build_create_copy() const;
    // The Edit tool's Stretch textures.
    bool build_stretch_textures() const;
    // The linked part counter: the prim's link number as scripts count it (0 a prim alone, 1 a root, 2 on for its
    // children), or none to hide it, of `count` prims; with `cycle` its arrows step through the linkset, by the handler (true: next).
    void set_build_part(std::optional<int> number,std::size_t count,bool cycle);
    void set_build_part_handler(std::function<void(bool next)> handler) {build_part_=std::move(handler);}
    // The selected objects' land impact on the selection line, or none to hide it.
    void set_build_land_impact(std::optional<int> impact);
    // The Land tool while in use (ui_build_land.cpp); update_build_land shows the selected land, once a frame.
    std::optional<build::LandSettings> build_land() const;
    bool build_land_owners() const;
    void use_land_tool();
    void update_build_land();
    void land_stroke(const session::Vec3& point); // a brush stroke began there: says so where the ground can't be changed
    void set_build_land_handlers(std::function<bool()> apply,std::function<void()> undo) {land_tool_.apply=std::move(apply);land_tool_.undo=std::move(undo);}
    // Ctrl+B: build mode with the Create tool on Cube.
    void start_create();
    // After making something: the Edit tool's Move handles, ready for what was made.
    void use_edit_tool();
    // The General tab: shown from the model (re-applied only when it changes, or when forced); edits made
    // there go to the handler as property changes.
    void set_build_general(const build::GeneralModel&,bool force=false);
    void set_build_change_handler(std::function<void(const session::PropertyChange&)>);
    // A transform row typed into (or reset by a button): the field and its three values (degrees for rotation).
    void set_build_transform_handler(std::function<void(build::TransformField,const build::Vec3&)>);
    // The Object and Features tabs: shown from the model, edits go to the handler.
    void set_build_object_model(const build::ObjectModel&,bool force=false);
    void set_build_object_handler(std::function<void(const build::ObjectEditRequest&)>);
    // The Contents tab: shown from the model (re-drawn only when it changes); what it asks for goes to the handler.
    void set_build_contents(const build::ContentsModel&);
    void set_build_contents_handler(std::function<void(const build::ContentsAction&)>);
    // Opens a texture, sound, animation or landmark in an object's contents.
    void open_contents_item(const session::TaskItem&);
    // Turns the Build window to its Contents tab, when it is editing.
    void show_build_contents();
    // The Build window has the keyboard and items are selected in its Contents tab.
    bool contents_keys() const;
    // Why the agent keeps an inventory item out of objects (it is worn, or held by an object), or nothing.
    std::string kept_item(const session::InventoryItem&) const;
    // Whether every one of these inventory entries may go into a prim (build::plan_drop); remembered for a moment, as a
    // drag asks at every move.
    bool may_drop_into(const std::vector<std::string>& entries,std::uint32_t update_flags,bool attachment);
    // Objects dragged out of the Contents tab and let go over the world.
    void set_contents_rez_handler(std::function<void(const std::vector<session::Uuid>& items,int x,int y)> handler) {contents_rez_=std::move(handler);}
    // The script editor window (ui_script_editor.h).
    ScriptEditor& script_editor();
    // The notecard window (ui_notecard_editor.h), and a notecard in the agent's inventory opened in the inventory window.
    NotecardEditor& notecard_editor();
    void set_inventory_notecard_handler(std::function<void(const session::InventoryItem&)> handler) {open_inventory_notecard_=std::move(handler);}
    // A script in the agent's inventory opened (double-clicked) in the inventory window.
    void set_inventory_script_handler(std::function<void(const session::InventoryItem&)> handler) {open_inventory_script_=std::move(handler);}
    // Sees each local chat line as it arrives, before the chat window does (the VS Code link's runtime errors).
    void set_chat_observer(std::function<void(const session::LocalChat&)> observer) {chat_observer_=std::move(observer);}
    // Inventory items dragged out of the inventory window and let go over the world, at window pixel x, y.
    void set_reset_skeleton_handler(std::function<void(const session::Uuid&)> handler) {reset_skeleton_=std::move(handler);}
    void set_world_drop_handler(std::function<void(const std::vector<std::string>& items,int x,int y)> handler) {world_drop_=std::move(handler);}
    // Items dragged over the world: the pointer in window pixels, and whether letting go rezzes objects there. If not,
    // they go into the contents of the object under it (`entries`; with Ctrl held, objects too).
    struct WorldDrag {std::array<int,2> at{};bool rez=false;std::vector<std::string> entries;};
    std::optional<WorldDrag> world_drag() const;
    // Shows on the dragged card whether the object under the pointer takes it; nothing when there is none.
    void set_world_drag_accepted(std::optional<bool>);
    // Asks before `confirm` runs; `decline`, if any, runs on Cancel, close or another question taking its place. False when
    // it cannot be asked now.
    bool confirm_action(const std::string& title,const std::string& message,const std::string& label,std::function<void()> confirm,std::function<void()> decline={});
    void close_object_delete();
    // The object menu's Delete, shown only while an action is set; the menu clears it when it closes.
    void set_delete_action(std::function<void()>);
    // Asks before `confirm` runs; nothing runs on Cancel or close.
    void confirm_object_delete(const std::string& message,std::function<void()> confirm);
    bool object_delete_open() const {return bool(delete_confirmed_);}
    build::Settings build_settings() const;
    void set_build_selection(const build::Selection&);
    // The texture picker. The handler does what the window asks on the selected object (see picker::Request);
    // the scene source lists faces near the agent. The window checks the ownership rule before asking, and the
    // handler is expected to check it again.
    void set_texture_picker_handler(std::function<picker::Reply(const picker::Request&)>);
    void set_texture_picker_scene(std::function<std::vector<picker::SceneFace>()>);
    void open_texture_picker(picker::Target);
    bool texture_picker_open() const {return texture_picker_.open;}
    // The eyedropper: while it is on, the next click in the world picks a face for the picker instead.
    bool texture_pipette_active() const {return texture_picker_.open && texture_picker_.pipette;}
    void finish_texture_pipette(std::optional<session::Uuid> texture);
    // The agent's textures as the picker's rule sees them (rebuilt from the inventory when it changes).
    const picker::Holdings& texture_holdings();
    const picker::Holdings& material_holdings(); // material items, by the same rule
    // Material balls (matball.h) for PBR materials: matball asks for one (and keeps it from being dropped) and says
    // whether it is drawn; its picture is then the UI image matball_image(id).
    bool matball(const session::Uuid& material);
    static std::string matball_image(const session::Uuid& material) {return "matball-"+session::inventory_uuid(material)+".png";}
    std::shared_ptr<local::LocalTextures> local_textures() const {return local_textures_;}
    // Whether the pointer is over the world, not the interface; with `through_nameplates` a nameplate counts as the world.
    bool scene_at(int x,int y,bool through_nameplates=false) const;
    bool object_menu_at(int x,int y) const;
    void show_object_menu(int x,int y,std::function<std::optional<session::AttachmentItem>()> detach_item={},bool right_held=false);
    void set_sit_action(std::function<std::optional<session::CommerceObject>()>);
    // The avatar menu's Zoom In: the camera moves over to look at that avatar.
    void set_zoom_avatar_handler(std::function<void(const session::Uuid&)> handler) {zoom_avatar_=std::move(handler);}
    void set_zoom_object_handler(std::function<void(const SelectionKey&)> handler) {zoom_object_=std::move(handler);}
    // An object in the scene by its id, if it is there: an object message's Zoom In.
    void set_locate_object_handler(std::function<std::optional<SelectionKey>(const session::Uuid&)> handler) {locate_object_=std::move(handler);}
    // An object that spoke in chat, as the scene has it: its selection while it stands in the world, or whether the agent wears it.
    struct ChatObject {std::optional<SelectionKey> key;bool group_owned=false,worn=false;};
    void set_chat_object_handler(std::function<ChatObject(const session::Uuid&)> find,std::function<std::optional<session::AttachmentItem>(const session::Uuid&)> worn_item) {
        find_chat_object_=std::move(find);chat_worn_item_=std::move(worn_item);
    }
    // The object menu's Zoom In, for the object of an Area Search row (after show_object_menu, which takes it away).
    void offer_object_zoom(std::optional<SelectionKey> key);
    // The object menu's Open: the object's root and its update flags, while it can be opened (ui_object_contents.cpp).
    struct OpenTarget {session::CommerceObject root;std::uint32_t flags=0;};
    void set_open_action(std::function<std::optional<OpenTarget>()> action);
    // The object menu's Take and Take Copy, each shown while it has an action.
    void set_take_actions(std::function<void()> take,std::function<void()> take_copy);
    // The object whose contents the Open window shows (its replies are the window's), or zero.
    session::Uuid object_contents_object() const;
    void set_stand_target(std::optional<session::CommerceObject>);
    // Edit in the inventory menu of a worn attachment: selects it in the world and returns whether it could,
    // after which build mode opens on it.
    void set_edit_worn_handler(std::function<bool(const session::Uuid&)> handler) { edit_worn_=std::move(handler); }
    // Pipelines being built (done of total): a black page with a progress panel in place of the login
    // screen or the HUD. Nothing, once they are.
    void set_preparing(std::optional<std::pair<std::size_t,std::size_t>> progress);
    // Dev > Rebuild shaders.
    void set_rebuild_shaders(std::function<void()> handler) { rebuild_shaders_=std::move(handler); }
    // Test scenes (ui_test_scenes.cpp, test_scenes.h): the scenes there are, the one open (none at the login screen), and
    // what opens a scene at a view (empty: its first) and what leaves for the login screen. The second form follows
    // another scene opening.
    using OpenTestScene=std::function<void(const std::string& scene,const std::string& view)>;
    void set_test_scenes(std::vector<test_scenes::Scene> scenes,std::string open,OpenTestScene on_open,std::function<void()> on_leave);
    void set_test_scenes(std::vector<test_scenes::Scene> scenes,std::string open);
    // Settings > Graphics > Rez effect, Replay.
    void set_replay_rez(std::function<void()> handler) { replay_rez_=std::move(handler); }
    void hide_object_menu();
    void update_object_menu(bool world_selected);
    void inspect_object_commerce(session::CommerceTarget,std::function<bool()> live);
    void open_object_commerce(session::CommerceKind,session::CommerceTarget,std::function<bool()> live);
    bool object_commerce_open() const {return commerce_dialog_.has_value();}
    // `layout` false leaves out the last part, update_layout, for the caller to run.
    void update(unsigned width, unsigned height,bool diagnostics=false,bool profile=false,bool layout=true);
    // RmlUi's own update (styles, layout, animation) and what follows from it. With the render thread it
    // runs beside the draw of the frame it is for: the application thread takes frame_mutex before the
    // draw starts and lets go of it after this, and the draw takes it for the part that records the
    // interface, so the interface is never updated and drawn at once, nor drawn before it is updated.
    void update_layout(bool diagnostics=false,bool profile=false);
    std::mutex& frame_mutex() {return frame_mutex_;}
    void service_session();
    void set_animation_preview(std::function<void(std::optional<session::Uuid>)> sink) { animation_preview_=std::move(sink); }
    // The previewed animation as last evaluated (none while it is not on the avatar), and where the slider holds it.
    void set_animation_progress(std::optional<float> phase,float duration,std::shared_ptr<const std::vector<float>> keys);
    std::optional<float> animation_hold() const {return animation_mode_ ? animation_hold_ : std::nullopt;}
    void set_session_sink(std::function<void(const session::Event&)> sink, std::function<std::size_t()> capacity = {}) { session_sink_ = std::move(sink); session_capacity_=std::move(capacity); }
    // Help > About Prism: the graphics card and the renderer's state, from the viewer (the window adds the rest).
    void set_about_details(std::function<std::vector<AboutRow>()> details) {about_details_=std::move(details);}
    void set_cache_clear(std::function<std::future<bool>()> action) {clear_cache_=std::move(action); update_cache_button();}
    void set_asset_client(streaming::AssetClient assets) { assets_=std::move(assets); next_streaming_refresh_={}; }
    // Script particles stage by stage, shown in the asset streaming window.
    void set_particle_readout(const ParticleReadout& readout) { particle_readout_=readout; }
    // Avatars with nothing drawn and why, shown in the asset streaming window. Cheap while it is closed.
    void set_held_avatars(std::span<const avatar::HeldAvatar>);
    void set_click_sound(std::function<void()> action) { click_sound_ = std::move(action); }
    void set_ui_sound(std::function<void(UiSound)> action) { ui_sound_ = std::move(action); }
    // Plays an interface sound that is a grid asset (the region restart warning).
    void set_asset_sound_handler(std::function<void(const session::Uuid&)> action) { asset_sound_ = std::move(action); }
    void set_parcel_music(ParcelMusic&);
    // Gestures from local chat (gestures.h). `trigger` plays the gesture a sent line names and gives the line to send
    // instead; `suggest` lists triggers (and replacement text) a typed slash command begins; `complete` extends it.
    struct GestureChat {
        std::function<std::optional<std::string>(const std::string&)> trigger;
        std::function<std::vector<std::pair<std::string,std::string>>(const std::string&)> suggest;
        std::function<std::optional<std::string>(const std::string&)> complete;
        // The inventory: whether a gesture item is active, and turning one on (with its asset) or off.
        std::function<bool(const std::string&)> active;
        std::function<bool(const std::string&,const std::string&,bool)> set_active;
        // Every active gesture's inventory item, so one moved to the Trash can be switched off.
        std::function<std::vector<std::string>()> active_items;
        // Plays a gesture once by its asset, active or not (fetched first when needed).
        std::function<bool(const std::string&)> play;
    };
    void set_gesture_chat(GestureChat chat) { gesture_chat_=std::move(chat); }
    // The active gestures changed (their inventory rows say so).
    void gestures_changed() { inventory_revision_=UINT64_MAX; inventory_refresh_={}; gesture_trash_revision_=UINT64_MAX; }
    bool typing() const;
    // Settings > Audio; music is 0 while muted.
    AudioVolumes audio_volumes() const;
    // Settings > Voice, and the voice state the chat bar, Settings and the nameplates show (ui_voice.cpp).
    const voice::Settings& voice_settings() const { return voice_settings_; }
    // Muted from the chat bar's microphone: push-to-talk sends nothing until it is unmuted.
    bool voice_muted() const { return voice_muted_; }
    std::map<session::Uuid,float> voice_gains(); // people turned up or down in their menu: 0..2, 1 being normal
    void set_voice(const voice::Status& status,const session::Uuid& self);
    bool reload();
    bool show_style_sample();
    void show_frame_rate(bool visible);
    bool frame_rate_visible() const { return fps_visible_; }
    void record_render_stats(const RenderStats& stats);
    RenderStats render_stats() const;
    void record_frame(double interval_ms);
    void reset_frame_stats();
    void set_performance_capture(PerformanceCapture* capture, std::function<void()> start);
    // Agent control (agent_control.h): Dev > Agent control turns it on and off; the top bar's Agent pill shows a client.
    void set_agent_control(AgentControl* control) {agent_control_=control;agent_state_=-2;}
    session::State session_state() const {return session_state_;}
    session::Failure session_failure() const {return session_failure_;}
    const std::string& region_name() const {return region_name_;}
    std::optional<session::Vec3> region_position() const {return region_position_;}
    // Logs in with a saved login (the default one when `account` is empty), as the login screen would: an empty string
    // when it started, else why not. Never changes which logins are saved.
    std::string start_saved_login(const std::string& account,bool home);
    // Log out, as the button does; false when not online.
    bool request_logout();
    // The window was asked to close: true when the last frame is wanted first (online, with a remembered account), and
    // take_close() then says when to close after all. While parting_wanted(), the frame drawn next is drawn without
    // the interface and handed to parting_frame() (empty when none could be drawn), which keeps it for the login screen.
    bool request_close();
    bool take_close() {return std::exchange(close_ready_,false);}
    bool parting_wanted() const {return parting_!=Parting::none;}
    void parting_frame(std::span<const std::uint8_t> rgba,unsigned width,unsigned height);
    std::vector<std::string> saved_accounts() {return login_memory_.accounts();}
    // The account the last login was started with ("first last", as saved), for agent control to log back in after a restart.
    const std::string& session_account() const {return session_account_;}
    bool resource_monitor_open() const {return monitor_visible_;}
    // Photo mode's Freeze world, set from outside (agent control); keeps the mode's button in step.
    void set_world_frozen(bool frozen) {if(frozen!=world_frozen_)toggle_world_freeze();}
    // Mouselook's dot in the middle of the window.
    void set_crosshair(bool on);
    // The Dev menu's actions, by name (Agent control aside): the menu and agent control's dev_action both run them here.
    static std::vector<std::string> dev_actions();
    bool run_dev_action(std::string_view name);
    // Layout reuse (third_party/rmlui/README.md): whether it is on, and the windows and other positioned elements laid
    // out and left as they were since startup. Dev action layout_reuse turns it off and on, to measure it.
    struct LayoutReuse {bool on=true;std::uint64_t formatted=0,reused=0;};
    static LayoutReuse layout_reuse();
    // Agent control's view of the interface (ui_agent.cpp): the windows on screen, a window's elements, clicks and typing
    // (an empty string when done, else why not; what would act on the grid as the person is refused), and local chat.
    nlohmann::json agent_windows() const;
    nlohmann::json agent_elements(const std::string& window,std::size_t limit) const;
    std::string agent_click(const std::string& window,const std::string& id,const std::string& text);
    std::string agent_type(const std::string& id,const std::string& text,bool submit);
    nlohmann::json agent_chat(std::uint64_t since,std::size_t limit) const;
    // Teleport failures the simulator reported, counted, and the last one's reason (for agent control's teleport).
    std::uint64_t teleport_errors() const {return teleport_errors_;}
    const std::string& last_teleport_error() const {return last_teleport_error_;}
    void observe_location(const session::Event& event);
    void set_location_position(const session::Vec3& position);
    // The agent's forward axis in the region (About Land's landing point looks along it).
    void set_location_facing(const session::Vec3& at) {region_facing_=at;}
    // The handle of the region the agent is in (the world map places the agent with it).
    void set_agent_region(std::uint64_t handle) {agent_region_handle_=handle;}
    // What is being worn or taken off (the unbaked preview draws it before the folder and the bake catch up).
    const InventoryManager& wearing() const {return wearing_;}
    InventoryManager& wearing() {return wearing_;}
    void update_wearing(); // carries on with it; once a frame (update), and from main.cpp while minimised
    bool render(nvrhi::ICommandList* commands, nvrhi::IFramebuffer* framebuffer, nvrhi::ITexture* scene,
                nvrhi::ITimerQuery* blur_timer, unsigned width, unsigned height, bool profile=false);
    void ProcessEvent(Rml::Event& event) override;
    void enable_blur(bool enabled) { blur_enabled_ = enabled; }
    std::uint64_t revision() const { return revision_; }
    bool layout_within_window() const;
    unsigned draws() const { return renderer_.draws(); }
    unsigned geometry_allocations() const {return renderer_.geometry_allocations();}
    unsigned geometry_reuses() const {return renderer_.geometry_reuses();}
    std::uint64_t geometry_pool_bytes() const {return renderer_.geometry_pool_bytes();}
    std::size_t geometry_pool_budget() const {return renderer_.geometry_pool_budget();}
    std::size_t texture_bytes() const {return renderer_.texture_bytes();}
    std::size_t texture_budget() const {return renderer_.texture_budget();}
    double geometry_upload_ms() const {return renderer_.geometry_upload_ms();}
    std::size_t geometry_upload_bytes() const {return renderer_.geometry_upload_bytes();}
    unsigned glass_draws() const { return renderer_.glass_draws(); }
    bool blurred() const { return renderer_.blurred(); }
    double update_ms() const { return update_ms_; }
    struct UpdateTimings {double session=0,controls=0,inventory=0,watch=0,context=0;};
    const UpdateTimings& update_timings() const {return update_timings_;}
    std::uint64_t blur_bytes() const { return renderer_.blur_bytes(); }

private:
    PerformanceCapture* performance_capture_ = nullptr;
    std::function<void()> start_performance_capture_;
    std::string performance_status_;
    int performance_state_=-2;
    std::chrono::steady_clock::time_point performance_notice_until_{};
    void update_performance_capture();
    void toggle_performance_capture();
    AgentControl* agent_control_ = nullptr;
    int agent_state_=-2;
    std::uint64_t dev_limits_shown_=~0ull;
    void update_agent_control();
    void begin_login(const std::string& account,std::string password,bool home);
    Rml::Element* agent_find(const std::string& id) const; // by id, in any of the context's documents
    std::uint64_t teleport_errors_=0;
    std::string last_teleport_error_,session_account_;
    HWND window_;
    std::function<void(std::optional<session::Uuid>)> animation_preview_;
    session::Uuid animation_asset_{};
    int animation_mode_=0; // 1 played locally, 2 in world, 3 locally by the animation upload window
    bool animation_paused_ao_=false;
    void stop_animation_preview();
    // The animation viewer's progress slider (ui_texture_viewer.cpp): where the animation is, and the phase it is held at
    // after a drag, a nudge or Pause.
    std::optional<float> animation_hold_;float animation_phase_=0,animation_duration_=0;
    std::shared_ptr<const std::vector<float>> animation_keys_;bool animation_progress_setting_=false;
    void hold_animation(float phase);
    void show_animation_progress();
    bool animation_scrub_event(Rml::Event&);
    session::Session* session_ = nullptr;
    std::function<bool(const std::string&)> send_chat_;
    std::function<void(const session::Event&)> session_sink_;
    std::function<std::size_t()> session_capacity_;
    std::function<std::future<bool>()> clear_cache_;
    streaming::AssetClient assets_;
    std::chrono::steady_clock::time_point next_streaming_refresh_{};
    std::string streaming_rows_, streaming_failures_, streaming_particles_, held_avatars_, streaming_held_;
    ParticleReadout particle_readout_;
    std::function<void()> click_sound_;
    std::function<void(UiSound)> ui_sound_;
    std::function<void(const session::Uuid&)> asset_sound_;
    ParcelMusic* parcel_music_=nullptr;
    float music_volume_=.5f;
    // Settings > Audio: master, SFX, gestures and voice (music is music_volume_).
    std::array<float,5> audio_volumes_{1,1,1,1,1}; // master, sound effects, gestures, voice, interface sounds
    std::array<bool,5> audio_muted_{};          // each one's mute button in Settings > Audio
    // The own avatar's round picture before the top bar's menus (its profile picture, once loaded); it opens the avatar menu.
    void update_self_picture();
    bool self_picture_set_=false;
    void open_avatar_menu(const std::string& avatar,const std::string& name,float x,float y);
    std::function<void(const session::Uuid&)> zoom_avatar_;
    std::function<void(const SelectionKey&)> zoom_object_;
    std::function<std::optional<SelectionKey>(const session::Uuid&)> locate_object_;
    std::optional<SelectionKey> object_menu_zoom_;
    // The object menu opened from an object's name in chat: who it is, its owner, and where it spoke ("Region/x/y/z").
    struct ChatSpeaker {session::Uuid id{},owner{};std::string name,place;bool group_owned=false,here=false;};
    std::optional<ChatSpeaker> chat_menu_next_,chat_menu_; // for the menu about to open; for the one shown
    bool chat_menu_only_=false; // the object is not in the world to act on: the menu has only what its chat line knows
    std::optional<AreaMenu> chat_menu_request_;
    std::function<ChatObject(const session::Uuid&)> find_chat_object_;
    std::function<std::optional<session::AttachmentItem>(const session::Uuid&)> chat_worn_item_;
    void open_chat_object_menu(std::uint64_t serial,int x,int y,bool held);
    void show_chat_menu_items();
    bool chat_object_menu_event(Rml::Event&);
    bool music_muted_=false;
    void update_parcel_music();
    // The Now Playing card (ui_now_playing.cpp). The sample is a dev action's: when it began.
    void update_now_playing();
    bool now_playing_event(Rml::Event&);
    std::string now_playing_title_,now_playing_station_,now_playing_time_;
    std::optional<std::chrono::steady_clock::time_point> now_playing_sample_;
    void sync_music_controls(Rml::Element* edited=nullptr);
    std::chrono::steady_clock::time_point last_typing_{};
    std::future<bool> cache_clear_result_;
    std::string cache_clear_label_="Clear";
    std::chrono::steady_clock::time_point cache_clear_message_until_{};
    LoginMemory login_memory_;
    UiRenderer renderer_;
    std::unique_ptr<UiGlassInstancer> glass_instancer_;
    std::unique_ptr<UiFadeInstancer> fade_instancer_;
    std::unique_ptr<Rml::ElementInstancer> button_instancer_;
    std::unique_ptr<UiSliderReach> slider_reach_; // every slider's full height takes presses (ui_elements.h)
    std::unique_ptr<Rml::ElementInstancer> chat_bubble_instancer_;
    std::unique_ptr<Rml::ElementInstancer> window_instancer_;
    std::unique_ptr<Rml::ElementInstancer> frame_graph_instancer_,chart_instancer_;
    std::unique_ptr<Rml::ElementInstancer> look_targets_instancer_;
    std::unique_ptr<Rml::ElementInstancer> spellcheck_instancer_;
    // The misspelt word a right press opened the spelling menu on.
    struct SpellTarget {Rml::ObserverPtr<Rml::Element> input;std::string word;std::size_t begin=0,end=0;};
    std::optional<SpellTarget> spell_target_;
    bool open_spell_menu(Rml::Vector2f point);
    void spell_menu_event(Rml::Element* option);
    std::unique_ptr<Rml::ElementInstancer> color_surface_instancer_;
    std::unique_ptr<Rml::ElementInstancer> day_timeline_instancer_;
    std::unique_ptr<ColorPicker> color_picker_;
    std::unique_ptr<Rml::ElementInstancer> code_editor_instancer_;
    std::unique_ptr<ScriptEditor> script_editor_;
    std::unique_ptr<NotecardEditor> notecard_editor_;
    std::unique_ptr<environment::Control> environment_control_;
    std::unique_ptr<EnvironmentWindow> environment_window_;
    std::unique_ptr<EnvironmentEditor> environment_editor_;
    std::vector<Rml::byte> font_code_;
    UiProbeRenderer probe_;
    UiSystem system_;
    TextInputMethodEditor_Win32 ime_;
    std::vector<Rml::byte> font_;
    std::vector<Rml::byte> font_bold_, font_light_;
    Rml::Context* context_ = nullptr;
    Rml::ElementDocument* document_ = nullptr;
    // Elements of the main document read on every frame, kept so that they are not looked up by
    // id each time (kept_element). Keyed by the id's address: ids are literals or table entries.
    Rml::Element* kept_element(const char* id) const;
    mutable std::unordered_map<const char*,Rml::ObserverPtr<Rml::Element>> kept_elements_;
    // The same for an id made at the call, kept by its text.
    Rml::Element* kept_element(const std::string& id) const;
    mutable std::unordered_map<std::string,Rml::ObserverPtr<Rml::Element>> kept_named_;
    Rml::ElementDocument* element_picker_ = nullptr;
    Rml::ElementDocument* teleport_error_document_ = nullptr;
    Rml::ElementDocument* friend_request_document_ = nullptr;
    Rml::ElementDocument* graphics_notice_document_ = nullptr;
    bool graphics_notice_waiting_=false; // behind the crash notice
    session::Uuid friend_request_peer_{};
    bool initialized_ = false, com_owned_ = false, settings_visible_ = true, login_visible_ = false;
    bool setting_login_fields_ = false;
    session::State session_state_ = session::State::offline;
    session::Failure session_failure_ = session::Failure::none;
    std::string challenge_;
    session::Traffic traffic_;
    unsigned width_ = 0, height_ = 0;
    std::uint64_t revision_ = 0;
    std::filesystem::path document_path_;
    using FileStamp = std::tuple<std::filesystem::path, std::filesystem::file_time_type, std::uintmax_t>;
    std::vector<FileStamp> watched_;
    std::chrono::steady_clock::time_point next_watch_;
    bool blur_enabled_ = true;
    bool style_sample_ = false;
    bool test_preview_ = false;
    ao::Controller ao_controller_;
    std::shared_ptr<session::Inventory> ao_model_;
    session::AnimationOverrideView ao_view_;
    std::string ao_selected_,ao_active_,ao_account_,ao_message_;
    unsigned ao_state_=0;
    // The animation list's rows: animations, and groups and tracks with their members below them.
    struct AoRow {
        enum Kind { single, group, member, track, track_member } kind=single;
        std::string id,parent,name; // the link or folder; the group or track folder it is in
        unsigned step=0; // its turn in the state's list
        std::vector<session::Uuid> assets;
        bool listed() const {return kind==single || kind==group;}
    };
    std::vector<AoRow> ao_rows() const;
    std::set<std::string> ao_picked_;
    bool ao_visible_=false,ao_rendering_=false,ao_dirty_=true,ao_initializing_=false,ao_firestorm_visible_=false;
    std::string ao_firestorm_shown_; // what the Firestorm import list shows, to rebuild it only when that changes
    std::string ao_importing_; // the Firestorm set being copied
    std::optional<std::vector<session::InventoryFolder>> ao_firestorm_sample_; // ao_sample(): the import list without a login
    float ao_water_=20;
    std::chrono::steady_clock::time_point ao_refresh_{};
    std::map<session::Uuid,animation::Assets::Handle> ao_assets_;
    bool outfits_visible_=false;
    int outfits_tab_=0;
    bool outfits_collapsed_=false;
    std::set<std::string> collection_expanded_; // collection sets folded out in the list
    std::string collection_menu_item_,collection_menu_set_; // the set item the collection item menu is for, and its set
    std::string collection_selection_set_;std::set<std::string> collection_selection_; // items selected in one open set
    std::string collection_selection_anchor_,outfit_item_anchor_; // the last row clicked: where a Shift span starts
    // The collections list is rebuilt only when what it shows changes (collection_list_key_); otherwise its rows are updated.
    // An open set shows its last loaded contents while its folder loads again.
    std::string collection_list_key_;
    std::map<std::string,std::vector<session::InventoryItem>> collection_contents_;
    // Outfits window edits show at once (Inventory::edit_outfit); what waits for the server's answer, by ticket: a deleted
    // category or set leaves the collection state only once the server has deleted it.
    struct OutfitFollowUp {std::string action,category,set;};
    std::map<std::uint64_t,OutfitFollowUp> outfit_follow_ups_;
    // Folder ids the window holds, swapped for the server's once a folder made here has one.
    void resolve_outfit_ids();
    std::string outfit_list_key_;
    void update_outfit_rows(Rml::Element* list,const char* row_class);
    std::set<std::string> outfit_item_selection_;
    std::map<std::string,texture::Assets::Handle> outfit_photos_;
    std::set<std::string> outfit_photos_ready_;
    std::string outfits_selected_,outfits_message_,outfits_wear_folder_,outfits_name_action_,outfits_name_target_;
    // Outfits window extras: Enter/Escape in its name boxes, double-click to wear, the collection set menu, photos
    // from the texture picker, and confirming deletes.
    struct OutfitPhotoPick {std::string folder,name;session::Uuid was{};std::optional<session::Uuid> picked;} outfit_photo_;
    bool outfits_delete_confirmed_=false;
    bool outfits_extra_event(Rml::Event&);
    void open_outfit_photo_picker(const std::string& folder);
    picker::Reply outfit_photo_picker(picker::Request::Action,const session::Uuid&);
    void place_outfits_menu(Rml::Element* menu,Rml::Event& event);
    std::string editing_target_,editing_category_; // the set or outfit the editor window saves to, and the set's category
    std::string collection_categories_shown_; // ids and names in the category dropdown, to rebuild it only when they change
    std::string collection_category_,collection_set_,collection_name_action_,collection_commit_;
    std::vector<std::pair<std::string,std::string>> collection_draft_;
    std::set<std::string> collection_checked_;
    bool collection_initialized_=false,collection_editing_=false,collection_gallery_=false,outfit_editing_=false;
    std::deque<std::pair<session::AttachmentAction,bool>> outfits_wear_queue_;
    std::vector<std::string> outfits_reorder_items_;
    bool outfits_reorder_waiting_=false;
    // A layer reorder from the Worn tab: shown in its new order until the Current Outfit folder catches up.
    bool outfits_reorder_only_=false;
    std::vector<std::string> worn_pending_order_;
    std::chrono::steady_clock::time_point worn_pending_until_{};
    bool outfits_replace_base_=false;
    std::optional<std::pair<session::AttachmentAction,bool>> outfits_wear_pending_;
    std::chrono::steady_clock::time_point outfits_wear_deadline_{};
    std::uint64_t outfits_revision_=UINT64_MAX;
    std::chrono::steady_clock::time_point outfits_refresh_{};
    bool inventory_visible_ = false;
    session::InventoryTab inventory_tab_ = session::InventoryTab::all;
    bool inventory_reveal_folder_ = false;
    std::optional<std::size_t> inventory_reveal_item_; // row in the contents list to scroll into view once drawn
    // A folder just made here: renamed in place once its row is drawn (given up at the time).
    std::string inventory_rename_new_; std::chrono::steady_clock::time_point inventory_rename_new_until_{};
    bool inventory_contents_active_ = false;
    std::wstring inventory_prefix_;
    std::chrono::steady_clock::time_point inventory_prefix_time_{};
    bool fps_visible_ = false;
    bool streaming_visible_ = false;
    bool suppress_chat_return_ = false;
    // Set by Tab, cleared by a mouse press. Focus put back after an action shows (and takes Enter) only while navigating by keyboard.
    bool keyboard_navigating_ = false;
    bool restoring_location_ = false;
    bool landmark_visible_=false, landmark_pending_=false, landmark_focus_pending_=false;
    std::string favorites_signature_, landmark_display_location_;
    std::chrono::steady_clock::time_point favorites_refresh_{};
    void update_favorites();
    void render_favorites(const session::FavoritesView&);
    void open_landmark();
    void save_landmark();
    // The landmark floater: opened by a favorite or an inventory landmark, filled in by the session's place lookup.
    struct LandmarkInfoState { bool visible=false,ready=false,image_set=false; session::Uuid asset{}; std::string name,image,slurl; /* slurl: a place opened by location, not a landmark */ session::Session::LandmarkInfo data; streaming::Handle<texture::Asset> texture; std::chrono::steady_clock::time_point deadline{}; } landmark_info_;
    void bind_landmark_info(Rml::ElementDocument*);
    void open_landmark_info(const session::Uuid& asset,const std::string& name);
    // The same window for a place given as a SLURL ("secondlife://Region/x/y/z"); Teleport goes there by location.
    void open_place_info(const std::string& slurl);
    void close_landmark_info();
    void render_landmark_info();
    void apply_landmark_info(const session::Session::LandmarkInfo&);
    void update_landmark_info();
    void teleport_landmark_info();
    bool landmark_info_event(Rml::Event&);
    Rml::String settings_page_ = "accessibility", settings_group_ = "interface";
    // Keybindings page: one row an action, grouped by category. The stolen row lost its key to the last binding made.
    Keymap* keymap_=nullptr;
    std::uint64_t keybindings_revision_=~0ull;
    Keymap::Handle keybindings_stolen_=Keymap::none;
    void bind_keybindings(Rml::ElementDocument*);
    void render_keybindings();
    void render_keybinding_row(Keymap::Handle);
    void refresh_shortcut_labels();
    void toggle_element_picker();
    bool keybindings_event(Rml::Event&);
    std::string region_name_;
    std::shared_ptr<session::Inventory> inventory_model_;
    std::set<std::string> inventory_selection_;
    // Where a Shift+click range starts: the last row clicked without Shift.
    std::string inventory_selection_anchor_;
    std::string inventory_tree_anchor_; // the folder a Shift+click in the tree selects from
    std::set<std::string> attached_items_, worn_clothing_;
    std::map<std::string,unsigned> attachment_points_;
    // An inventory E/T press: its letter's WM_CHAR is swallowed, and movement keys are held off until the key is released.
    WPARAM inventory_hotkey_held_=0;
    struct PendingWear {bool attach=false,clothing=false;std::chrono::steady_clock::time_point deadline{};};
    InventoryManager wearing_; // every wear and take off (inventory_manager.h)
    // The last 10 moves to Trash: each entry and the folder it came from. Undo moves them back one folder at a time.
    struct TrashMove {std::vector<std::pair<std::string,std::string>> entries;std::chrono::steady_clock::time_point at{};};
    std::deque<TrashMove> inventory_trash_moves_;
    std::set<std::string> inventory_key_targets() const; // what a key acts on: the tree's folder or the contents' selection
    void inventory_duplicate(const std::set<std::string>& targets);
    void inventory_restore(const std::set<std::string>& targets); // from Trash
    void inventory_empty_lost(const std::string& folder); // Lost and Found's contents to Trash
    void show_new_inventory_folder(const std::string& made,const std::string& parent); // in the contents, its name open to edit
    std::deque<std::pair<std::set<std::string>,std::string>> inventory_undo_queue_;
    std::chrono::steady_clock::time_point inventory_undo_deadline_{};
    bool inventory_hotkey_char_=false;
    bool clothing_ready_=false;
    std::uint64_t worn_revision_=UINT64_MAX; // the inventory revision worn_clothing_ was read at
    bool attachments_ready_=false;
    std::string inventory_context_item_;
    // Add new (right-click) and Create (toolbar) share one list of things to make (inventory.rml); Create makes them
    // in the folder last shown, Add new in the folder right-clicked. A new wearable is made by the session, one at a time.
    std::string inventory_selected_folder_;
    bool inventory_creating_=false;
    void inventory_new(Rml::Element* option);
    void open_inventory_create_menu();
    bool inventory_context_folder_=false;
    // Folder that Paste and Add new act on for the open context menu: the folder itself, or an item's parent.
    std::string inventory_paste_target_;
    std::set<std::string> inventory_clipboard_;
    bool inventory_clipboard_cut_=false;
    // Pane and row the open context menu came from, so Rename edits the entry that was clicked.
    std::string inventory_context_pane_, inventory_context_row_;
    // Pending edit and the ids it acts on: "rename" edits the name in its own row; "purge" and "empty-trash" confirm in the row under the lists.
    std::string inventory_edit_mode_;
    std::set<std::string> inventory_edit_targets_;
    // The rename field lost focus during event dispatch; the rename is cancelled on the next update.
    bool inventory_edit_blurred_=false;
    void open_inventory_edit(std::string mode,std::set<std::string> targets);
    void close_inventory_edit();
    void inventory_menu_action(const std::string& id);
    // Cut, copy or paste ('X', 'C', 'V') for the menu and Ctrl+X/C/V: entries go to inventory_clipboard_, pastes to inventory_paste_target_.
    void inventory_clipboard_action(char action,const std::set<std::string>& targets);
    // The same for the selection, as Ctrl+X/C/V and the bar's buttons: pasted into the folder picked in the tree, else the folder shown.
    void inventory_clipboard_selection(char action);
    std::string inventory_notice_;
    std::chrono::steady_clock::time_point inventory_notice_until_{};
    std::string inventory_double_click_;
    std::set<std::string> inventory_drag_;
    Rml::ObserverPtr<Rml::Element> inventory_drag_source_; // the row (or its folder button) the drag began on
    std::uint64_t inventory_revision_ = UINT64_MAX;
    std::size_t inventory_folder_offset_ = SIZE_MAX, inventory_item_offset_ = SIZE_MAX, inventory_visible_rows_=0;
    std::chrono::steady_clock::time_point inventory_refresh_{};
    bool inventory_updating_ = false;
    std::optional<session::Vec3> region_position_;
    std::chrono::steady_clock::time_point location_notice_until_{};
    struct ChatLine { session::LocalChat chat; std::chrono::steady_clock::time_point received; std::uint64_t serial=0; std::string translation, original, region; };
    std::uint64_t chat_serial_=0;
    std::deque<ChatLine> chat_history_;
    // A conversation's window and its history: where it is scrolled, what is selected in it, what is out of layout.
    struct ChatView {
        UiWindow* window=nullptr;
        bool scroll_at_bottom=true, scroll_pending=false, focus_pending=false;
        float scroll=0.f;
        // Text selected in the history (ui_chat_selection.h): where the press began and where the drag is now.
        std::optional<chat_selection::Point> sel_anchor,sel_caret;
        // The window's layout (UiWindow::LayoutSerial) the selection's boxes were last placed over.
        unsigned sel_painted_layout=~0u;
        bool sel_dragging=false,sel_moved=false;
        // New text can change the history's height a frame after it is placed: it is kept at the bottom until then.
        std::chrono::steady_clock::time_point stick_until{};
        // The history's first `folded` rows are out of layout (.dm-folded): any change in the HUD lays the whole document
        // out again, and every row of a long conversation with it. They come back as the history is scrolled up;
        // `reveal_height` is its scroll height before rows came back, to keep the view where it was.
        int folded=0; float reveal_height=-1.f;
    };
    struct DirectConversation : ChatView {
        std::string name, draft, image="dm/avatar-fallback.png";
        std::vector<std::pair<bool,std::string>> messages;
        // What was typed, for messages sent as a translation, by message index.
        std::map<std::size_t,std::string> originals;
    // Indices into messages that are status lines (a friend going online or offline), not messages from either side.
    std::set<std::size_t> notices;
        std::optional<session::DirectMessage> invitation;
        bool offer_only=false; // made by an offer or a request, not by a message or the person: no conversation yet to RLV's @startim
        unsigned unread=0, cascade_offset=0;
        std::size_t rendered_messages=0;
        bool opened=false;
        std::chrono::steady_clock::time_point remote_typing_until{}, typing_edit{}, typing_sent{};
        bool requested=false, profile_received=false;
        std::chrono::steady_clock::time_point profile_retry{};
        // Whether a person who is no friend is online, from their profile: asked for when the window opens and once a minute
        // while it is. `status_pending`: the next profile was asked for this alone.
        std::optional<bool> online;
        bool status_open=false,status_pending=false;
        std::chrono::steady_clock::time_point status_asked{};
        session::Uuid profile_image{};
        streaming::Handle<texture::Asset> portrait;
        bool portrait_set=false;
        // Messages [0, history) came from the saved history (ui_dm_history.cpp); [saved, size) are not in the file yet.
        std::size_t history=0, saved=0, history_lines=0;
        // By message index: the translation of an incoming message into the viewer's language, and when each message
        // came (seconds since 1970; from the history file, else when it was first shown).
        std::map<std::size_t,std::string> translations;
        std::map<std::size_t,std::int64_t> times;
    };
    struct PeopleList {
        struct Person {session::Uuid id{};std::string name;bool moderator=false;};
        std::string shown;
        std::vector<std::pair<session::Uuid,Rml::ObserverPtr<Rml::Element>>> marks;
    };
    // A group's chat or a conference (ui_group_chat.cpp), by its session's id.
    struct GroupConversation : ChatView {
        struct Line { session::Uuid from{}; std::string text; std::int64_t time=0; bool own=false,past=false; };
        session::Uuid id{},other{}; // other: whom a conference's messages are addressed to
        bool group=false;           // a group's; else a conference
        bool started=false,ended=false,fresh=false,opened=false,people_shown=true,history_asked=false,members_asked=false;
        std::string name,draft,status,status_shown="-",count_shown;
        std::vector<Line> lines;std::size_t rendered=0;
        std::vector<std::string> waiting; // written before it had started
        std::map<session::Uuid,session::GroupChatMember> members;
        std::map<session::Uuid,std::string> names; // as the messages gave them
        std::vector<session::Uuid> spoke;          // the last to have spoken first
        unsigned unread=0,cascade_offset=0;
        std::chrono::steady_clock::time_point asked{},began{},people_refresh{};
        PeopleList people;
        Rml::Element *history_element=nullptr,*status_element=nullptr,*draft_element=nullptr,*emoji_element=nullptr,*send_element=nullptr,*people_element=nullptr,*count_element=nullptr,*add_element=nullptr;
    };
    struct RoomFace { session::Uuid image{}; streaming::Handle<texture::Asset> portrait; bool received=false,set=false; std::chrono::steady_clock::time_point retry{}; };
    std::map<session::Uuid,GroupConversation> group_chats_;
    std::map<session::Uuid,RoomFace> room_faces_;
    std::chrono::steady_clock::time_point room_look_{};
    session::Uuid avatar_menu_room_{}; // the chat whose list the avatar menu is being opened from
    bool room_members_busy_=false;
    std::mutex room_members_mutex_;
    std::optional<std::pair<session::Uuid,session::Session::GroupMembers>> room_members_result_;
    std::jthread room_members_thread_; // after what it writes
    GroupConversation* room_of(const Rml::Element*);
    session::Uuid room_target(const GroupConversation&) const;
    std::string room_title(const GroupConversation&) const;
    std::string room_person(const GroupConversation&,const session::Uuid&) const;
    bool room_may_talk(const GroupConversation&) const;
    std::vector<session::Uuid> room_faces(const GroupConversation&) const;
    void create_room_window(GroupConversation&);
    void open_room(GroupConversation&,bool focus_input);
    void open_group_chat(const session::Uuid& group,const std::string& name);
    void start_conference(std::vector<session::Uuid> people);
    void receive_group_chat(session::GroupChatEvent event);
    void send_room_message(GroupConversation&);
    bool group_chat_event(Rml::Event&);
    void group_chat_profile(const session::AvatarProfileImage&);
    bool update_room_faces();
    void update_room_people(GroupConversation&);
    void ask_room_members(GroupConversation&);
    void update_group_chats();
    void render_room(GroupConversation&);
    void render_room_chiclets(Rml::Element* chips);
    void rebind_group_chats();
    void keep_group_drafts();
    void redraw_group_chats();
    void clear_group_chats();
    // Groups whose chat never shows (their page's "Mute Group DMs"), kept per account.
    std::set<session::Uuid> muted_groups_;std::string muted_groups_account_;
    void load_muted_groups();
    void mute_group(const session::Uuid& group,bool on);
    void show_room_mute(const session::Uuid& person);
    void mute_in_room(Rml::Element* item);
    void group_chat_sample();
    void fold_direct_history(ChatView&);
    // Thumbnails below a direct message's web links (link_previews.h, ui_link_previews.cpp). A message's links wait in
    // link_preview_waits_ until their pictures come; the row under the message shows once the first one has.
    struct LinkPreviewWait {Rml::ObserverPtr<Rml::Element> row;session::Uuid peer{};std::string link;link_preview::Source source;};
    std::vector<LinkPreviewWait> link_preview_waits_;
    std::unique_ptr<link_preview::Previews> link_previews_;
    std::set<std::string> link_preview_images_;
    std::chrono::steady_clock::time_point link_preview_check_{};
    bool link_previews_shown_=true;
    Rml::ElementPtr link_preview_row(const session::Uuid& peer,bool outgoing,Rml::Element& bubble);
    void update_link_previews();
    void clear_link_previews();
    void test_link_previews();
    // Previews of links from people who are not friends: "none", "trusted" (link_preview::Source::trusted) or "all".
    std::string link_previews_strangers_="none";
    bool link_previews_syncing_=false;
    void bind_link_previews(Rml::ElementDocument*);
    bool link_preview_event(Rml::Event&);
    void bind_land_lines(Rml::ElementDocument*);
    bool land_lines_event(Rml::Event&);
    bool property_lines_=false,parcel_walls_=false,land_lines_syncing_=false;int ban_lines_=1;
    void add_direct_translation(Rml::Element* bubble,const std::string& translation);
    void load_direct_history(const session::Uuid&,DirectConversation&);
    void save_direct_histories();
    struct NotificationEntry { session::Notification notification; bool expanded=true; std::uint64_t pending=0; std::string status; bool pending_accept=false, pending_block=false; int pending_choice=-1; std::string draft; bool name_resolved=false; bool object_info=false; std::uint64_t serial=0; };
    // An object message's menu (a right click on the object's name) and the object it is for.
    std::optional<session::Uuid> notification_menu_object_;
    void open_notification_object_menu(const session::Uuid& object,float x,float y);
    // Script dialogs and permission requests, shown one at a time in their own window in the order they came; the back is
    // the one shown (ui_script_dialog.cpp).
    std::vector<NotificationEntry> script_dialogs_;
    // Which entry is on screen and when its buttons start taking clicks: one that has just come up waits, so it cannot
    // collect a click meant for what was there before. The object last answered is let off, which keeps its menus quick.
    std::uint64_t script_dialog_serial_=0,script_dialog_shown_=0;
    bool script_dialog_arming_=false;
    std::chrono::steady_clock::time_point script_dialog_armed_{},script_dialog_answered_at_{};
    session::Uuid script_dialog_answered_{};
    void update_script_dialog();
    bool script_dialog_follows(const session::Notification&) const;
    void bind_script_dialog(Rml::ElementDocument*);
    bool queue_script_dialog(session::Notification&);
    void keep_script_draft();
    void render_script_dialog();
    void name_script_dialog(); // the texts of the one shown, in place: what is being typed in it goes on
    void dismiss_script_dialog();
    void clear_script_dialogs();
    bool script_dialog_event(Rml::Event&);
    // The region restart warning: a window with a countdown, shown again (and the alert sounded) each time the simulator repeats it (ui_region_restart.cpp).
    bool restart_active_=false;
    std::chrono::steady_clock::time_point restart_end_{};
    std::string restart_region_,restart_name_;
    void bind_region_restart(Rml::ElementDocument*);
    void show_region_restart(const std::string& region,int seconds);
    void update_region_restart();
    void close_region_restart();
    bool region_restart_event(Rml::Event&);
    bool script_dialog_response(std::uint64_t token,bool sent);
    NotificationEntry* incoming_friend_request(const session::Uuid&);
    void respond_to_notification(NotificationEntry&,session::NotificationResponse);
    struct GroupPortrait {
        session::Uuid asset{};
        streaming::Handle<texture::Asset> texture;
        std::string image="dock/people.png";
        bool received=false,ready=false;
        std::chrono::steady_clock::time_point retry{};
    };
    std::map<session::Uuid,GroupPortrait> notification_groups_;
    void update_notification_images();
    std::vector<NotificationEntry> notifications_;
    int notification_tab_=0;
    std::array<bool,4> notification_new_{}; // the tabs with something that came since they were last looked at
    void render_notification_tabs();
    // Set while the cursor is outside the notifications window: it closes at this time. notification_popup_ is true when an incoming notification opened it.
    std::chrono::steady_clock::time_point notification_close_at_{};
    bool notification_popup_=false;
    void show_incoming_notification(session::Notification::Category,std::chrono::steady_clock::time_point);
    void update_notification_popup(std::chrono::steady_clock::time_point);
    // How long it stays with the cursor outside: longer when it opened by itself.
    std::chrono::milliseconds notification_stay() const {return std::chrono::seconds(notification_popup_ ? 8 : 3);}
    std::uint64_t notification_next_token_=1;
    std::string notifications_account_;
    void render_notifications();
    void save_notifications();
    void sync_notifications_account();
    void load_notifications(const std::string& account);
    std::map<session::Uuid,DirectConversation> direct_messages_;
    bool direct_dirty_=false, offline_dm_notified_=false;
    bool friends_visible_=false, friends_online_only_=false, friends_blocked_=false, friends_dirty_=true;
    // Friends window (ui_friends.cpp): the selection (Ctrl toggles, Shift spans from the anchor), the rows in the order
    // shown, the sort (online first, display name, user name), what the list was built from, typing to jump to a
    // name, a right waiting for confirmation, and the resident search under Add.
    std::set<session::Uuid> friends_selection_;session::Uuid friends_anchor_{};
    std::vector<session::Uuid> friends_order_;
    int friends_sort_=0;
    // Favorite friends, per account: listed first, and with friend_favorite_notices_ the only ones whose online and
    // offline cards show.
    std::set<session::Uuid> friend_favorites_;bool friend_favorite_notices_=false;
    bool is_favorite_friend(const session::Uuid& id) const {return friend_favorites_.contains(id);}
    void set_favorite_friends(const std::vector<session::Uuid>& ids,bool favorite);
    void load_friend_favorites();
    std::string friends_list_key_;
    std::wstring friends_prefix_;std::chrono::steady_clock::time_point friends_prefix_time_{};
    session::Uuid friends_confirm_peer_{};
    bool friends_confirm_remove_=false; // the confirmation is for removing the friend, not granting object rights
    bool friends_adding_=false;std::optional<session::Uuid> friends_search_query_;std::string friends_search_shown_;
    void bind_friends(Rml::ElementDocument*);
    bool friends_event(Rml::Event&);
    void update_friend_rows();
    void update_friend_search();
    void select_friend(const session::Uuid&);
    bool friends_keyboard_active() const;
    void friends_type_select(wchar_t);
    void friends_step(int);
    void place_friends_menu(Rml::Element*,float x,float y);
    void open_friend_menu(float x,float y);
    void set_profile_groups_open(bool open);
    void grant_friend_right(const session::Uuid&,std::uint32_t bit,bool confirmed);
    std::string friend_username(const session::Uuid&);
    session::Session::FriendsSnapshot friends_snapshot_;
    std::optional<std::int32_t> money_balance_;
    // The top bar's Second Life (US Pacific) clock and its hover list of other zones, redrawn when the minute turns.
    void update_sl_time();
    std::chrono::sys_time<std::chrono::minutes> sl_time_minute_{};
    // Ctrl+Alt+F1 hides the interface except nameplates; Ctrl+Alt+F2 hides attached HUDs.
    void set_interface_hidden(bool hidden);
    bool interface_hidden_=false,huds_hidden_=false,show_transparent_=false,show_lights_=false,show_probes_=false,edit_part_next_=false;
    void toggle_show_transparent();
    std::map<session::Uuid,DirectConversation> friend_details_;
    std::chrono::steady_clock::time_point friends_refresh_{};
    // Shape editor (ui_shape_editor.cpp). `shape_base_` is the shape worn when it opened, `shape_values_`
    // the edit. Each slider end's picture is keyed (slot<<1|end); a request's key adds a generation above.
    struct ShapeHint {std::string image;std::uint64_t shown=0,requested=0,generation=0;};
    avatar::AvatarPreviews* shape_previews_=nullptr;
    std::shared_ptr<const avatar::AvatarDefinition> shape_definition_;
    bool shape_visible_=false;
    unsigned shape_part_=0;
    std::vector<std::uint8_t> shape_base_,shape_values_;
    std::vector<avatar::ShapeSlider> shape_sliders_;
    std::map<std::uint64_t,ShapeHint> shape_hints_;
    std::uint64_t shape_generation_=0;
    std::chrono::steady_clock::time_point shape_changed_{};
    struct ShapeHold {unsigned slot=0;int direction=0;double value=0;std::chrono::steady_clock::time_point last;};
    std::optional<ShapeHold> shape_hold_;
    void bind_shape_editor(Rml::ElementDocument*);
    bool shape_editor_event(Rml::Event&);
    void open_shape_editor();
    void close_shape_editor();
    void render_shape_editor();
    void render_shape_header();
    void mark_shape_row(unsigned slot);
    void update_shape_editor();
    void set_shape_value(unsigned slot,int value,bool slider);
    void request_shape_pictures();
    void release_shape_pictures();
    // Physics editor (ui_physics_editor.cpp): the Physics wearable's sliders, live on the own avatar like
    // the shape editor. `physics_base_` is what was worn when it opened, `physics_values_` the edit.
    bool physics_visible_=false;
    unsigned physics_part_=0;
    std::vector<std::uint8_t> physics_base_,physics_values_;
    std::vector<avatar::ShapeSlider> physics_sliders_;
    void bind_physics_editor(Rml::ElementDocument*);
    bool physics_editor_event(Rml::Event&);
    void open_physics_editor();
    void close_physics_editor();
    void render_physics_editor();
    void render_physics_status();
    void mark_physics_row(unsigned slot);
    void set_physics_value(unsigned slot,int value,bool slider);
    void update_physics_editor();
    // Both editors' edits as the one override of the own avatar's visual parameters.
    void apply_self_parameters();
    // Saving either editor's wearable (Session::save_wearable), one save at a time. What a save wrote stays on
    // the own avatar (`self_saved_`, by transmitted slot) until the simulator's appearance shows it or a minute
    // passes, so the avatar does not flick back while the server bakes it.
    std::optional<unsigned> wearable_saving_;
    std::vector<std::uint8_t> wearable_saving_base_,wearable_saving_values_,wearable_saved_values_;
    std::map<unsigned,std::uint8_t> self_saved_;
    std::chrono::steady_clock::time_point self_saved_until_{},wearable_state_checked_{};
    std::string shape_message_,physics_message_;
    bool shape_message_error_=false,physics_message_error_=false;
    // Whether the worn shape and physics can be saved, looked up once a second (and on opening an editor).
    struct WearableSaveState {bool known=false,savable=false,none=false;std::string reason;};
    WearableSaveState shape_save_state_,physics_save_state_;
    WearableSaveState wearable_save_state(unsigned wearable) const;
    bool wearable_changed(unsigned wearable,const std::vector<std::uint8_t>& base,const std::vector<std::uint8_t>& values) const;
    bool start_wearable_save(unsigned wearable,const std::vector<std::uint8_t>& base,const std::vector<std::uint8_t>& values);
    void update_wearable_save();
    // Edit on an inventory or outfit row: the worn shape or physics it names (links followed) opens its editor.
    std::optional<unsigned> worn_wearable_editor(std::string_view item) const;
    bool open_wearable_editor(std::string_view item);
    // Wearable editor (ui_wearable_editor.cpp): skin, hair, eyes, clothing, alpha, tattoo and universal.
    std::function<std::optional<OpenTarget>()> open_action_;
    std::function<void()> take_action_,take_copy_action_;
    struct ObjectContents {
        enum class Phase : std::uint8_t {loading,ready,failed,making,waiting} phase=Phase::loading;
        bool open=false,wear=false,error=false;
        session::CommerceObject root;std::uint32_t flags=0;std::string name,status,folder;
        std::optional<session::TaskInventory> inventory;
        std::uint64_t ticket=0;std::size_t expected=0,arrived=0;unsigned settled=0,polls=0;
        std::chrono::steady_clock::time_point deadline{},checked{};
    } object_contents_;
    std::string wear_folder_override_; // wear_outfit adds this folder (any folder) instead of the selected outfit
    void bind_object_contents(Rml::ElementDocument*);
    void open_object_contents(const OpenTarget&,std::string name);
    void close_object_contents();
    void render_object_contents();
    void copy_object_contents(const std::string& folder);
    void update_object_contents();
    void update_teleport_status();
    // Help > About Prism (ui_about.cpp): the viewer's version, the computer and the graphics, with a button that copies them.
    std::function<std::vector<AboutRow>()> about_details_;
    bool about_open_=false;
    void bind_about(Rml::ElementDocument*);
    void open_about();
    void render_about();
    // Help > Licenses (ui_about.cpp): the licenses shipped with the viewer, one shown at a time; its text is dropped on close.
    bool licenses_open_=false;std::string licenses_shown_;
    void open_licenses();
    void render_licenses();
    bool about_event(Rml::Event&);
    // A newer release on GitHub (ui_about.cpp): looked for while the login screen shows, and by Help > Check for updates.
    enum class UpdateState { idle, checking, current, failed };
    ReleaseCheck release_check_;
    UpdateState update_state_=UpdateState::idle;
    std::string update_version_; // the newer version, empty when none is known
    std::chrono::steady_clock::time_point update_next_check_{};
    void update_release_check();
    void render_release_check();
    // Money History (ui_money_history.cpp).
    struct MoneyHistoryState {
        struct Entry {
            std::int64_t time=0;
            session::Uuid id{},other{}; // the transaction; who it was with, null for the grid
            bool group=false;
            std::string name;           // of `other`, once known
            std::uint32_t type=0;
            std::string item;
            std::int32_t amount=0,balance=0; // amount: negative when paid
        };
        bool open=false,confirming=false,unsaved=false,stale=false;
        std::string account;
        std::vector<Entry> entries; // oldest first
        std::chrono::steady_clock::time_point saved{},rendered{},names_due{};
    } money_history_;
    void bind_money_history(Rml::ElementDocument*);
    void open_money_history();
    void render_money_history();
    void save_money_history();
    void test_money_history();
    void update_money_history();
    bool money_history_event(Rml::Event&);
    // Teleport History (ui_teleport_history.cpp).
    struct TeleportHistoryState {
        bool open=false,was_teleporting=false,arrival_teleport=false;
        std::string account,filter,status,before_region;
        std::vector<history::Place> places; // oldest first
        std::set<unsigned> collapsed;       // sections folded shut
        int selected=-1,menu_index=-1;
        std::optional<session::Vec3> before_position;
        std::optional<std::chrono::steady_clock::time_point> arrival;
        std::int64_t rendered=0;
    } teleport_history_;
    void bind_teleport_history(Rml::ElementDocument*);
    void open_teleport_history();
    void render_teleport_history();
    void save_teleport_history();
    void teleport_from_history(int index);
    void update_teleport_history();
    bool teleport_history_event(Rml::Event&);
    // RLV (ui_rlv.cpp): feeding the engine, the setting and the Restrictions window; and its hold on chat (ui_rlv_chat.cpp).
    rlv::Engine* rlv_=nullptr;
    rlv::Parts* rlv_parts_=nullptr;
    RlvAccess rlv_access_;
    std::optional<bool> rlv_held_;
    bool restrictions_open_=false;
    std::uint64_t rlv_blocks_=0; // the block list's revision the engine knows of
    std::uint64_t restrictions_shown_=0; // the engine's revision the window shows
    std::chrono::steady_clock::time_point restrictions_drawn_{};
    std::deque<session::LocalChat> rlv_lines_; // commands taken from the session that a frame had no time for
    std::chrono::steady_clock::time_point rlv_paused_until_{};
    void bind_restrictions(Rml::ElementDocument*);
    void apply_rlv();
    void reset_rlv();
    void feed_rlv(std::chrono::steady_clock::time_point now);
    void update_rlv(std::chrono::steady_clock::time_point now);
    void open_restrictions();
    void render_restrictions();
    bool restrictions_event(Rml::Event&);
    void start_rlv_chat();
    void update_rlv_chat();
    // Its gates (ui_rlv_chat.cpp). What arrives comes through one of the first three before anything else sees it: false
    // when it goes no further, and what the person may not read is taken out of it.
    bool rlv_hears(session::LocalChat&);
    bool rlv_receives(session::DirectMessage&);
    bool rlv_notifies(session::Notification&);
    bool rlv_answers(session::Notification&); // a permission request, for the person
    // Requests to attach that @acceptpermission would grant if the object, which the scene doesn't have yet, is the agent's.
    // They are shown when it turns out not to be, or takes too long.
    struct UnseenRequest { session::Notification notification; std::chrono::steady_clock::time_point until; };
    std::vector<UnseenRequest> rlv_unseen_;
    std::chrono::steady_clock::time_point rlv_unseen_checked_{};
    bool rlv_unseen(const session::Notification&) const;
    void update_rlv_unseen();
    bool rlv_silences(const std::string& line) const; // nothing of a typed line of chat may be said
    bool rlv_may_open(const session::Uuid& peer) const; // a conversation with them
    bool rlv_reply_due(const session::Uuid& peer,std::uint8_t what,std::chrono::seconds each);
    std::string invitation_error(const session::Uuid& peer,bool request,const char* unsent="Teleport invitation could not be sent") const; // why a teleport offer or request was not sent
    void sync_direct_locks();
    std::map<std::pair<session::Uuid,std::uint8_t>,std::chrono::steady_clock::time_point> rlv_replied_; // automatic replies, by kind
    bool rlv_direct_locked_=false,rlv_questions_=false; // a control in a DM window is greyed; waiting permission requests are to be asked about again
    // What the person may read and which windows may be open under RLV (ui_rlv_names.cpp), over rlv::Names. All give back
    // what they were given while nothing is held. person_name is for somebody in the world or in chat; listed_name for lists
    // of people from anywhere, where only those who have been around are hidden. readable() is for text no resident wrote.
    bool person_hidden(const session::Uuid& person,bool listed=true) const;
    std::string person_name(const session::Uuid& person,const std::string& real) const;
    std::string readable(const std::string& text) const;
    std::string real_name(const session::Uuid& person,const std::string& shown) const; // for what is kept, under a stand-in
    bool land_readable(bool selected) const; // About Land may show that parcel
    void show_location_name(bool leaving=false); // leaving: the field is about to lose the focus
    bool tag_shown(const session::Uuid& person,double metres) const;
    // Floating text: whether any may be hidden, whether this prim's is, and how texts are read now: 0 as they are, else a
    // number that changes when readable_hover_text would answer differently.
    bool hides_hover_texts() const;
    bool hover_text_shown(const session::Uuid& prim,bool hud) const;
    int hover_text_reading() const;
    int hover_reading_=0; // how set_hover_texts read them last
    std::string readable_hover_text(const std::string& text) const;
    void meet_avatars(std::span<const avatar::NameplateAnchor>,const session::Uuid& self);
    void meet_person(const session::Uuid&,const std::string& name);
    void visit_places();
    void update_rlv_names(std::chrono::steady_clock::time_point now);
    void close_rlv_windows();
    // What they may see and choose of the sky and the camera (ui_rlv_view.cpp), over rlv::View.
    bool camera_focus_allowed() const;
    bool pictures_allowed() const;
    bool choose_environment(); // before the person's choice of an environment: false, and said, when an object forbids it
    void choose_time_of_day(std::optional<lighting::Preset>);
    void update_rlv_view();
    unsigned rlv_view_shown_=7;
    Rml::ElementDocument* rlv_view_document_=nullptr;
    void redraw_names(bool rules); // false: only somebody or somewhere new is known
    std::size_t names_said() const; // what the texts redrawn seldom say under what is known now, as one number
    std::size_t rlv_names_said_=0;
    std::uint64_t rlv_names_held_=1,rlv_names_rules_=1,rlv_names_shown_=1; // what was last acted on: held at all, and in names
    std::chrono::steady_clock::time_point rlv_names_next_{},rlv_people_next_{},rlv_places_next_{};
    // Test scenes (ui_test_scenes.cpp): the login screen's strip, and the Dev menu's window of scenes and their views.
    struct TestScenesState {
        std::vector<test_scenes::Scene> scenes;
        std::string open;
        OpenTestScene on_open;
        std::function<void()> on_leave;
        bool window_open=false;
        std::optional<std::pair<std::string,std::string>> pending; // a scene and view chosen, opened on the next update
    } test_scenes_;
    void bind_test_scenes(Rml::ElementDocument*);
    void render_test_scenes();
    void update_test_scenes();
    bool test_scenes_event(Rml::Event&);
    // Search (ui_search.cpp): the legacy directory. A tab per kind of result, each keeping its own query, page and
    // results; the selected result's details show beside the list.
    struct SearchTab {
        std::string text,price,area,sort,message; // sort: empty for the tab's own order
        int category=0,land_type=0,day=0;
        bool pg=true,mature=true,adult=false,limit_price=false,limit_area=false,upcoming=true,ascending=true;
        std::int32_t start=0;
        session::Uuid query{};
        session::Session::DirectorySearch found;
        std::vector<std::size_t> shown; // rows of `found` on this page, in the order shown
        bool more=false,searched=false;
        std::chrono::steady_clock::time_point sent{};
        int selected=-1;                // into found.results
    };
    struct SearchState {
        bool open=false,syncing=false; // syncing: controls being set from the tab, not by the user
        session::DirectoryKind tab=session::DirectoryKind::people;
        std::array<SearchTab,session::directory_kinds> tabs;
        std::uint64_t revision=UINT64_MAX;
        std::optional<session::DirectoryDetail> detail;     // the selected place, land sale, event or classified
        std::optional<session::GroupProfileImage> group;     // the selected group
        bool detail_pending=false;
        std::chrono::steady_clock::time_point detail_sent{};
        session::Uuid image_asset{};std::string image;bool image_set=false;
        streaming::Handle<texture::Asset> texture;
    } search_;
    void bind_search(Rml::ElementDocument*);
    void open_search();
    void close_search();
    void show_search_tab(session::DirectoryKind);
    void read_search_controls();
    void sync_search_controls();
    void run_search(std::int32_t start);
    void sort_search_results();
    void render_search_results();
    void render_search_detail();
    void select_search_result(int index);
    void clear_search_detail();
    void search_group_profile(const session::GroupProfileImage&);
    void update_search();
    bool search_event(Rml::Event&);
    // About Land and the location bar's parcel icons (ui_parcel_info.cpp).
    struct ParcelInfoState {
        bool open=false,names_pending=false,selected=false;
        std::string page="general",region_shown;
        std::optional<std::uint64_t> flags_shown; // the parcel rules the location bar shows
        std::optional<std::uint64_t> revision;    // the AboutLand revision shown
        std::optional<std::int32_t> asked_parcel; // the parcel request_about_land() last asked about, and in which region
        std::string asked_region;
        const void* parcel_shown=nullptr;
        std::shared_ptr<const session::ParcelDetails> parcel_keep; // keeps parcel_shown from being reused
        std::uint64_t environment_revision=0;
        std::chrono::steady_clock::time_point rendered{};
        struct Thumb { session::Uuid id{}; streaming::Handle<texture::Asset> texture; std::string image; bool set=false; } snapshot,media;
        // Edits sent but not yet answered: shown in place of the parcel `draft_base` until another ParcelProperties comes.
        std::shared_ptr<const session::ParcelDetails> draft;const void* draft_base=nullptr;
        session::Session::AboutLand land; // what is shown (with the draft)
        // The picker under a button: groups, residents, experiences or day cycles; what a choice does.
        enum class Pick : std::uint8_t { none, group, allowed, banned, experience_allowed, experience_blocked, buyer, day } pick=Pick::none;
        std::optional<session::Uuid> resident_query;std::uint64_t experience_query=0;std::string picker_shown;
        std::set<session::Uuid> chosen_allowed,chosen_banned,chosen_experiences_allowed,chosen_experiences_blocked; // rows picked in the lists
        session::Uuid chosen_owner{};
        bool selling=false;session::Uuid sell_buyer{};std::string sell_buyer_name;
        bool environment_dirty=false,rendering=false; // rendering: the controls are being filled (their change events are not edits)
        session::Uuid texture_was{};std::optional<session::Uuid> texture_pending; // the texture picker's choice until it closes
        std::string status;std::chrono::steady_clock::time_point status_until{};
        std::optional<session::Vec3> point; // the selected parcel's point, region-local
    } parcel_info_;
    // Script Info, from About Land: the scripts of the parcel it showed when asked.
    struct ParcelScriptsState {
        bool open=false,names_pending=false;
        std::uint64_t query=0;
        session::Uuid region{};session::Vec3 point{};std::string parcel;
        std::optional<std::uint64_t> shown; // query*4 + what had come
        std::chrono::steady_clock::time_point rendered{};
    } parcel_scripts_;
    void open_parcel_scripts();
    void request_parcel_scripts();
    void update_parcel_scripts();
    std::optional<session::Vec3> region_facing_; // the agent's forward axis, region frame
    session::Region agent_region_; // the agent's region, from its handshake
    std::optional<session::Vec3> land_menu_point_; // where the land menu was opened, region-local
    std::optional<Rml::Vector2f> land_menu_press_;   // the right press that opened it, while still held
    void land_menu_closed();
public:
    // The menu for a right-click on the ground at `point` (region-local); the parcel there is selected (outlined)
    // while it shows.
    void show_land_menu(int x,int y,const session::Vec3& point,bool right_held=false);
    bool land_menu_at(int x,int y) const;
    void hide_land_menu();
private:
    void bind_parcel_info(Rml::ElementDocument*);
    // `selected`: About Land shows the parcel selected on the ground (its lines stay while it is open).
    void open_parcel_info(bool selected=false);
    void render_parcel_info(const session::Session::AboutLand&);
    std::string parcel_person_name(const session::Uuid& id,bool group);
    void show_parcel_thumb(ParcelInfoState::Thumb&,const session::Uuid& id,const char* image_id);
    void select_parcel_info_page(const std::string& page);
    void update_parcel_info();
    bool parcel_info_event(Rml::Event&);
    // About Land's changes (ui_parcel_info.cpp): what the agent may change on the parcel shown, and the edits.
    struct LandRights { bool identity=false,options=false,media=false,landing=false,find_places=false,manage_allowed=false,manage_banned=false,
        group=false,deed_allow=false,deed=false,sell=false,release=false,reclaim=false,environment=false,return_owner=false,return_group=false,return_other=false,
        buy=false,buy_group=false,buy_pass=false,divide=false,terraform=false; };
    static std::string parcel_area(const session::ParcelDetails&);
    void buy_land(const session::ParcelDetails&,bool for_group);
    void abandon_land(const session::ParcelDetails&);
    void confirm_land(const char* title,const std::string& message,const char* label,session::ParcelAction);
    // The Land tool (ui_build_land.cpp).
    void bind_build_land(Rml::ElementDocument*);
    bool build_land_event(Rml::Event&);
    void land_changed(); // a parcel was changed: what was selected is asked for again once the simulator has redrawn its lines
    struct LandToolState {
        bool active=false;
        std::string status,area;bool refused=false;
        std::optional<session::Vec3> reselect;std::uint64_t reselect_revision=0;std::chrono::steady_clock::time_point reselect_by{};
        bool checking=false; // a stroke began on ground that is not the agent's: whether it may be changed has been asked
        std::function<bool()> apply;std::function<void()> undo;
    } land_tool_;
    LandRights land_rights(const session::ParcelDetails&);
    void edit_parcel(const std::function<void(session::ParcelDetails&)>& change);
    void commit_parcel_control(Rml::Element*);
    void edit_parcel_list(ParcelInfoState::Pick list,const std::vector<session::Uuid>& add,const std::vector<session::Uuid>& remove);
    void open_parcel_picker(ParcelInfoState::Pick,Rml::Element* anchor);
    void close_parcel_picker();
    void render_parcel_picker();
    void parcel_picked(const session::Uuid&,const std::string& name);
    picker::Reply parcel_texture_picker(picker::Request::Action,const session::Uuid&);
    void parcel_status(std::string message);
    // World Map (ui_world_map.cpp).
    struct WorldMapState {
        bool open=false,centred=false,people=true,dirty=true,waiting_tiles=false,dragging=false,dragged=false;
        double cx=0,cy=0,ppr=96;                  // the view's centre (global metres) and pixels per region
        double drag_x=0,drag_y=0,drag_cx=0,drag_cy=0;
        std::optional<std::array<double,3>> destination;
        std::optional<std::array<double,2>> self_shown;
        std::string search,status;std::optional<std::array<float,3>> search_spot;
        std::chrono::steady_clock::time_point search_deadline{},rendered{};
        std::uint64_t map_revision=0;
        std::map<std::uint64_t,session::MapRegion> regions;
        std::map<std::uint64_t,std::vector<session::MapItem>> people_items;
        std::map<std::pair<int,int>,std::chrono::steady_clock::time_point> chunks_asked;
        std::map<std::uint64_t,std::chrono::steady_clock::time_point> people_asked;
        std::set<map::TileKey> tiles_shown;      // registered as interface images
        // A friend shown from the friends list: their last spot, and when they were asked for and last asked.
        std::optional<session::Uuid> tracked;std::string tracked_name;std::optional<std::array<double,2>> tracked_at;
        std::chrono::steady_clock::time_point tracked_since{},tracked_asked{};
        // The sidebar: the place at the destination (looked up as a SLURL's place is) and the friends who can be found.
        bool side=true;
        struct Place { session::Uuid key{}; bool ready=false,failed=false; session::ParcelInfo parcel; std::string image,owner; bool image_set=false; streaming::Handle<texture::Asset> texture; } place;
        std::string friends_key;
    } world_map_;
    std::unique_ptr<map::Tiles> map_tiles_;
    std::uint64_t agent_region_handle_=0;
    // The dock folded up into its logo (remembered); clipped while it rolls until dock_roll_until_.
    bool dock_folded_=false;std::chrono::steady_clock::time_point dock_roll_until_{};
    // A folded dock opens while the pointer is over it (not until the pointer has left after folding it), and folds
    // again a moment after it leaves.
    bool dock_peek_=false,dock_peek_armed_=true;std::chrono::steady_clock::time_point dock_peek_hold_{};
    void update_dock_peek();
    void fold_dock(bool folded,bool animate=true);
    void sync_top_menus();
    static constexpr const char* top_menus[]{"menu-self","menu-me","menu-world","menu-build","menu-dev","menu-help"}; // each with its "-popup"
    // Dev menu: a friend toast as one arrives, to tune its look (a friend's, else a made-up one).
    void test_friend_toast(bool online);
    std::optional<std::array<double,2>> agent_global() const;
    void bind_world_map(Rml::ElementDocument*);
    void open_world_map();
    void close_world_map();
    void find_on_world_map(const std::string& region,std::optional<std::array<float,3>> spot=std::nullopt);
    void choose_map_destination(double x,double y,double z);
    void show_friend_on_map(const session::Uuid& peer,const std::string& name);
    void render_map_place();
    void map_place_reply(const session::Session::LandmarkInfo&);
    void update_map_side();
    std::optional<std::string> map_destination_slurl() const;
    void render_world_map();
    void render_world_map_footer();
    void update_world_map();
    bool world_map_event(Rml::Event&);
    std::optional<std::string> teleport_status_shown_;
    bool object_contents_event(Rml::Event&);
    struct WearableEditor {
        bool open=false,loaded=false,failed=false,savable=false,coloring=false,preview_due=false,message_error=false;
        bool male_shown=false; // the sliders were last built for a male shape (some differ by sex)
        std::string item,name,save_reason,message,items_shown;
        session::Uuid asset{};     // the worn item's asset: what the compositor's preview stands in for
        unsigned type=0,panel=0;
        std::map<unsigned,float> asset_parameters; // every weight the asset holds, for the preview
        std::map<unsigned,float> base,weights;     // the editable weights: as saved, and as edited
        std::map<unsigned,session::Uuid> base_textures,textures;
        int picking=-1;session::Uuid picking_was{};
        std::map<session::Uuid,texture::Assets::Handle> thumbnails;std::set<session::Uuid> thumbnails_ready;
        std::chrono::steady_clock::time_point previewed{},checked{};
    } wearable_editor_;
    void bind_wearable_editor(Rml::ElementDocument*);
    void open_generic_wearable_editor(const std::string& item);
    void close_generic_wearable_editor();
    bool wearable_edit_dirty() const;
    std::map<unsigned,std::uint8_t> wearable_edit_bytes() const;
    void preview_wearable_edit();
    void render_wearable_editor();
    void render_wearable_items(); // the title and the worn items to switch between, without touching the sliders
    void render_wearable_status();
    void update_wearable_editor();
    // A newly worn shape shows on the own avatar at once (ui_wearable_editor.cpp), not only after the server bakes it.
    const session::Inventory* worn_shape_model_=nullptr;
    session::Uuid worn_shape_{};
    bool worn_shape_pending_=false;
    std::chrono::steady_clock::time_point worn_shape_checked_{};
    void update_worn_shape();
    picker::Reply wearable_editor_picker(picker::Request::Action,const session::Uuid&);
    void wearable_editor_saved(const session::WearableSaveResult&);
    bool wearable_editor_event(Rml::Event&);
    // The own avatar's parameters as an editor starts from: the appearance received, with anything saved since
    // that has not come back from the server yet over it. Empty until an appearance arrives.
    std::vector<std::uint8_t> own_parameters() const;
    void render_shape_save();
    // Poses window (ui_poses.cpp): standard pose-stand animations on the own avatar.
    bool poses_visible_=false,poses_paused_ao_=false;
    session::Uuid poses_active_{};
    void bind_poses(Rml::ElementDocument*);
    bool poses_event(Rml::Event&);
    // Pose studio window (ui_pose_studio.cpp). Closing it ends posing. The bone list is folded by group: only open
    // groups (or, while searching, the matches) have rows, and those rows are kept to update their values in place.
    struct PoseUi {
        bool local=true,handles=true,syncing=false;
        std::string filter;
        std::uint64_t revision=UINT64_MAX;
        std::uint32_t session=UINT32_MAX;
        unsigned shown=UINT32_MAX; // the bone the sliders show
        // A slider being dragged (turn X, Y, Z, then offset X, Y, Z), its bone, and that bone's values when the drag began.
        int jog=-1;unsigned jog_joint=UINT32_MAX;std::array<float,3> jog_base{};
        bool active=false,starting=false,linked=false;
        std::chrono::steady_clock::time_point linked_shown{};
        std::vector<std::pair<unsigned,Rml::Element*>> rows;
        std::chrono::steady_clock::time_point reset_armed{};
    };
    pose::Studio* pose_studio_=nullptr;
    bool pose_visible_=false;
    PoseUi pose_;
    void bind_pose_studio(Rml::ElementDocument*);
    bool pose_studio_event(Rml::Event&);
    void open_pose_studio(bool open);
    void build_pose_rows();
    bool pose_key(UINT message,WPARAM wparam);
    void show_pose_values(bool sliders);
    void pose_file(bool save);
    // Photo mode (ui_photo.cpp): a document of its own, shown in place of the rest of the interface.
    Rml::ElementDocument* photo_document_=nullptr;
    bool world_frozen_=false;
    struct PhotoMode {
        float focal=0,roll=0,day=.5f;  // millimetres in front of a frame 24 mm tall; degrees; the time slider's place in the day
        float yaw=0,pitch=0;           // degrees from where the camera looks
        PhotoGrade grade;              // the look panel, kept from one visit to the next but for the start's Post processing
        PhotoGrade start;              // where its controls go back to: the defaults, and the Post processing settings
        bool eyes=false;               // Eye contact
        bool full=true;                // Full resolution
        int aspect=0,guide=0;          // the picture's shape and the guide laid over it
        bool bare=false,adjusting=false,syncing=false,shot=false,cutout=false;
        float aperture=0,focus=5;      // the aperture control's place, 0 for Off; metres to a focus set by hand
        PhotoFocus focus_mode=PhotoFocus::automatic;
        float focus_shown=-1;          // where the focus control stands, and the distance it shows
        std::string focus_text;
        std::chrono::steady_clock::time_point mark_until{};  // the ring where a click put the focus
        std::chrono::steady_clock::time_point awake_until{},intro_until{},flash_until{};
        std::array<int,2> pointer{-1,-1};
        unsigned width=0,height=0;int laid_aspect=-1,laid_guide=-1;  // what the frame and guides were last laid out for
        std::optional<lighting::Preset> time_before;std::optional<float> day_before;  // the sky to go back to
        // A sky, water or day picked here: the person's own environment as it was before (null: none), put back on leaving.
        bool env_picked=false,env_shown=false,env_opened=false;std::shared_ptr<environment::Layer> local_before;
        bool shared=false;             // Region: the person's own environment is set aside for the pictures
    } photo_;
    float sky_day_position_=.5f;
    std::vector<std::future<bool>> photo_saves_; // false: the picture could not be written
    void bind_photo_tools(Rml::ElementDocument*);
    bool photo_tools_event(Rml::Event&);
    void load_photo_document();
    void open_photo_mode();
    void close_photo_mode();
    void show_photo_values();
    void sync_photo_controls();
    void update_photo_mode();
    void follow_photo_day(float position);
    void hold_photo_environment();
    void open_photo_environment(int kind);
    void toggle_world_freeze();
    void cycle_photo_guide();
    void toggle_photo_controls();
    void toggle_photo_backdrop();
    void take_photo();
    // Groups window (ui_groups.cpp): the groups the agent belongs to, with their insignias, and one group's page.
    bool groups_visible_=false,groups_page_pending_=false;
    session::Uuid groups_page_{};                                // the group whose page is shown; null for the list
    std::optional<session::GroupProfileImage> groups_page_data_;
    std::string groups_key_,groups_page_key_,groups_page_name_;
    std::chrono::steady_clock::time_point groups_page_deadline_{};
    // Joining or leaving: the question asked before it, then the wait for the membership to change.
    enum class GroupMembership { none, join, leave };
    GroupMembership groups_confirm_=GroupMembership::none,groups_waiting_=GroupMembership::none;
    std::chrono::steady_clock::time_point groups_waiting_until_{};
    struct GroupInsignia {session::Uuid asset{};streaming::Handle<texture::Asset> texture;bool set=false;};
    std::map<session::Uuid,GroupInsignia> groups_insignia_;
    void bind_groups(Rml::ElementDocument*);
    void clear_groups();
    void update_groups();
    void render_group_page(const std::vector<session::AgentGroup>&,const session::Uuid& active);
    void group_page_profile(const session::GroupProfileImage&);
    bool group_insignia(const session::Uuid& group,const session::Uuid& asset,bool& changed);
    std::string group_join_blocker(std::size_t member_of);
    bool groups_event(Rml::Event&);
    // The page's tabs for a group the agent is in: General (0), Members (1), Roles (2), Notices (3).
    int groups_tab_=0;
    // Members: loaded by HTTP on a thread, shown a page at a time, names filled in as they arrive.
    struct GroupMembersView { session::Uuid group{}; std::vector<session::GroupMember> members; std::string error,key; bool loading=false,loaded=false; std::size_t shown=100; std::chrono::steady_clock::time_point names_checked{},rendered{}; std::map<session::Uuid,std::string> names,folded; float scroll=-1.f; };
    GroupMembersView groups_members_;
    // Roles and the titles the agent may wear: replies come in parts, gathered by request.
    struct GroupRolesView { session::Uuid group{},request{},pairs_request{},titles_request{}; std::vector<session::GroupRole> roles; std::uint32_t total=0,pairs_total=0;
        std::vector<std::pair<session::Uuid,session::Uuid>> pairs; std::vector<session::GroupTitle> titles; std::set<session::Uuid> open; std::string key,titles_key; bool asked=false; };
    GroupRolesView groups_roles_;
    // Notices: the list, the one opened (its text comes as an instant message) and a new one being written.
    struct GroupNoticesView { session::Uuid group{},open{}; std::vector<session::GroupNoticeEntry> notices; std::string subject,body,from,key; std::uint32_t timestamp=0;
        bool loading=false,body_pending=false,composing=false; std::chrono::steady_clock::time_point refresh{}; };
    GroupNoticesView groups_notices_;
    void group_tab(int tab);
    void group_reply(session::GroupReply&);
    bool group_notice_arrived(const session::Notification&);
    void render_group_members(const session::AgentGroup& mine);
    void render_group_roles();
    void render_group_notices(const session::AgentGroup& mine);
    void render_group_titles();
    std::mutex groups_members_mutex_;
    std::optional<std::pair<session::Uuid,session::Session::GroupMembers>> groups_members_result_;
    std::jthread groups_members_thread_; // after what it writes: stopped and joined first
    // The frame rate on the top bar: frames and time since it last changed.
    unsigned top_fps_frames_=0;double top_fps_ms_=0;
    // Area Search (ui_area_search.cpp).
    struct AreaSearchEntry {
        area_search::Object object;
        std::string name,description;
        std::u32string folded_name,folded_description;
        session::Uuid owner{};
        std::chrono::steady_clock::time_point requested{};
        unsigned attempts=0;
        std::uint64_t seen=0; // the scan that last found it
        bool ready=false,for_sale=false;
    };
    struct AreaSearchState {
        bool open=false,fuzzy=false,payable=false,scripted=false,for_sale=false,mine=false,dirty=false,request=false,descending=false;
        float radius=96;
        int column=0;                                   // sorted by: metres, name, description, flags
        std::string query_text,owner_name,shown,owner_shown,status;
        area_search::Query query;
        std::map<session::Uuid,AreaSearchEntry> entries;
        std::vector<const AreaSearchEntry*> rows;      // shown, in order
        session::Uuid owner{},chosen{};
        std::optional<session::Uuid> owner_query;
        std::uint64_t region=0,scan=0;
        SelectionKey selected;
        std::size_t offset=SIZE_MAX,visible=0;
        std::chrono::steady_clock::time_point next_scan{},next_filter{},next_request{};
        std::optional<AreaMenu> menu;
    } area_search_;
    void bind_area_search(Rml::ElementDocument*);
    void open_area_search();
    void refresh_area_search();
    void sync_area_search_controls();
    void filter_area_search();
    void request_area_properties();
    void render_area_search(bool force);
    void render_area_owner_results();
    void set_area_owner(const session::Uuid&,std::string name);
    void update_area_search();
    void note_area_properties(const session::ObjectProperties&);
    bool area_search_event(Rml::Event&);
    bool radar_visible_=false,radar_mini_visible_=false,radar_vip_open_=false,radar_vip_shown_=false,radar_mini_locked_=false;
    struct RadarAvatar {session::Uuid id{};float x=0,y=0,z=0;std::string first,last;bool typing=false;};
    std::vector<RadarAvatar> radar_avatars_;
    std::array<float,3> radar_origin_{};
    std::vector<std::string> radar_vip_;
    std::string radar_account_,radar_query_,radar_shown_,radar_mini_shown_;
    std::chrono::steady_clock::time_point radar_refresh_{};
    std::array<float,2> radar_camera_{};        // the camera, region x/y: the minimap centres on it
    float radar_yaw_=0;                         // the camera's, for the minimap's view cone
    std::array<float,2> radar_mini_place_{};    // the mini radar's left and bottom, dp
    std::array<float,4> radar_mini_drag_{};     // pointer and place where a drag of it started, dp
    void bind_radar(Rml::ElementDocument*);
    bool radar_event(Rml::Event&);
    void update_radar();
    void render_radar();
    void save_radar_vip();
    void place_radar_mini(float left,float bottom);
    std::string radar_name(const RadarAvatar&,std::string* username=nullptr) const;
    // Minimap (ui_minimap.cpp, World menu, Ctrl+Shift+M): the world map's tiles around you with the avatars nearby.
    struct MinimapState {
        bool wanted=false,open=false,waiting_tiles=false,locked=false,has_self=true;
        double ppr=128;                         // pixels per region
        std::array<double,2> anchor{};          // the camera, metres, where #minimap-world's RML was laid out
        std::array<float,4> drag{};             // pointer and window place where a drag of the map started, dp
        std::array<double,8> layout{};          // tile level and range, canvas size and scale at that layout
        std::string shown,shift,cone,self;      // the world layer's last RML and the three transforms
        std::chrono::steady_clock::time_point rendered{};
        std::set<map::TileKey> tiles_shown;     // registered as interface images
    } minimap_;
    std::unique_ptr<map::Tiles> minimap_tiles_;
    void bind_minimap(Rml::ElementDocument*);
    void show_minimap(bool wanted);
    void close_minimap();
    void render_minimap();
    void update_minimap();
    bool minimap_event(Rml::Event&);
    // Resource monitor window (ui_resource_monitor.cpp), from monitor::ResourceMonitor.
    bool monitor_visible_=false,monitor_paused_=false;
    std::string monitor_page_="overview";
    std::deque<monitor::Sample> monitor_samples_;
    std::vector<monitor::ThreadGroup> monitor_threads_;
    std::deque<monitor::Frame> monitor_frames_;
    std::uint64_t monitor_frame_count_=0,monitor_shown_serial_=UINT64_MAX;
    std::chrono::steady_clock::time_point monitor_chart_refresh_{};
    double monitor_cost_ms_=0;
    void bind_resource_monitor(Rml::ElementDocument*);
    bool resource_monitor_event(Rml::Event&);
    void set_resource_monitor_open(bool);
    void show_monitor_page(const std::string&);
    void update_resource_monitor();
    void render_resource_monitor();
    std::unordered_map<std::string,std::string> monitor_rml_;
    void monitor_rml(const char* id,const std::string& rml);
    std::array<int,2> monitor_hover_{-1,-1}; // hovered legend rows on the Frame time page (application thread, graphics card)
    void update_monitor_hover();
    void render_bottleneck(const monitor::Analysis&);
    // Settings > Graphics > Feature cost (ui_feature_costs.cpp), from feature_costs.h.
    struct FeatureState {bool on=false,held=false;};
    std::uint64_t feature_cost_serial_=UINT64_MAX;
    std::vector<unsigned> feature_cost_order_; // the rows as shown, by feature
    bool feature_cost_rendering_=false;
    float feature_cost_projectors_=2;           // what the page's switch puts back
    std::string feature_cost_clouds_="flat";
    std::string feature_cost_antialiasing_="temporal";
    bool feature_cost_scaling_=true;            // whether resolution scaling was on with it
    void bind_feature_costs(Rml::ElementDocument*);
    void update_feature_costs();
    void render_feature_costs(const feature_costs::Snapshot&);
    bool feature_costs_event(Rml::Event&);
    FeatureState feature_state(unsigned) const;
    void switch_feature(unsigned,bool);
    void start_pose();
    void stop_pose();
    // Chat translation (ui_translate.cpp): incoming chat into the Windows language, outgoing chat into
    // the language set beside the chat bar or in each DM window.
    std::unique_ptr<translate::Service> translator_;
    bool translate_visible_=false;
    std::string translate_account_,translate_local_,translate_shown_;
    std::map<session::Uuid,std::string> translate_peers_;
    struct TranslateJob {
        enum class Kind {chat_in,dm_in,chat_out,dm_out} kind=Kind::chat_in;
        std::uint64_t chat=0;session::Uuid peer{};std::size_t index=0;std::string original,prefix;
    };
    std::map<std::uint64_t,TranslateJob> translate_jobs_;
    std::uint64_t translate_next_=1;
    // Local chat sent as a translation, waiting for its echo: (text sent, text typed).
    std::deque<std::pair<std::string,std::string>> translate_echoes_;
    void bind_translate(Rml::ElementDocument*);
    bool translate_event(Rml::Event&);
    bool translate_key(UINT message,WPARAM key,LPARAM flags);
    void update_translate();
    void render_translate();
    void set_translate_enabled(bool);
    void sync_translate_account();
    void apply_translate_fields();
    void bind_direct_translate(const session::Uuid&,UiWindow*);
    bool translate_outgoing_chat(const std::string&);
    bool translate_outgoing_dm(const session::Uuid&,const std::string&);
    void translate_incoming_chat(ChatLine&);
    void translate_incoming_dm(const session::Uuid&,const DirectConversation&);
    void finish_translation(const translate::Result&);
    bool hover_visible_=false,hover_syncing_=false;
    float hover_value_=0;
    void bind_hover_height(Rml::ElementDocument*);
    void update_hover_height();
    void sync_hover_height(float,bool text=true);
    bool commit_hover_height(bool format);
    bool hover_height_event(Rml::Event&);
    bool camera_controls_visible_=false,camera_pivot_picking_=false;
    CameraReset camera_reset_=CameraReset::none;
    Rml::Element* camera_pad_=nullptr; // the pad held down
    std::array<float,2> camera_pad_value_{};
    void bind_camera_controls(Rml::ElementDocument*);
    void toggle_camera_controls();
    void release_camera_pad();
    void hold_camera_pad(Rml::Element*,float x,float y,bool press);
    bool camera_controls_event(Rml::Event&);
    // The worn attachments window (ui_worn_attachments.cpp).
    struct WornAttach {
        std::uint32_t local_id=0;session::Uuid object{};std::uint64_t region=0,scene=0;std::string point;
        bool operator==(const WornAttach&) const=default;
    };
    struct WornRow {WornAttach attachment;std::string name;session::Uuid creator{};bool props=false,selected=false,locked=false;std::chrono::steady_clock::time_point asked{};};
    std::optional<session::Uuid> worn_avatar_;
    std::vector<WornRow> worn_rows_;
    bool worn_dirty_=false;
    std::chrono::steady_clock::time_point worn_drawn_{};
    void bind_worn_attachments(Rml::ElementDocument*);
    void open_worn_attachments(const session::Uuid& avatar,const std::string& name);
    void close_worn_attachments();
    void release_worn_selections();
    void render_worn_attachments();
    bool worn_attachments_event(Rml::Event&);
    voice::Settings voice_settings_{};
    voice::Status voice_status_{};
    session::Uuid voice_self_{};
    std::uint32_t voice_devices_revision_=UINT32_MAX;
    float voice_peak_hold_=0; // the Settings meter's peak mark, held a moment, then falling
    std::chrono::steady_clock::time_point voice_peak_time_{}, voice_meter_time_{};
    bool voice_syncing_=false;
    bool voice_muted_=false; // the controls are being set from voice_settings_, not by the user
    void bind_voice(Rml::ElementDocument*);
    bool voice_event(Rml::Event&);
    void update_voice_devices();
    void update_nameplate_voice(Rml::Element* panel,const session::Uuid& id);
    // How loud each person is, in percent of normal (0 to 200, those at 100 left out), kept for the account.
    std::map<session::Uuid,int> voice_volumes_;
    std::string voice_volumes_account_;
    std::chrono::steady_clock::time_point voice_volumes_changed_{}; // saved a moment after the slider rests
    void set_voice_volume(const session::Uuid& id,int percent);
    void save_voice_volumes();
    void show_avatar_voice(); // the avatar menu's slider, while its person is in voice
    // A list of people beside a conversation: names, their voice marks, and the nameplate's menu on a right press.
    std::optional<voice::Status> voice_sample_; // group_chat_sample's, in place of the real one
    PeopleList chat_nearby_;
    std::chrono::steady_clock::time_point chat_nearby_refresh_{};
    bool chat_nearby_shown() const;
    void update_chat_nearby();
    void fill_people(Rml::Element* list,PeopleList& people,const std::vector<PeopleList::Person>& entries);
    void update_people_voice(PeopleList& people);
    bool people_list_event(Rml::Event&);
    struct ShoeChoice {std::uint32_t local_id=0;std::string name,point;bool footwear=false;bool operator==(const ShoeChoice&) const=default;};
    std::vector<ShoeChoice> shoe_choices_;
    std::optional<std::uint32_t> shoe_request_;
    std::uint32_t shoe_measuring_=0;
    float shoe_extra_=0;
    void shoe_status(const std::string&,bool error=false);
    void update_shoe_controls();
    bool build_visible_=false;
    void bind_build(Rml::ElementDocument*);
    bool build_event(Rml::Event&);
    bool build_key(UINT message,WPARAM key);
    std::string build_status_;
    std::size_t build_faces_=0,build_selected_=0;
    // Whether the last thing selected was the agent's own attachment (worn or HUD): the Grid reference turns to Local
    // when the selection moves onto one and back to World when it moves onto a world object. Between selections of
    // the same kind it is left as chosen.
    std::optional<bool> build_reference_attachment_;
    std::function<void(bool)> build_link_,build_part_;
    int build_part_number_=-2;std::size_t build_part_count_=0;int build_land_impact_=-1;bool build_part_cycle_=false; // as last shown (-1 hidden)
    std::function<void()> build_duplicate_;
    std::string build_message_;std::chrono::steady_clock::time_point build_message_until_{};
    std::function<void()> delete_action_,delete_confirmed_,delete_declined_;
    std::optional<build::GeneralModel> build_general_applied_;
    std::function<void(const session::PropertyChange&)> build_change_;
    std::function<void(build::TransformField,const build::Vec3&)> build_transform_;
    std::optional<build::ObjectModel> build_object_applied_;
    std::function<void(const build::ObjectEditRequest&)> build_object_;
    std::map<std::string,std::string> build_object_text_;
    std::array<std::chrono::steady_clock::time_point,9> build_field_hold_{};
    void bind_build_object(Rml::ElementDocument*);
    std::optional<build::ContentsModel> build_contents_applied_;
    std::function<void(const build::ContentsAction&)> build_contents_;
    std::set<session::Uuid> build_contents_selection_;
    session::Uuid build_contents_anchor_{},build_contents_rename_{}; // the last row clicked; the row being renamed
    bool build_contents_blurred_=false;             // the rename field lost the keyboard
    std::vector<session::Uuid> build_contents_drag_; // rows dragged out of the tab
    std::function<void(const std::vector<session::Uuid>&,int,int)> contents_rez_;
    struct DropCheck {std::vector<std::string> entries;std::uint32_t flags=0;bool attachment=false,ok=false;std::chrono::steady_clock::time_point at{};} drop_check_;
    void mark_build_contents();                     // the rows' selected class
    const build::ContentsRow* build_contents_row(const session::Uuid&) const;
    std::vector<session::Uuid> build_contents_targets() const; // the selection, in the list's order
    void build_contents_menu(Rml::Event&);
    void build_contents_menu_action(const std::string& id);
    void start_contents_rename(const session::Uuid&);
    void end_contents_rename(bool save);
    bool contents_drag_accepts(const std::string& folder) const; // the inventory folder takes every dragged row
    void drop_contents_in(const std::string& folder);
    void apply_contents_permissions();
    bool show_contents_sample(); // the Contents tab with made-up items, to look at without a login
    std::function<void(const session::InventoryItem&)> open_inventory_script_;
    std::function<void(const session::LocalChat&)> chat_observer_;
    std::function<void(const session::InventoryItem&)> open_inventory_notecard_;
    std::function<void(const std::vector<std::string>&,int,int)> world_drop_;
    std::function<void(const session::Uuid&)> reset_skeleton_;
    std::array<int,2> inventory_drag_at_{-1,-1}; // the pointer during an inventory drag
    // A left press on an item that drags (inventory, worn and collection rows). RmlUi starts a drag on the first moved
    // pixel, so its moves are held back until the pointer leaves a few pixels around the press: a click stays a click.
    std::optional<std::array<int,2>> item_drag_press_;
    void bind_build_contents(Rml::ElementDocument*);
    bool build_contents_event(Rml::Event&);
    void render_build_contents(Rml::ElementDocument* document=nullptr); // the current document when none is given
    bool build_object_event(Rml::Event&);
    // The Features tab's controls read together; false when a number does not parse.
    bool build_feature_values(build::FeatureValues&);
    // Colour swatches open the colour picker; its live edits are sent at most ten times a second.
    void open_build_color(bool light);
    void preview_build_color(std::function<void()> send,bool now=false);
    void update_build_color();
    struct BuildColorPreview {std::function<void()> send;std::chrono::steady_clock::time_point next{};bool open=false;} build_color_preview_;
    bool build_applying_=false;
    // The Texture tab: the specular colour in the colour picker; the mapping rows of the map layer chosen (Diffuse, Normal,
    // Specular); one edit of the faces; and what Copy took from each section, for Paste.
    void open_build_specular_color();
    void show_build_pbr_ball();
    // The pages a build-choice select switches, shown for the value it holds (a value set by the model raises no change
    // the generic handler sees); and the Texture tab's rows whose every control is off, dimmed.
    void show_build_choice(const char* id);
    void dim_build_rows(Rml::Element* page);
    // A matball is drawn on a thread of its own once its material and textures have arrived, two at a time; the least
    // recently asked for go past 192.
    struct Matball {
        streaming::Handle<material::Asset> material;
        std::array<streaming::Handle<texture::Asset>,material::slot_count> textures;bool asked=false;
        std::future<std::shared_ptr<texture::Image>> drawing;
        bool ready=false,failed=false;std::uint64_t used=0;
    };
    std::map<session::Uuid,Matball> matballs_;std::uint64_t matball_clock_=0;
    void update_matballs();
    void show_build_maps(const build::ObjectModel&,const build::ObjectModel* old);
    void send_build_surface(const build::SurfaceEdit&);
    build::MapLayer build_map_layer_=build::MapLayer::diffuse;
    // The Object and Features tabs' Copy: the transform rows (position, size, rotation as shown), the whole shape, the
    // physics values and material, and the light (with its projector image when the agent may use it).
    struct BuildClipboard {
        std::optional<build::SurfaceEdit> surface,material,mapping;
        std::optional<std::array<build::Vec3,3>> transform;
        std::optional<build::ObjectValues> shape;
        std::optional<build::FeatureValues> physics,light;
    } build_clipboard_;
    void bind_build_general(Rml::ElementDocument*);
    bool build_general_event(Rml::Event&);
    std::array<std::string,9> build_fields_;
    std::function<bool(int,int,float)> depth_hit_test_;
    bool avatar_menu_held_=false;
    std::optional<Rml::Vector2f> object_menu_drag_press_;
    // Panel context menu opened by a right press that is still held: releasing over an option activates it.
    std::optional<std::pair<std::string,Rml::Vector2f>> held_menu_;
    void hold_menu(const char* id,Rml::Event&);
    void release_menu_option(Rml::Element*,Rml::Vector2f press,WPARAM,LPARAM);
    void layout_menu_groups(Rml::Element* menu);
    std::function<std::optional<session::AttachmentItem>()> object_menu_detach_item_;
    std::function<std::optional<session::CommerceObject>()> sit_action_;
    std::function<bool(const session::Uuid&)> edit_worn_;
    std::function<void()> rebuild_shaders_,replay_rez_;
    bool preparing_=false; int prepare_percent_=-1;
    std::chrono::steady_clock::time_point prepare_since_{}; // the panel waits a second, so a build from the driver's cache does not flash it
    std::optional<session::CommerceObject> stand_target_;
    bool ground_sitting_=false;
    // Hover height while sitting on an object (ui_hover_height.cpp): set to 0 on the sit and put back on standing, the
    // height to put back saved by account so a crash while seated still restores it at the next login.
    bool sit_hover_zero_=true,sit_hover_seated_=false,sit_hover_pending_=false;std::optional<float> sit_hover_restore_;
    std::chrono::steady_clock::time_point sit_hover_stood_{};
    void update_sit_hover();void load_sit_hover();void save_sit_hover_restore();
    // Edit Profile (ui_profile_edit.cpp): the agent's own profile, changed only on Save.
    struct ProfileEditPick {
        session::Uuid id{},image{},original_image{};
        std::string name,description,region,original_name,original_description;
        std::array<double,3> global{};session::Vec3 local{};
        bool here=false,loaded=false,changed=false,fresh=false; // fresh: made here, not saved yet; here: placed where the agent stands
    };
    struct ProfileEditState {
        bool open=false,loaded=false,saving=false,shown_dirty=false;
        std::string tab="main";
        session::AvatarProfileImage original;
        std::string about,life;session::Uuid image{},life_image{};
        std::vector<ProfileEditPick> picks;std::vector<session::Uuid> removed;
        int selected=-1,picking=-1;session::Uuid picking_was{};
        std::array<session::Uuid,3> shown{};std::array<bool,3> set{};std::array<streaming::Handle<texture::Asset>,3> textures;
        std::chrono::steady_clock::time_point deadline{};
    } profile_edit_;
    std::mutex profile_save_mutex_;
    std::optional<std::string> profile_save_result_;
    void bind_profile_edit(Rml::ElementDocument*);
    void open_profile_edit();
    void load_profile_edit(const session::AvatarProfileImage&);
    void load_profile_edit_pick(const session::AvatarPick&);
    bool profile_edit_dirty() const;
    void render_profile_edit();
    void update_profile_edit();
    void save_profile_edit();
    void close_profile_edit(bool confirmed);
    picker::Reply profile_edit_picker(picker::Request::Action,const session::Uuid&);
    bool profile_edit_event(Rml::Event&);
    std::jthread profile_save_thread_; // last of these: joined before what it writes goes
    // The upload windows' threads, one a request. Each holds its window's state, so the state must not own it: once the
    // window is closed the thread is the last to let go, and would wait for itself.
    std::vector<std::jthread> upload_threads_;
    // Texture upload (ui_texture_upload.cpp).
    struct TextureUploadState;
    std::shared_ptr<TextureUploadState> texture_upload_;
    void bind_texture_upload(Rml::ElementDocument*);
    void open_texture_upload(std::string folder={}); // into that folder, or else Textures
    bool load_texture_upload(const std::filesystem::path&,std::string folder); // false when it cannot be read; the inventory window says why
    void show_texture_upload_view(); // the picture as turned, or the sculpt, at the size it has room for
    void place_texture_crop();
    void texture_upload_changed(); // the crop, its size or its alpha: the sizes offered, and the pictures tried on things
    void try_texture_upload();
    void end_texture_tries(const std::string& show);
    void render_texture_upload();
    void close_texture_upload();
    void update_texture_upload();
    void send_texture_upload();
    bool texture_upload_event(Rml::Event&);
    // Animation upload (ui_animation_upload.cpp).
    struct AnimationUploadState;
    std::shared_ptr<AnimationUploadState> animation_upload_;
    void bind_animation_upload(Rml::ElementDocument*);
    void open_animation_upload();
    bool load_animation_upload(const std::filesystem::path&); // false when the file cannot be used; the inventory window says why
    void read_animation_settings();
    void play_animation_upload(std::optional<float> hold);
    void animation_upload_progress(std::optional<float> phase);
    void render_animation_upload();
    void close_animation_upload();
    void update_animation_upload();
    void send_animation_upload();
    bool animation_upload_event(Rml::Event&);
    // Giving and paying from a DM window (ui_give_pay.cpp, ui_object_commerce.cpp).
    std::optional<std::pair<session::Uuid,std::string>> pay_avatar_; // the person the pay window is paying, when it is not an object
    void add_direct_notice(const session::Uuid& peer,const std::string& text);
    // A teleport offer or request, noted in that person's DM window when one is open.
    bool send_teleport_invitation(const session::Uuid& peer,bool request);
    bool direct_drop_event(Rml::Event&,const session::Uuid& peer,DirectConversation&);
    // Offers dragged inventory (items and folders) to a person after an "are you sure"; returns why something can't go.
    std::string offer_inventory(const session::Uuid& peer,std::string who,const std::vector<std::string>& ids);
    // The person whose nameplate is under the point, while inventory is dragged over it; the nameplate shows it can take the drop.
    std::optional<session::Uuid> nameplate_at(int x,int y) const;
    void toggle_chat_history(); // the chat bar's history button and Ctrl+H
    Rml::ObserverPtr<Rml::Element> drop_nameplate_;
    void open_pay_avatar(const session::Uuid& peer,const std::string& name);
    // Compare Items (ui_compare_items.cpp).
    struct CompareEntry {session::InventoryItem item;session::Uuid asset{};bool current=false,worn=false,none=false;}; // none: the "None" row
    struct CompareState {
        bool open=false;
        compare::Kind kind=compare::Kind::tattoo;
        std::vector<CompareEntry> entries;
        std::vector<unsigned> slots;                          // the bake slots this kind draws into
        std::vector<avatar::LayerComposites::WornItem> base;  // what was worn when comparing began: candidates are made from it
        std::vector<session::Uuid> alternatives;
        std::set<std::size_t> original;                       // the entries worn when comparing began
        std::map<int,std::vector<avatar::LayerComposites::Handle>> handles; // by entry, one per slot
        std::map<unsigned,std::pair<int,std::uint64_t>> applied;            // slot: the entry and composite revision on the avatar
        int selected=-1,committed=-1;
        std::chrono::steady_clock::time_point selected_at{};
        bool preview_ready=false,preview_failed=false,wear_sent=false,refused=false;
    } compare_;
public:
    struct ComparePreview {std::shared_ptr<const texture::Image> image;std::uint64_t revision=0;};
    // The own avatar's pictures while items are being compared, by bake slot (an empty image: none); the main loop draws them
    // in place of the unbaked previews. compare_revision() changes with them.
    const std::array<ComparePreview,11>& compare_previews() const {return compare_previews_;}
    std::uint64_t compare_revision() const {return compare_revision_;}
    // The picture in the texture upload window, to show on what is selected; no image: none.
    const ComparePreview& upload_on_faces() const {return upload_on_faces_;}
    void set_upload_selected(bool selected) {upload_selected_=selected;}
    void set_layer_composites(avatar::LayerComposites* composites) {composites_=composites;}
private:
    avatar::LayerComposites* composites_=nullptr;
    std::array<ComparePreview,11> compare_previews_{};
    std::uint64_t compare_revision_=0,compare_image_counter_=0;
    ComparePreview upload_on_faces_;bool upload_selected_=false;
    bool clothing_worn(const std::string& id) const {return clothing_ready_ && worn_clothing_.contains(id);}
    std::vector<CompareEntry> compare_selection(compare::Kind&,std::string& why) const;
    void bind_compare_items(Rml::ElementDocument*);
    void open_compare_items();
    void render_compare_items();
    void update_compare_status();
    void select_compare_item(int index);
    void commit_compare_items(const std::set<std::size_t>& wear);
    void close_compare_items(bool restore);
    void update_compare_items();
    bool compare_items_event(Rml::Event&);
    // Properties of an inventory item or folder (ui_item_properties.cpp): one window, filled when opened, saved in one edit.
    std::string item_properties_id_;
    std::optional<session::InventoryItem> item_properties_item_; // the item as opened; empty for a folder
    bool item_properties_names_=false; // creator or owner names still to come
    void bind_item_properties(Rml::ElementDocument*);
    void open_item_properties(const std::string& id);
    void update_item_properties();
    void sync_item_properties_sale();
    void save_item_properties();
    bool item_properties_event(Rml::Event&);
    static const char* inventory_icon(const session::InventoryItem&);
    static const char* inventory_icon(std::int64_t folder_type);
    // Inventory keywords (ui_inventory_keywords.cpp): per avatar, from the preferences.
    struct InventoryKeywords {
        std::string priority,folder="demo",priority_color="#8596F1",folder_color="#643D31";
        std::vector<std::string> priority_words,folder_words=inventory_keywords::parse("demo");
    } inventory_keywords_;
    std::string keywords_account_;
    const session::Inventory* keywords_model_=nullptr;
    void bind_inventory_keywords(Rml::ElementDocument*);
    void sync_inventory_keywords();
    void apply_inventory_keywords();
    void save_inventory_keywords();
    void show_inventory_keywords();
    void pick_inventory_keyword_color(bool priority);
    bool inventory_keywords_event(Rml::Event&);
    void bind_inventory_filter(Rml::ElementDocument*);
    bool inventory_filter_event(Rml::Event&);
    void apply_inventory_filter(); // reads the Filter menu into inventory_filter_ and the inventory
    session::InventoryFilter inventory_filter_;
    void sync_inventory_recent(); // the Recent tab's range, per avatar, from the preferences
    std::string recent_account_;
    const void* recent_model_=nullptr;
    bool inventory_filter_updating_=false;
    std::chrono::steady_clock::time_point group_links_checked_{};
    // The group window does not exist yet; a click on a group name comes here and does nothing for now.
    void open_group_profile(const session::Uuid& group,const std::string& name={});
    bool nameplates_alt_=false; // Alt is down: nameplates let the pointer through, so Alt+click moves the camera
    void toggle_sit_anywhere();
    std::optional<session::CommerceTarget> commerce_target_;
    std::optional<session::CommerceKind> commerce_dialog_;
    std::optional<session::CommerceQuote> commerce_properties_,commerce_prices_;
    std::function<bool()> commerce_target_live_;
    std::chrono::steady_clock::time_point commerce_deadline_{};
    // Who gets the money, shown above the object's name; and what changed on the object since the window opened, which
    // stops the window until it is reopened.
    std::string commerce_owner_,commerce_changed_;
    bool commerce_owner_known_=false;
    std::chrono::steady_clock::time_point commerce_owner_checked_{};
    bool resolve_commerce_owner();
    int object_menu_x_=0,object_menu_y_=0;
    void place_object_menu();
    void bind_object_commerce(Rml::ElementDocument*);
    void update_object_commerce();
    void render_object_commerce();
    void close_object_commerce();
    bool object_commerce_event(Rml::Event&);
    bool can_buy_object() const;
    Rml::Vector2f avatar_menu_press_{};
    bool profile_visible_=false,profile_ready_=false,profile_pick_ready_=false;
    session::Uuid profile_avatar_{},profile_pick_id_{};
    session::AvatarProfileImage profile_data_;
    session::AvatarPick profile_pick_;
    std::string profile_name_,profile_username_,profile_tab_="main";
    std::array<streaming::Handle<texture::Asset>,3> profile_images_;
    std::array<bool,3> profile_images_set_{};
    std::chrono::steady_clock::time_point profile_deadline_{},profile_pick_deadline_{};
    void open_profile(const session::Uuid&,const std::string& name="");
    void bind_profile(Rml::ElementDocument*);
    void render_profile();
    void update_profile();
    void select_profile_pick(const session::Uuid&);
    bool profile_event(Rml::Event&);
    struct TexturePicker {
        bool open=false,list=false,live=true,applied=false,pipette=false,dirty=true;
        picker::Target target=picker::Target::diffuse;
        picker::Source source=picker::Source::inventory;
        std::string query,subject,note,applied_key;bool note_ok=false;
        std::optional<picker::Entry> selected;
        std::optional<session::Uuid> was;bool was_known=false;
        std::vector<picker::Entry> recent,shown;
        std::size_t total=0,hidden=0;
        picker::Holdings holdings;bool holdings_complete=false,holdings_test=false;
        std::uint64_t holdings_revision=UINT64_MAX,local_revision=UINT64_MAX;
        picker::Holdings materials;bool materials_complete=false;std::uint64_t materials_revision=UINT64_MAX;
        std::chrono::steady_clock::time_point materials_refresh{};
        bool material() const {return target==picker::Target::material;}
        const picker::Holdings& held() const {return material() ? materials : holdings;} // what the target offers
        std::chrono::steady_clock::time_point holdings_refresh{},scene_refresh{},pipette_started{};
        std::vector<picker::Entry> scene;std::size_t scene_hidden=0;
        std::map<session::Uuid,texture::Assets::Handle> thumbnails;
        std::set<session::Uuid> thumbnails_ready;
        texture::Assets::Handle preview;
        std::string preview_image;std::string preview_key;
        std::uint32_t preview_width=0,preview_height=0;bool preview_alpha=false,preview_failed=false;
    } texture_picker_;
    std::shared_ptr<local::LocalTextures> local_textures_=std::make_shared<local::LocalTextures>();
    std::function<picker::Reply(const picker::Request&)> texture_picker_handler_;
    std::function<std::vector<picker::SceneFace>()> texture_picker_scene_;
    void bind_texture_picker(Rml::ElementDocument*);
    bool texture_picker_event(Rml::Event&);
    void update_texture_picker();
    void render_texture_picker(bool rebuild_grid=true);
    void render_texture_picker_preview();
    void select_texture_entry(const picker::Entry&);
    void close_texture_picker(bool keep);
    picker::Reply texture_picker_request(picker::Request::Action,const session::Uuid& texture={},bool local=false);
    // The Environment window and editor (ui_environment_glue.cpp, doc/environment-ui.md).
    void bind_environment(Rml::ElementDocument*);
    void update_environment();
    void open_environment(std::optional<int> tab); // an EnvironmentWindow::Tab
    bool open_environment_item(const std::string& inventory_id); // a settings item in the editor; false for other items
    bool is_environment_item(const std::string& inventory_id);
    void environment_item_action(const std::string& action,const std::string& inventory_id); // the inventory menu's Use, Parcel, Region
    picker::Reply environment_texture_picker(picker::Request::Action,const session::Uuid& texture);
    struct EnvironmentTexture {std::string title;session::Uuid was{};std::function<void(const session::Uuid&)> chosen;std::vector<std::pair<std::string,session::Uuid>> quick;}; // quick: buttons beside None
    EnvironmentTexture environment_texture_;
    EnvironmentLand environment_land() const; // where the agent stands
    void environment_notice(std::string message); // in the inventory window's status line
    std::uint64_t environment_failure_=0; // the last Control::apply_failure told of
    session::Session* environment_session_=nullptr;
    std::uint64_t environment_menu_key_=~0ull;
    std::vector<std::uint64_t> environment_shared_tickets_; // inventory menu Apply to Parcel/Region changes still running
    bool environment_parcel_rights_=false; // the agent's parcel's environment can be changed, asked about once a second
    std::chrono::steady_clock::time_point environment_rights_at_{};
    std::vector<picker::Entry> local_texture_entries() const;
    std::vector<picker::Entry> texture_source_entries(picker::Source) const;
    void add_local_texture_files();
    void release_texture_picker_images(bool all);
    struct TextureViewer {
        std::string name,date;
        bool inventory=false; // of an inventory item, not a profile's or an upload's: what @viewtexture closes
        texture::Assets::Handle asset; // until the picture is there
        Rml::Vector2f image_size{};
    } texture_viewer_;
    void open_texture_viewer(const session::Uuid&,std::string name,std::int64_t created_at=0,bool inventory=false);
    void clear_texture_viewer();
    void render_texture_viewer();
    void update_texture_viewer();
    void center_texture_viewer();
    bool layout_texture_viewer();
    void update_friends();
    void note_friend_presence(const session::Session::FriendsSnapshot& before,const session::Session::FriendsSnapshot& after);
    // Friends online and offline (ui_friend_toasts.cpp): cards beside the dock.
    struct FriendToast {session::Uuid id{};bool online=false,leaving=false,picture=false;std::uint64_t number=0;std::chrono::steady_clock::time_point until{};std::string names;};
    std::vector<FriendToast> friend_toasts_;
    std::uint64_t friend_toast_counter_=0;
    std::chrono::steady_clock::time_point friend_toasts_quiet_until_{}; // none for the friends reported just after login
    void push_friend_toast(const session::Uuid& id,bool online);
    void update_friend_toasts();
    // Marketplace deliveries (ui_delivery_toasts.cpp): cards at the top right, each with a button to the Inventory.
    struct DeliveryToast {std::uint64_t number=0;std::string id;bool folder=false,named=false;session::Uuid from{};};
    std::vector<DeliveryToast> delivery_toasts_;
    std::uint64_t delivery_toast_counter_=0;
    std::chrono::steady_clock::time_point delivery_poll_{};
    void bind_delivery_toasts(Rml::ElementDocument*);
    void push_delivery_toast(const session::InventoryDelivery&);
    void test_delivery_toast();
    void test_object_notification();
    void update_delivery_toasts();
    bool delivery_toast_event(Rml::Event&);
    void render_friends();
    bool is_friend(const session::Uuid&) const;
    // Blocks a person after asking, or unblocks them at once; `done` runs after either, with whether they are now blocked.
    void toggle_block(const session::Uuid&,const std::string& name,std::function<void(bool)> done={});
    // Blocks what a notification came from (a person, or an object by its id or else its name), after asking.
    void block_from_notification(const session::Notification&);
    // Removes notifications and script dialogs from what is now blocked, declining the offers among them.
    void drop_blocked_notifications();
    bool is_blocked(const session::Uuid&) const;
    void render_blocked();
    void open_friend_request(const session::Uuid&,const std::string& name);
    void close_friend_request();
    void open_direct_message(const session::Uuid&,const std::string& name,bool focus_input=false);
    void render_direct_messages();
    bool direct_selection_event(Rml::Event&,ChatView&,Rml::Element* history);
    void paint_direct_selection(ChatView&);
    bool copy_direct_selection();
    void remember_direct_scroll(ChatView&);
    void create_direct_window(const session::Uuid&,DirectConversation&);
    void clear_direct_messages();
    void bind_emoji(Rml::Element*);
    bool direct_message_event(Rml::Event&);
    void stop_direct_typing(const session::Uuid&,DirectConversation&);
    void update_direct_typing();
    void finish_direct_layout();
    void send_direct_message(const session::Uuid&);
    void fit_direct_draft(Rml::Element* draft); // one line, growing to six with the lines typed or pasted
    void receive_direct_message(session::DirectMessage);
    void update_direct_messages();
    double update_ms_ = 0.,update_first_ms_ = 0.;
    std::mutex frame_mutex_;
    UpdateTimings update_timings_;
    std::vector<FileStamp> scan_files() const;
    void apply_settings(bool animate = true);
    void open_settings();
    void restore_preferences();
    bool restoring_preferences_ = false;
    std::optional<GraphicsSupport> graphics_support_;
    GestureChat gesture_chat_;
    std::uint64_t gesture_trash_revision_=UINT64_MAX; // the inventory revision the Trash was last checked at
    // The chat bar's gesture suggestions: completing inline only after a typed character (not a deletion), as the
    // reference viewer; the list under the cursor keys, Tab taking the chosen one.
    bool gesture_complete_allowed_=false, gesture_completing_=false;
    std::vector<std::pair<std::string,std::string>> gesture_suggestions_; // trigger, replacement text
    std::size_t gesture_selected_=0;
    void update_gesture_suggestions();
    void render_gesture_suggestions();
    void accept_gesture_suggestion(const std::string& trigger);
    void hide_gesture_suggestions();
    std::optional<lighting::Preset> time_of_day_;
    std::optional<float> day_position_; // the Time of Day window's choice, while it is in use
    float day_slider_=-1,day_fine_=0;std::array<std::string,2> day_labels_; // what the window's sliders and their labels show
    std::chrono::steady_clock::time_point day_labels_at_{};
    bool time_visible_=false;
    float camera_smoothing_=0;
    void set_camera_smoothing(float);
    void select_settings_page(const Rml::String& page, const Rml::String& group);
    void render_settings_navigation();
    void refresh_inventory();
    bool inventory_keyboard_active() const;
    // What the focused element does with the keyboard. A text field, the code editor or an open dropdown list takes typed keys,
    // Enter and Space; a slider or closed dropdown steps with the arrow keys; anything else (a button, checkbox, row or window)
    // leaves the keyboard to chat and movement.
    enum class FocusKeys {none,arrows,typing};
    FocusKeys focus_keys() const;
    // A control reached by keyboard navigation (it shows :focus-visible) that Enter and Space press, as RmlUi does.
    bool keyboard_activates_focus() const;
    // E and T over the inventory: E opens or rolls up the folder under the mouse (Ctrl+Shift+E rolls up every folder),
    // T wears or removes the item under the mouse, or removes everything worn from a folder and its subfolders.
    bool inventory_hotkey(WPARAM key);
    void inventory_hotkey_wear(const std::string& id,bool folder,bool outfits=false);
    // Delete: to Trash, or permanently (after confirmation) when everything is already in Trash.
    void inventory_delete(const std::set<std::string>& targets);
    // Delete or Shift+D (keymap actions): the selection in the pane under the mouse (the tree's folder, or the contents'
    // selection; the contents when the mouse is over neither).
    void inventory_delete_hotkey();
    // Ctrl+Z: puts back the most recent move to Trash whose entries are still there.
    void undo_inventory_trash();
    void update_inventory_undo();
    // The window list for Ctrl+W: open, closable windows, most recently opened or used last.
    std::vector<UiWindow*> open_windows() const;
    // Minimized windows' buttons under the top bar (ui_window_tray.cpp).
    std::optional<unsigned> window_tray_serial_;
    void update_window_tray();
    bool window_tray_event(Rml::Event&);
    // Brings a window back if it is minimized, and says whether it did: a button that toggles the window stops there.
    bool restore_window(const std::string& id);
    void close_windows(bool all);
    void inventory_type_select(wchar_t character);
    std::set<std::string> inventory_star_selection(const std::string& folder) const;
    void refresh_outfits();
    void render_outfit_list(const session::OutfitsView& view);
    void render_worn_list(const session::OutfitsView& view);
    void reorder_worn_layers(std::vector<std::string> outer_to_inner);
    void update_outfit_wear();
    // Wear and remove requests, recorded so their items show a waiting spinner until the world (or the Current Outfit
    // folder, for clothing) confirms them, or 30 seconds pass.
    bool request_attachment(session::AttachmentItem item,bool attach);
    bool request_attachments(std::vector<session::AttachmentAction> actions);
    bool request_clothing(session::AttachmentItem item,bool wear);
    bool wear_pending(const std::string& item) const {return wearing_.pending(item);}
    bool request_clothing_or_attachment(const std::string& item,bool wear);
    void wear_outfit(bool collection=false,bool remove=false,bool add=false,bool edited=false,bool selected_items=false);
    std::vector<session::InventoryItem> outfit_item_targets(bool remove) const;
    bool update_outfit_item_menu();
    void outfit_item_context(Rml::Event& event);
    bool update_outfit_header_menu();
    void outfit_header_context(Rml::Event& event);
    void render_collections();
    void bind_ao(Rml::ElementDocument*);
    void refresh_ao();
    void render_ao();
    void render_ao_firestorm();
    void ao_sample();
    bool ao_event(Rml::Event&);
    void submit_ao(ao::Edit);
    void render_inventory(const session::InventoryView& view);
    // Rows above the contents list's own (1 while the ".." row to the folder above shows): scroll positions count them.
    std::size_t inventory_list_lead() const;
    void inventory_action(const std::string& id);
    void open_animation_viewer(const session::Uuid& asset,const std::string& name);
    bool inventory_drag_event(Rml::Event&);
    bool worn_drag_event(Rml::Event&);
    void clear_inventory_drag();
    Rml::Element* inventory_drag_ghost();
    void show_inventory_drag_ghost(Rml::Element* source,const std::string& id,bool folder);
    void move_inventory_drag_ghost(Rml::Event&);
    void inventory_context(const std::string& id, bool folder, bool content, Rml::Event& event);
    std::set<std::string> inventory_context_targets() const;
    // The selected attachments the Attach/Detach option acts on: all worn ones when the right-clicked entry is worn (detach), otherwise all unworn ones.
    struct InventoryAttachmentTargets {std::vector<session::InventoryItem> items; bool detach=false;};
    InventoryAttachmentTargets inventory_attachment_targets() const;
    void show_inventory_original(const std::string& id);
    // Opens the submenu that belongs to a context menu option (New, Attach to, Attach to HUD) and closes the others; null closes them all.
    void open_inventory_submenu(const char* option);
    void play_inventory_item(const std::string& id);
    bool play_animation_viewer(int mode); // the Animation window's Play Locally (1) or Play Inworld (2) for what it shows
    // Share: a person picked from those nearby and friends is offered the items (offer_inventory, which asks first).
    std::vector<std::string> share_items_;std::string share_shown_;
    void bind_share_picker(Rml::ElementDocument*);
    bool share_picker_event(Rml::Event&);
    void open_share_picker(std::vector<std::string> ids);
    void render_share_picker();
    // The same list to pick one person for something else: `picked` gets them.
    std::function<void(const session::Uuid&,const std::string&)> share_pick_;
    void open_person_picker(const std::string& title,std::function<void(const session::Uuid&,const std::string&)> picked);
    bool share_picker_open() const {return share_pick_ || !share_items_.empty();}
    void close_share_picker() {share_items_.clear();share_pick_={};share_shown_.clear();}
    void update_cache_button();
    void update_streaming();
    void apply_session();
    bool hud_visible() const;
    void render_chat();
    // Avatars' name and text colours in nearby chat (ui_chat_colors.cpp), as #RRGGBB: Settings > General > Chat.
    std::array<std::string,5> chat_colors_;
    void bind_chat_colors(Rml::ElementDocument*);
    void show_chat_colors(Rml::ElementDocument*);
    void set_chat_color(std::size_t index,const std::string& hex);
    void color_chat_row(Rml::Element* row) const;
    bool chat_colors_event(Rml::Event&);
    bool chat_transcript_stale_=false; // the history window's rows are behind chat_history_: made when it opens
    void append_chat(session::LocalChat chat, std::chrono::steady_clock::time_point received);
    void update_chat(std::chrono::steady_clock::time_point now);
    std::string location_url() const;
    std::string landmark_location() const;
    void teleport_home();
    void set_time_of_day(std::optional<lighting::Preset>,bool save);
    void set_day_position(std::optional<float>);
    void show_day_time(float position,float fine);
    void submit_teleport();
    void show_teleport_error(const std::string& reason, const char* title = "Could not teleport");
    void close_teleport_error();
    std::filesystem::path notice_folder_; // the folder the message dialog's Open folder button opens, when it shows one
public:
    // On the launch after a crash: says the viewer closed unexpectedly, with a button that opens its report's folder.
    void show_crash_notice(const std::filesystem::path& report);
    // graphics_notice.h: asks once per notice whether to reset the graphics settings, after any crash notice.
    void offer_graphics_reset();
private:
    void show_graphics_notice();
    void close_graphics_notice();
    void reset_graphics_preferences(); // every graphics.* preference back to a first run's
    void text(const char* id, const std::string& value);
    void text(Rml::Element* element, const std::string& value);
    // interactive: false leaves the links as plain coloured text (the local chat overlay).
    void linked_text(Rml::Element* element, const std::string& value, bool interactive=true);
    strings::LandmarkNameLookup landmark_names() const;
    strings::LinkNameLookup link_names() const;
    void refresh_pending_links();
    std::vector<std::pair<Rml::ObserverPtr<Rml::Element>,std::string>> pending_links_;
    std::chrono::steady_clock::time_point pending_links_check_{};
    void fill_login(const SavedLogin& login);
    void refresh_login_accounts();
    bool process_session_event(session::Event& event);
    // The login screen (ui_login.cpp). A LoginAccount's avatar and preview name its pictures, empty while not loaded.
    struct LoginAccount { std::string account; LoginCard card; std::string avatar, preview; };
    enum class Parting { none, logout, close };
    LoginCards login_cards_{std::filesystem::path{}}, login_sample_cards_{std::filesystem::path{}};
    std::vector<LoginAccount> login_accounts_;
    std::string login_selected_, login_forget_armed_, login_transit_account_, login_transit_region_;
    bool login_adding_=false, login_retype_=false, login_home_=false, login_page_shown_=false, login_page_live_=false, login_sample_=false;
    bool login_transit_preview_=false, login_transit_home_=false, login_pictures_cleared_=false, login_portrait_saved_=false, close_ready_=false;
    Parting parting_=Parting::none;
    std::chrono::steady_clock::time_point login_intro_settle_until_{}, login_leave_until_{}, login_forget_until_{}, grid_next_fetch_{}, parting_since_{};
    std::unique_ptr<GridStatusFeed> grid_feed_;
    std::optional<GridStatus> grid_status_;
    streaming::Handle<texture::Asset> login_portrait_;
    const LoginAccount* login_account(std::string_view account) const;
    bool login_remembered() const;
    void load_login_accounts();
    void render_login_accounts();
    void sync_login_accounts();
    void select_login_account(const std::string& account);
    void set_login_adding(bool adding);
    void set_login_home(bool home);
    // A place from a SLURL to log in at, in place of Last location or Home: login_place_ as the login's start ("uri:..."),
    // login_place_region_ its region for the button. login_transit_place_: the region the login under way was sent to.
    std::string login_place_,login_place_region_,login_transit_place_;
    void forget_login_account(const std::string& account);
    void focus_login();
    bool login_enter_submits() const;
    void apply_login_page();
    void clear_login_pictures();
    void render_login_transit();
    void render_grid_status();
    void update_login();
    void login_arrived();
    void login_returned(bool rejected);
    bool login_event(Rml::Event& event);
    void set_login_sample(bool sample);
    void set_login_transit_preview(bool preview);
};

}
