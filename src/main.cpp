#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <cstring>
#include "io_counters.h"
#include "runtime_paths.h"
#include "version.h"
#include "crash_report.h"
#include "resource_monitor.h"
#include <windowsx.h>
#include "renderer.h"
#include "hud_controller.h"
#include "renderer_benchmark.h"
#include "world_scene.h"
#include "environment.h"
#include "environment_control.h"
#include "sky_lighting.h"
#include "sky_textures.h"
#include "layer_composites.h"
#include "cloud_field.h"
#include "particle_simulation.h"
#include "particle_textures.h"
#include "session_environment.h"
#include "scene_snapshot.h"
#include "world_replay.h"
#include "avatar_frame.h"
#include "avatar_previews.h"
#include "../tools/avatar_replay_fixture.h"
#include "character_controller.h"
#include "script_camera.h"
#include "sculpt_geometry.h"
#include "asset_disk_cache.h"
#include "asset_streamer.h"
#include "ui.h"
#include "keymap.h"
#include "agent_control.h"
#include "script_link.h"
#include "rlv_parts.h"
#include "rlv_script.h"
#include "agent_settings.h"
#include "test_scenes.h"
#include <format>
#include <psapi.h>
#include <dwmapi.h>
#include "build_ghost.h"
#include "pose_studio.h"
#include "posebox_link.h"
#include "audio.h"
#include "voice.h"
#include "world_sounds.h"
#include "gestures.h"
#include "parcel_music.h"
#include "user_prefs.h"
#include "slurl_handoff.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <numbers>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <locale>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <thread>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <random>

namespace {
using namespace prism;
using Clock = std::chrono::steady_clock;

struct Window {
    HWND handle = nullptr;
    // F11: borderless over the whole monitor; the placement to go back to.
    bool borderless = false;
    WINDOWPLACEMENT restore_placement{sizeof(WINDOWPLACEMENT)};
    // Interactive runs remember size, position, maximized and borderless across launches (tests and benchmarks do not).
    bool remember_placement = false;
    Camera camera;
    CameraSmoothing camera_smoothing;
    CharacterController character;
    ScriptCamera script_camera;
    // For turning scripted cameras off (update_character): the seat last sat on (its prim's id), when the scene was
    // last checked for their prims, and the camera sources seen in the scene.
    SceneId camera_seat=0;
    float camera_check=0;
    std::vector<session::Uuid> camera_seen;
    FreeCamera free_camera;
    HudController hud;
    Renderer* renderer=nullptr;
    rlv::View* rlv=nullptr; // what RLV lets the camera do (rlv_view.h)
    bool free_pressed=false,free_picked=false,free_clipped=false,raw_mouse=false;
    bool free_pick_pending=false;
    struct CameraMotion {LONG x,y;CameraDrag mode;};
    std::vector<CameraMotion> free_pending_motion;
    RECT free_previous_clip{};
    float free_accum_x=0,free_accum_y=0;
    HCURSOR zoom_cursor=nullptr,orbit_cursor=nullptr,pan_cursor=nullptr,buy_cursor=nullptr,create_cursor=nullptr,sit_cursor=nullptr;
    bool seated=false; // the agent sits on something: no sit cursor, as in the reference viewer
    // A click with the Create tool waits a frame for the surface under it.
    bool create_pick_pending=false;
    // The texture picker's eyedropper: when its click was sent to the renderer's pick.
    std::optional<std::chrono::steady_clock::time_point> pipette_pending;
    // Select face: a click's face pick waiting for the next frame, and whether it adds to the faces already picked.
    std::optional<std::chrono::steady_clock::time_point> face_pick_pending;
    bool face_pick_add=false;
    // A right press over the world: when the pick under it waiting for the next frame finds one of the agent's own
    // attachments, its menu opens while the button is still down (released on an option), and the camera does not turn.
    std::optional<std::chrono::steady_clock::time_point> attachment_probe;
    // The avatar menu's Zoom In, waiting for the frame's avatar positions.
    std::optional<session::Uuid> zoom_avatar;
    // Area Search: the row whose object menu is opening (it offers Zoom In), and the object Zoom In was chosen for.
    std::optional<SelectionKey> object_menu_zoom,zoom_object;
    // Build mode: the pending selection click was Shift+click (adds to, or takes from, the objects selected).
    bool select_add=false;
    // The light and probe icons last drawn (Build > Show Lights and Show Probes), the nearest last, and what a click on
    // one does: selects the prim it stands for. False when there is none there.
    struct SourceIcon {float x,y,radius;SceneId id;};
    std::vector<SourceIcon> source_icons;
    std::function<bool(int,int)> pick_source_icon;
    std::optional<POINT> build_click; // where, until what it selected is known
    bool left_pending=false,left_dragging=false;
    int left_x=0,left_y=0;
    // A left press on the world picks what it touches at once, and the touch begins when the pick returns, as the reference
    // viewer grabs on the press; the release ends it, however far the pointer moved on the way.
    struct WorldPress {std::uint64_t serial=0;bool released=false;std::chrono::steady_clock::time_point pressed;};
    std::optional<WorldPress> world_press;std::uint64_t world_press_serial=0;
    // A right press over the world: a drag past four pixels turns the camera; a click opens the object menu on release.
    bool right_pending=false,right_dragging=false,right_raw=false; // right_raw: this drag turns by raw mouse motion
    int right_x=0,right_y=0;
    unsigned width = 1280, height = 720;
    bool minimized = false, resized = false, ui_releasing_mouse = false, test_camera_capture = false;
    std::vector<std::string> opened_urls; // SLURLs from outside (slurl_handoff.h), for the interface
    // Agent control's camera.set: the camera stays where it was put, neither following the avatar nor the free camera's
    // focus, until camera.release or until the person moves the camera.
    bool agent_camera = false;
    std::optional<float> agent_fov; // camera.set's vertical field of view (radians), for as long as it holds the camera
    Ui* ui = nullptr;
    std::function<void()> end_session; // Windows is ending its session (WM_ENDSESSION): log out before the process ends
    // Every key bound to an action (keymap.h); window_proc hands it keys before anything else reads them.
    Keymap keymap;
    Keymap::Handle push_to_talk_key = Keymap::none, vertex_snap_key = Keymap::none;
    // Always run's key went down; the next frame's locomotion input toggles it.
    bool toggle_run_pending = false;
    std::optional<POINT> object_menu_press;
    bool object_menu_right_held=false;
    std::function<std::optional<session::AttachmentItem>(SceneId)> attachment_detach_item;
    std::function<void(SceneId)> inspect_object_commerce;
    bool commerce_highlight=false,build_mode=false;
    build::Editor* editor=nullptr;
    build::LandTool* land=nullptr;DWORD land_press_time=0;POINT land_press{};
    // Pose studio's handles (pose_studio.h), and whether the player's avatar is held in a pose made there (it does not walk then;
    // one poseBOX sends goes along as it walks).
    pose::Gizmo* pose_gizmo=nullptr;
    bool posing=false;
    // Build mode with a HUD object selected: the wheel zooms the HUD out (to a tenth) and back, as the reference viewer does.
    float hud_zoom_target=1,hud_zoom=1;
    // Offers Delete in the object menu for a deletable selection; deletes the selection (Delete key).
    std::function<void(const SelectionKey&)> offer_object_delete;
    std::function<void()> delete_selected;
    // A key pressed (true) or let go outside text entry: plays a gesture bound to it; true when one took it.
    std::function<bool(unsigned,bool)> gesture_key;
    // Build mode: a click on the HUD selects the HUD object under it (or, picking faces, that face). True when it did.
    std::function<bool(int x,int y,bool face,bool add)> select_hud;
    // A right-click on a HUD prim selects it, as a right-click selects a world object, so the menu's Edit edits it.
    std::function<void(SceneId)> select_hud_part;
    // RLV's hold on what is done in the world (rlv_world.h), once it is made; where a click landed on a prim is told to it.
    rlv::WorldActions* rlv_world=nullptr;
    std::function<void(SceneId part,int x,int y)> note_click;
    // The id of a drawn prim, for asking it.
    std::function<session::Uuid(SceneId)> prim_id;
    // What a menu just opened for a prim may not offer goes.
    std::function<void(SceneId part)> limit_object_menu;
    // A right-click that picked no object: opens the land menu when the ray meets the agent's region's ground.
    std::function<void(int x,int y,bool held)> land_menu;
    std::uint64_t world_touch_epoch=0;
    int mouse_x = 0, mouse_y = 0;
    // Push-to-talk: held while the middle mouse button is down.
    bool voice_talk = false;
    // Mouselook (M, set_mouselook): the view from the avatar's head, its left button held, and where the head was last posed.
    bool mouselook = false, mouselook_button = false;
    std::optional<avatar::SelfHead> self_head;
    std::optional<float> pelvis_to_foot; // metres, of the own avatar (RLV's @adjustheight)
    // The own avatar's eyes, in the renderer's space, while it is in the world: what photo mode's lens focuses on by itself.
    std::optional<DirectX::XMFLOAT3> self_eyes;
    // RLV's overlay stops clicks on the world at this point of the view (rlv_vision.h, blocks_touch).
    std::function<bool(int x,int y)> covered;
    // Photo mode's lens: a click in the picture waiting for the frame that finds the surface under it, and the point
    // it found, with what that point stays on (as the free camera's focus does).
    bool photo_focus_pending=false;
    POINT photo_focus_click{};
    std::optional<DirectX::XMFLOAT3> photo_focus_point;
    CameraAnchor photo_focus_anchor{};
    DirectX::XMFLOAT3 photo_focus_origin{};
};

// The selected parcel's edges as low translucent yellow walls standing on the ground, as the previous viewer drew a land
// selection: one along each side of a 4 m square of the parcel that has no square of it beside, following the ground
// metre by metre. Renderer space, the region at `offset` in the scene.
void draw_parcel_outline(std::vector<build::OverlayVertex>& out,const session::ParcelSelection& selection,const world::Terrain& ground,
                         const session::Vec3& offset)
{
    constexpr float wall=.67f,lift=.05f;
    constexpr std::uint32_t base=0x9900ffffu,line=0xe600ffffu,top=0x0000ffffu; // RGBA8, red in the low byte
    const auto vertex=[&](float x,float y,float z,std::uint32_t color) {
        out.push_back({{x+offset[0],z+offset[2],-(y+offset[1])},color});
    };
    const auto height=[&](float x,float y){return ground.height_at(std::min(x,255.9f),std::min(y,255.9f)).value_or(0.f)+lift;};
    const auto quad=[&](float x1,float y1,float z1,float x2,float y2,float z2,float h,std::uint32_t low,std::uint32_t high) {
        vertex(x1,y1,z1,low);vertex(x2,y2,z2,low);vertex(x2,y2,z2+h,high);
        vertex(x1,y1,z1,low);vertex(x2,y2,z2+h,high);vertex(x1,y1,z1+h,high);
    };
    const auto edge=[&](float x1,float y1,float x2,float y2) {
        for(int i=0;i<4;++i) {
            const float ax=x1+(x2-x1)*i/4.f,ay=y1+(y2-y1)*i/4.f,bx=x1+(x2-x1)*(i+1)/4.f,by=y1+(y2-y1)*(i+1)/4.f;
            const float az=height(ax,ay),bz=height(bx,by);
            quad(ax,ay,az,bx,by,bz,wall,base,top);
            quad(ax,ay,az,bx,by,bz,.06f,line,line);
        }
    };
    for(int y=0;y<64;++y) for(int x=0;x<64;++x) {
        if(!selection.covers(x,y))continue;
        const float x0=x*4.f,y0=y*4.f;
        if(!selection.covers(x-1,y))edge(x0,y0,x0,y0+4);
        if(!selection.covers(x+1,y))edge(x0+4,y0,x0+4,y0+4);
        if(!selection.covers(x,y-1))edge(x0,y0,x0+4,y0);
        if(!selection.covers(x,y+1))edge(x0,y0+4,x0+4,y0+4);
    }
}

// Property lines, as the previous viewer drew them (LLViewerParcelOverlay): a 6 cm strip on the ground inside each side of
// a 4 m square that has a line, coloured by who owns that side (public land has none), following the ground metre by
// metre and lying on the water where the ground is under it. With `walls_top`, also its parcel walls
// (ShowParcelBoundaryWalls): every boundary once, translucent yellow from the ground up to that height (or 10 m above
// the ground, if higher), with a solid top edge, so a parcel can be seen from a skybox. Renderer space, the region at `offset`.
void draw_property_lines(std::vector<build::OverlayVertex>& out,const session::ParcelOverlay& overlay,const world::Terrain& ground,
                         const session::Vec3& offset,std::optional<float> water,bool lines,std::optional<float> walls_top)
{
    constexpr float width=.0625f,lift=.03f;
    constexpr std::uint32_t colors[8]{0,0x660000ffu,0x66b7b700u,0x6600ff00u,0x660080ffu,0x66ff0080u,0,0}; // RGBA8, red low
    const auto behind=build::overlay_behind_scene;
    const int grids=overlay.grids;const float extent=grids*4.f;
    const auto height=[&](float x,float y) {
        const float z=ground.height_at(std::clamp(x,0.f,extent-.1f),std::clamp(y,0.f,extent-.1f)).value_or(0.f);
        return (water ? std::max(z,*water) : z)+lift;
    };
    const auto vertex=[&](float x,float y,float z,std::uint32_t color) {out.push_back({{x+offset[0],z+offset[2],-(y+offset[1])},color,{},behind});};
    // From (x,y) 4 m along (dx,dy), `tick` metres wide towards (tx,ty).
    const auto strip=[&](float x,float y,float dx,float dy,float tx,float ty,std::uint32_t color) {
        for(int i=0;i<4;++i) {
            const float ax=x+dx*i,ay=y+dy*i,bx=ax+dx,by=ay+dy;
            const float a=height(ax,ay),b=height(bx,by),c=height(bx+tx,by+ty),d=height(ax+tx,ay+ty);
            vertex(ax,ay,a,color);vertex(bx,by,b,color);vertex(bx+tx,by+ty,c,color);
            vertex(ax,ay,a,color);vertex(bx+tx,by+ty,c,color);vertex(ax+tx,ay+ty,d,color);
        }
    };
    const auto wall=[&](float x,float y,float dx,float dy) {
        constexpr std::uint32_t fill=0x3300ffffu,edge=0xff00ffffu;
        for(int i=0;i<4;++i) {
            const float ax=x+dx*i,ay=y+dy*i,bx=ax+dx,by=ay+dy;
            const float a=height(ax,ay)-lift,b=height(bx,by)-lift,at=std::max(*walls_top,a+10.f),bt=std::max(*walls_top,b+10.f);
            vertex(ax,ay,a,fill);vertex(bx,by,b,fill);vertex(bx,by,bt,fill);
            vertex(ax,ay,a,fill);vertex(bx,by,bt,fill);vertex(ax,ay,at,fill);
            vertex(ax,ay,at-.06f,edge);vertex(bx,by,bt-.06f,edge);vertex(bx,by,bt,edge);
            vertex(ax,ay,at-.06f,edge);vertex(bx,by,bt,edge);vertex(ax,ay,at,edge);
        }
    };
    for(int row=0;row<=grids;++row) for(int col=0;col<=grids;++col) {
        const auto cell=overlay.at(col,row);
        const float left=col*4.f,bottom=row*4.f;
        if(walls_top) {
            if(row<grids && (col==grids || (cell&session::overlay_west_line)))wall(left,bottom,0,1);
            if(col<grids && (row==grids || (cell&session::overlay_south_line)))wall(left,bottom,1,0);
        }
        if(!lines || row==grids || col==grids)continue;
        const auto color=colors[cell&session::overlay_ownership];
        if(!color)continue;
        if(cell&session::overlay_west_line)strip(left,bottom,0,1,width,0,color);
        if(col==grids-1 || (overlay.at(col+1,row)&session::overlay_west_line))strip(left+4,bottom,0,1,-width,0,color);
        if(cell&session::overlay_south_line)strip(left,bottom,1,0,0,width,color);
        if(row==grids-1 || (overlay.at(col,row+1)&session::overlay_south_line))strip(left,bottom+4,1,0,0,-width,color);
    }
}

// The Land tool's Show owners: the ground tinted by who owns each 4 m square, in the property lines' colours. A square is one
// piece where the ground is flat, else a piece to each square metre, split as the ground's own triangles are.
void draw_land_owners(std::vector<build::OverlayVertex>& out,const session::ParcelOverlay& overlay,const world::Terrain& ground,const session::Vec3& offset)
{
    constexpr float lift=.04f;
    constexpr std::uint32_t colors[8]{0,0x4c0000ffu,0x4cb7b700u,0x4c00ff00u,0x4c0080ffu,0x4cff0080u,0,0}; // RGBA8, red low
    const float extent=overlay.grids*4.f;
    for(int row=0;row<overlay.grids;++row) for(int col=0;col<overlay.grids;++col) {
        const auto color=colors[overlay.at(col,row)&session::overlay_ownership];
        if(!color)continue;
        float z[5][5];
        for(int j=0;j<5;++j)for(int i=0;i<5;++i)
            z[j][i]=ground.height_at(std::min(col*4.f+i,extent-1),std::min(row*4.f+j,extent-1)).value_or(0.f)+lift;
        bool flat=true;
        for(int j=0;j<5 && flat;++j)for(int i=0;i<5;++i) {
            const float u=i*.25f,v=j*.25f,plane=u+v<=1 ? z[0][0]+(z[0][4]-z[0][0])*u+(z[4][0]-z[0][0])*v : z[4][4]+(z[4][0]-z[4][4])*(1-u)+(z[0][4]-z[4][4])*(1-v);
            if(std::abs(z[j][i]-plane)>.02f){flat=false;break;}
        }
        const int step=flat ? 4 : 1;
        for(int j=0;j<4;j+=step)for(int i=0;i<4;i+=step) {
            const auto corner=[&](int a,int b){out.push_back({{col*4.f+a+offset[0],z[b][a]+offset[2],-(row*4.f+b+offset[1])},color,{},build::overlay_behind_scene});};
            corner(i,j);corner(i+step,j);corner(i,j+step);corner(i+step,j);corner(i+step,j+step);corner(i,j+step);
        }
    }
}

// Ban lines, as the previous viewer drew them (renderCollisionSegments): walls of NoEntryLines bands (green, with
// passes for sale) round the parcel the agent may not enter, 50 m tall, or 5000 m where it is banned or the region
// blocks flying over; each side fades out as the agent (`agent`, region-local) moves off from it, gone past 8 m.
void draw_ban_lines(std::vector<build::OverlayVertex>& out,const session::BanLines& lines,const world::Terrain& ground,
                    const session::Vec3& offset,const session::Vec3& agent)
{
    const float tall=lines.banned || lines.no_flyover ? 5000.f : 50.f;
    const std::uint32_t rgb=lines.pass ? 0x0f9b3au : 0x3bcfdau; // RGB8, red low
    const auto height=[&](float x,float y){return ground.height_at(std::min(x,255.9f),std::min(y,255.9f)).value_or(0.f);};
    const auto vertex=[&](float x,float y,float z,float along,std::uint32_t color) {
        out.push_back({{x+offset[0],z+offset[2],-(y+offset[1])},color,{along,z},build::overlay_behind_scene|build::overlay_ban_stripes});
    };
    const auto side=[&](float x1,float y1,float x2,float y2) {
        const float px=std::clamp(agent[0],std::min(x1,x2),std::max(x1,x2)),py=std::clamp(agent[1],std::min(y1,y2),std::max(y1,y2));
        const float distance=std::hypot(agent[0]-px,agent[1]-py)+5.f,squared=distance*distance;
        const float alpha=squared<25.f ? .95f : squared>169.f ? 0.f : std::min(.95f,30.f/squared);
        if(alpha<=0.f)return;
        const auto color=rgb|std::uint32_t(alpha*.75f*255.f+.5f)<<24;
        x1+=.1f;y1+=.1f;x2+=.1f;y2+=.1f; // as the previous viewer, off the parcel line
        const float a=height(x1,y1),b=height(x2,y2),u1=x1+y1,u2=x2+y2;
        vertex(x1,y1,a,u1,color);vertex(x2,y2,b,u2,color);vertex(x2,y2,b+tall,u2,color);
        vertex(x1,y1,a,u1,color);vertex(x2,y2,b+tall,u2,color);vertex(x1,y1,a+tall,u1,color);
    };
    for(int y=0;y<64;++y) for(int x=0;x<64;++x) {
        if(!lines.covers(x,y))continue;
        const float x0=x*4.f,y0=y*4.f;
        if(!lines.covers(x-1,y))side(x0,y0,x0,y0+4);
        if(!lines.covers(x+1,y))side(x0+4,y0,x0+4,y0+4);
        if(!lines.covers(x,y-1))side(x0,y0,x0+4,y0);
        if(!lines.covers(x,y+1))side(x0,y0+4,x0+4,y0+4);
    }
}

void dismiss_object_menu(Window& window)
{
    window.object_menu_press.reset();
    window.object_menu_right_held=false;
    // The object being edited stays selected for as long as build mode lasts.
    if(window.renderer && (!window.ui || (!window.ui->object_commerce_open() && !window.ui->build_mode()))) {
        window.renderer->clear_selection();
        window.commerce_highlight=false;
    }
    if(window.ui){window.ui->hide_object_menu();window.ui->hide_land_menu();}
}

void sync_build_mode(Window& window)
{
    const bool on=window.ui && window.ui->build_mode();
    if(std::exchange(window.build_mode,on) && !on && window.renderer && !window.ui->object_commerce_open())
        window.renderer->clear_selection();
}

void finish_object_pick(Window& window)
{
    if(!window.ui || !window.renderer)return;
    if(window.ui->object_commerce_open()) {
        window.commerce_highlight=true;
        return;
    }
    if(std::exchange(window.commerce_highlight,false))window.renderer->clear_selection();
    bool selected=window.renderer->selected_object().root!=0;
    const bool right_held=std::exchange(window.object_menu_right_held,false);
    const auto press=std::exchange(window.object_menu_press,std::nullopt);
    if(press && selected && window.note_click) {
        const auto part=window.renderer->selected_part();window.note_click(part,press->x,press->y);
        // Out of reach, or hands off: no menu, and nothing stays selected.
        if(!window.rlv_world->may_reach(window.prim_id(part))) {
            if(!window.build_mode)window.renderer->clear_selection();
            window.object_menu_zoom.reset();window.ui->hide_object_menu();return;
        }
    }
    const auto zoom=press ? std::exchange(window.object_menu_zoom,std::nullopt) : std::nullopt;
    if(press && !selected && window.land_menu)window.land_menu(press->x,press->y,right_held);
    if(press && selected) {
        const auto id=window.renderer->selected_part();
        const auto item=window.attachment_detach_item ? window.attachment_detach_item(id) : std::nullopt;
        if(item) {
            window.ui->show_object_menu(press->x,press->y,[&window,id,expected=item->id,owner=item->owner] {
                auto live=window.attachment_detach_item ? window.attachment_detach_item(id) : std::nullopt;
                if(live && (live->id!=expected || live->owner!=owner))live.reset();
                return live;
            },right_held);
        } else {
            window.ui->show_object_menu(press->x,press->y,{},right_held);
            window.ui->offer_object_zoom(zoom);
            if(window.offer_object_delete)window.offer_object_delete(window.renderer->selected_object());
            if(window.inspect_object_commerce)window.inspect_object_commerce(id);
        }
        if(window.limit_object_menu)window.limit_object_menu(id);
    }
    window.ui->update_object_menu(selected);
}

bool key_down(int key) {return (GetKeyState(key)&0x8000)!=0;}
// Advances each time the window's messages are pumped (pump_messages): once a frame.
static unsigned pump_serial=0;
// Agent switch debug.avatar_lod_by_distance (avatar::QualityView::by_distance).
static bool avatar_lod_by_distance=true;
// Agent switch debug.avatar_lod_hold (avatar::QualityView::hold_impostors).
static bool avatar_lod_hold=true;
// For performance captures: whether the pump is being timed, whether it is inside the call that
// takes a message from the queue, and the time the window spent on messages the system sent it
// during those calls (hit tests and cursor requests come that way, not through the queue).
static bool pump_timed=false,pump_taking=false;
static double pump_sent_ms=0;
// The render thread (see the frame loop): while it draws a frame, this thread takes the window's
// messages out of the queue without handing them on (take_messages), so the window procedure
// runs only for what the system sends it meanwhile. pump_overlapped is set for that time. Before
// the procedure then handles anything but a hit test or a cursor request, it waits for the frame
// and for the avatar thread (pump_sync): every handler still finds the renderer, the interface
// and the scene at rest, as when one thread did everything.
// pump_layout is set while this thread updates the interface's layout beside the draw, holding the
// interface's frame mutex, which the draw needs before it can finish. A message that arrives then
// comes from a call the layout itself made (focusing a text field places the IME's window, and
// that calls the window procedure before returning), and it must not wait for the frame: the
// frame is waiting for this thread. It froze the viewer when a conversation window finished
// opening (2026-11-14). The interface is this thread's while it holds the mutex, so the handler
// runs at once, as it did when one thread did everything.
static bool pump_overlapped=false,pump_syncing=false,pump_layout=false,pump_took=false,pump_quit=false,camera_cursor_chosen=false;
static unsigned pump_syncs=0;
static HANDLE pump_frame_done=nullptr,pump_avatar_done=nullptr;
// Taken from the queue beside a draw, for the window; handed on by the next pump_messages. Raw
// input is read when it is taken: the system keeps it only until the next message is asked for.
struct TakenMessage {MSG message;RAWINPUT raw;bool has_raw;};
static std::vector<TakenMessage> pump_taken;
// Set while a raw input message taken earlier is handed to the window, with what was read from it (or null).
static bool pump_input_taken=false;
static const RAWINPUT* pump_raw=nullptr;
static double pump_overlap_peek_ms=0;
// Waits on the window's thread for the render thread. No frame takes this long unless the render
// thread is itself waiting on this one, for a message it sent the window; that is let through,
// and handled as it would have been inside a draw on this thread.
void wait_for_frame(HANDLE done)
{
    while(WaitForSingleObject(done,500)==WAIT_TIMEOUT) {
        const bool nested=std::exchange(pump_syncing,true);
        MSG message;PeekMessage(&message,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
        pump_syncing=nested;
    }
}
void pump_sync()
{
    if(!pump_overlapped || pump_syncing || pump_layout)return;
    ++pump_syncs;
    wait_for_frame(pump_frame_done);
    if(pump_avatar_done)WaitForSingleObject(pump_avatar_done,INFINITE);
    pump_overlapped=false;
}
// Takes what is waiting in the queue without handing it to the window: the part of the pump that
// can run beside a frame being drawn. Key messages are translated here, so the character a key
// makes is taken next, before the key after it. Messages for other windows on this thread are
// theirs and go on at once. A paint request is answered here; every frame repaints the window.
// False when the queue was empty.
bool take_messages(HWND window)
{
    MSG message;bool any=false;
    const auto pass_begin=std::chrono::steady_clock::now();
    const auto begin=pump_timed ? pass_begin : std::chrono::steady_clock::time_point{};
    // Raw input first, all that is waiting in one call. Taken a message at a time, each call also had
    // the system make a mouse move if the pointer had moved since the last: eleven in one pass, 12 ms.
    // It comes ahead of the other messages taken with it, so motion within a frame of a button going
    // down or up may fall on the wrong side of it.
    {
        static std::vector<std::byte> buffer(64*sizeof(RAWINPUT));
        for(unsigned round=0;round<16;++round) {
            UINT size=UINT(buffer.size());
            const UINT count=GetRawInputBuffer(reinterpret_cast<PRAWINPUT>(buffer.data()),&size,sizeof(RAWINPUTHEADER));
            if(count==UINT(-1)) {
                if(GetLastError()==ERROR_INSUFFICIENT_BUFFER && buffer.size()<(std::size_t(1)<<20)) {buffer.resize(buffer.size()*2);continue;}
                break; // left for the messages below
            }
            if(!count)break;
            any=true;
            const auto* raw=reinterpret_cast<const RAWINPUT*>(buffer.data());
            for(UINT i=0;i<count;++i) {
                TakenMessage taken{};
                taken.message.hwnd=window;taken.message.message=WM_INPUT;taken.message.wParam=RIM_INPUT;
                taken.has_raw=raw->header.dwSize<=sizeof(RAWINPUT);
                if(taken.has_raw)std::memcpy(&taken.raw,raw,raw->header.dwSize);
                pump_taken.push_back(taken);
                // The next block, each aligned to eight bytes (NEXTRAWINPUTBLOCK, which wants a type this build lacks).
                raw=reinterpret_cast<const RAWINPUT*>(reinterpret_cast<const std::byte*>(raw)+((std::size_t(raw->header.dwSize)+7)&~std::size_t(7)));
            }
        }
    }
    while(PeekMessage(&message,nullptr,0,0,PM_REMOVE)) {
        any=true;
        if(message.message==WM_QUIT) {pump_quit=true;break;}
        if(message.hwnd!=window) {TranslateMessage(&message);DispatchMessage(&message);continue;}
        if(message.message==WM_PAINT) {ValidateRect(window,nullptr);continue;}
        TakenMessage taken{message,{},false};
        if(message.message==WM_INPUT) {
            UINT size=sizeof(taken.raw);
            taken.has_raw=GetRawInputData(reinterpret_cast<HRAWINPUT>(message.lParam),RID_INPUT,&taken.raw,&size,sizeof(RAWINPUTHEADER))==sizeof(taken.raw);
            DefWindowProc(message.hwnd,message.message,message.wParam,message.lParam); // the system's clean-up, as the window would ask for
        } else TranslateMessage(&message);
        pump_taken.push_back(taken);
        // While the pointer moves, each call can make another mouse move, at up to a millisecond
        // apiece on a bad frame (eight in one pass, 10 ms). What is left waits for the next pass.
        if(std::chrono::steady_clock::now()-pass_begin>=std::chrono::milliseconds(2))break;
    }
    if(pump_timed)pump_overlap_peek_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    return any;
}
// Chooses the cursor for where the pointer is. Asking the interface what lies under the pointer
// walks its document, so this is not cheap.
bool choose_camera_cursor(Window& window)
{
    if(window.mouselook) {SetCursor(nullptr);return true;}
    if(window.hud.active()) {SetCursor(LoadCursor(nullptr,IDC_HAND));return true;}
    if(GetForegroundWindow()!=window.handle && !window.test_camera_capture) return false;
    if(window.free_pressed) {SetCursor(window.free_picked || window.free_pick_pending ? nullptr : LoadCursor(nullptr,IDC_NO));return true;}
    if(window.right_dragging) {SetCursor(nullptr);return true;}
    POINT point{};GetCursorPos(&point);ScreenToClient(window.handle,&point);
    if(point.x<0 || point.y<0 || point.x>=int(window.width) || point.y>=int(window.height)) return false;
    if(window.ui && !window.ui->scene_at(point.x,point.y)) {
        SetCursor(reinterpret_cast<HCURSOR>(GetClassLongPtr(window.handle,GCLP_HCURSOR)));return false;
    }
    HCURSOR cursor=LoadCursor(nullptr,IDC_ARROW);
    // Alt camera controls take precedence over HUD and world touch.
    if(window.ui && window.ui->camera_pivot_picking() && !window.mouselook) cursor=window.orbit_cursor;
    else if(key_down(VK_MENU)) {
        const auto mode=camera_drag_mode(key_down(VK_CONTROL),key_down(VK_SHIFT));
        cursor=mode==CameraDrag::pan ? window.pan_cursor : mode==CameraDrag::orbit ? window.orbit_cursor : window.zoom_cursor;
    }
    else if(window.editor && (window.editor->dragging() || window.editor->hovering())) cursor=LoadCursor(nullptr,IDC_SIZEALL);
    else if(window.create_cursor && window.ui && window.ui->build_create_shape()) cursor=window.create_cursor;
    else if(window.renderer && window.width==window.renderer->width() && window.height==window.renderer->height() &&
       window.renderer->hover_hud(point.x,point.y)) {
        if(!window.rlv_world || !window.rlv_world->touch_limited() || window.rlv_world->may_touch(window.prim_id(window.renderer->hovered_hud())))cursor=LoadCursor(nullptr,IDC_HAND);
    }
    else if(window.world_touch_epoch && !window.left_dragging && !window.right_dragging && window.renderer &&
            window.width==window.renderer->width() && window.height==window.renderer->height() &&
            (!window.ui || !window.ui->object_commerce_open())) {
        auto action=window.covered && window.covered(point.x,point.y) ? Renderer::WorldHover::none : window.renderer->hover_world_action(point.x,point.y);
        // No hand over what may not be touched (RLV).
        if(action!=Renderer::WorldHover::none && window.rlv_world && window.rlv_world->any()) {
            const auto& hovered=window.renderer->hovered_world();const auto prim=window.prim_id(hovered.id);
            if(!(action==Renderer::WorldHover::touch ? window.rlv_world->may_touch(prim,hovered.surface.position) :
                 window.rlv_world->may_reach(prim,hovered.surface.position) && (action==Renderer::WorldHover::sit ? window.rlv_world->may_sit() : window.rlv_world->may_buy())))
                action=Renderer::WorldHover::none;
        }
        if (action==Renderer::WorldHover::commerce) cursor=window.buy_cursor;
        else if (action==Renderer::WorldHover::sit) cursor=!window.seated && window.sit_cursor ? window.sit_cursor : LoadCursor(nullptr,IDC_ARROW);
        else if (action==Renderer::WorldHover::touch) cursor=LoadCursor(nullptr,IDC_HAND);
    }
    SetCursor(cursor);return true;
}
// The system asks for the cursor (WM_SETCURSOR) with every mouse move it makes, while a message
// is being taken from the queue. Those requests are not `settled`: they take the last choice made
// and do not ask the interface anything. The move itself follows in the same pump, last, and it
// chooses again for where the pointer came to rest, so the cursor is never more than that behind.
bool update_camera_cursor(Window& window,bool settled=true)
{
    static bool handled=false;static HCURSOR chosen=nullptr;
    if(!settled && camera_cursor_chosen) {if(handled)SetCursor(chosen);return handled;}
    handled=choose_camera_cursor(window);chosen=GetCursor();camera_cursor_chosen=true;
    return handled;
}
void center_camera_mouse(Window& window)
{
    window.mouse_x=int(window.width/2);window.mouse_y=int(window.height/2);
    if(!window.test_camera_capture) {
        POINT point{window.mouse_x,window.mouse_y};ClientToScreen(window.handle,&point);SetCursorPos(point.x,point.y);
    }
}
// Moves the free camera, unless that would take it out of the distances RLV holds it to: it stays where it was then,
// instead of pulling against the limit (rlv_view.h). The avatar moves too, if only its head as it stands, so the camera may
// be a little outside already: what brings it no further out is let through, or it could not even be brought back.
template<class Move> bool move_free_camera(Window& window,Move&& move)
{
    if(!window.rlv || !window.rlv->distance_limited()) {move(window.free_camera);return true;}
    auto moved=window.free_camera;move(moved);
    if(moved.active() && !window.rlv->within(moved.eye()) &&
        !(window.free_camera.active() && window.rlv->excess(moved.eye())<=window.rlv->excess(window.free_camera.eye())+1e-4f))return false;
    window.free_camera=moved;return true;
}
// The camera's zoom, by whatever moves it now.
void zoom_camera(Window& window,float notches)
{
    if(!notches)return;
    if(window.free_camera.active()) {
        if(!window.rlv || window.rlv->focus_allowed())move_free_camera(window,[&](FreeCamera& camera) {camera.zoom(notches);});
        return;
    }
    if(window.rlv && !window.rlv->zoom_allowed(notches))return;
    if(window.script_camera.following())window.script_camera.zoom(notches);
    else if(window.character.active()) {
        if(window.rlv)window.character.settings.distance*=window.rlv->take_rest_zoom();
        window.character.zoom(notches);
    }
}
void camera_mouse_motion(Window& window,LONG dx,LONG dy,CameraDrag mode)
{
    if(!dx && !dy)return;
    if(window.free_pick_pending) {window.free_pending_motion.push_back({dx,dy,mode});return;}
    const float dpi=float(GetDpiForWindow(window.handle))/96.f;
    const auto past_slop=[](float delta,float& moved) {
        const float remaining=std::max(0.f,4.f-moved);
        moved+=std::abs(delta);
        return std::copysign(std::max(0.f,std::abs(delta)-remaining),delta);
    };
    const float x=past_slop(float(dx)/dpi,window.free_accum_x),y=past_slop(float(dy)/dpi,window.free_accum_y);
    if(x || y) {window.agent_camera=false;move_free_camera(window,[&](FreeCamera& camera) {camera.drag(window.camera,x,y,float(window.width)/dpi,mode);});}
}
void camera_cursor_motion(Window& window,POINT cursor,CameraDrag mode)
{
    // Queued cursor messages can predate the last recenter.
    if(!window.test_camera_capture && (!GetCursorPos(&cursor) || !ScreenToClient(window.handle,&cursor)))return;
    const LONG dx=cursor.x-window.mouse_x,dy=cursor.y-window.mouse_y;
    camera_mouse_motion(window,dx,dy,mode);
    if(dx || dy)center_camera_mouse(window);
}
void confine_camera_mouse(Window& window)
{
    RECT bounds{};POINT origin{};
    if(!GetClientRect(window.handle,&bounds) || IsRectEmpty(&bounds) ||
       !ClientToScreen(window.handle,&origin) || !GetClipCursor(&window.free_previous_clip)) return;
    OffsetRect(&bounds,origin.x,origin.y);
    window.free_clipped=ClipCursor(&bounds)!=FALSE;
}
void end_free_drag(Window& window,bool recenter)
{
    if(!recenter && std::exchange(window.free_pick_pending,false)) {
        window.renderer->cancel_camera_focus();window.free_pending_motion.clear();
    }
    if(!window.free_pressed) return;
    window.free_pressed=false;
    if(recenter && window.free_picked) center_camera_mouse(window);
    window.free_picked=false;
    if(window.free_clipped) {ClipCursor(&window.free_previous_clip);window.free_clipped=false;}
    if(GetCapture()==window.handle) ReleaseCapture();
    SetCursor(LoadCursor(nullptr,IDC_ARROW));
}
void finish_camera_pick(Window& window,const Camera& view) {
    if(!window.free_pick_pending)return;
    // The answer may come with a later frame; the drag's motion is kept until it does.
    if(window.renderer->camera_focus_pending())return;
    window.free_pick_pending=false;
    if(const auto hit=window.renderer->take_camera_focus();hit && (!window.rlv || window.rlv->focus_allowed()) && window.free_camera.focus(view,hit->point)) {
        window.agent_camera=false;window.free_camera.track(hit->anchor,hit->origin);
        for(const auto& motion:window.free_pending_motion)camera_mouse_motion(window,motion.x,motion.y,motion.mode);
        if(window.free_pressed) {
            window.free_picked=true;confine_camera_mouse(window);center_camera_mouse(window);
        }
    }
    window.free_pending_motion.clear();
    update_camera_cursor(window);
}
// A compass heading (0 north, 90 east) and an elevation, in degrees, as a Second Life sky's sun rotation.
environment::Quat compass_sun(float heading,float elevation) {
    constexpr float degree=std::numbers::pi_v<float>/180;
    return environment::from_azimuth_altitude((90-heading)*degree,elevation*degree);
}
// A test scene's or view's graphics setting (test_scenes.h), held every frame while the person's own value is still the
// one first seen under it: once they change that setting in Settings it is theirs again.
struct HeldSetting {const AgentSetting* setting;nlohmann::json value;std::optional<nlohmann::json> mine;};
std::vector<HeldSetting> held_settings(const nlohmann::json& values) {
    std::vector<HeldSetting> out;
    for(const auto& [key,value]:values.items()) {
        const auto* setting=agent_setting(key);
        try {if(!setting)throw std::invalid_argument("no such setting");GraphicsSettings trial;setting->set(trial,value);out.push_back({setting,value,{}});}
        catch(const std::exception& error) {std::cerr << "Test scene setting " << key << " ignored: " << error.what() << '\n';}
    }
    return out;
}
void hold_settings(std::vector<HeldSetting>& held,GraphicsSettings& graphics) {
    std::erase_if(held,[&](HeldSetting& h) {
        const auto mine=h.setting->get(graphics);
        if(!h.mine)h.mine=mine;else if(mine!=*h.mine)return true;
        h.setting->set(graphics,h.value);return false;
    });
}
void return_to_avatar(Window& window)
{
    window.agent_camera=false;
    if(window.character.active()) window.free_camera.return_to_avatar(window.camera);
    else window.free_camera.reset();
}
// Camera Controls' pads (Ui::camera_pads) at the reference viewer's key rates: 90 degrees a second around and over, 5 m a
// second across. Orbit and zoom turn the avatar's camera while it follows; a pan leaves it for a free camera looking at
// the point the view centres on, which moving the avatar ends as an Alt-click focus does.
void apply_camera_pads(Window& window,const Ui::CameraPads& pads,float seconds)
{
    if(!pads.any() || !std::isfinite(seconds) || seconds<=0)return;
    seconds=std::min(seconds,.1f);
    constexpr float orbit_rate=std::numbers::pi_v<float>*.5f,pan_rate=5.f,zoom_rate=5.f;
    window.agent_camera=false;
    const bool pan=pads.pan_x || pads.pan_y;
    const bool follow=window.character.active() && !window.free_camera.active() && !window.free_camera.returning();
    const bool focus=!window.rlv || window.rlv->focus_allowed();
    if(follow && (!pan || !focus)) {
        const float sensitivity=window.character.settings.sensitivity;
        window.character.orbit(-pads.orbit_x*orbit_rate*seconds/sensitivity,pads.orbit_y*orbit_rate*seconds/sensitivity);
        if(window.rlv && window.rlv->distance_limited())zoom_camera(window,pads.zoom*zoom_rate*seconds);
        else window.character.zoom(pads.zoom*zoom_rate*seconds);
        return;
    }
    if(!focus)return;
    if(!window.free_camera.active()) {
        end_free_drag(window,false);
        const float distance=window.character.active() ? window.character.settings.distance : 5.f;
        const auto ahead=camera_basis(window.camera).forward;
        const DirectX::XMFLOAT3 point{window.camera.position.x+ahead.x*distance,window.camera.position.y+ahead.y*distance,window.camera.position.z+ahead.z*distance};
        if(!window.free_camera.focus(window.camera,point))return;
    }
    move_free_camera(window,[&](FreeCamera& camera) {
        camera.orbit(pads.orbit_x*orbit_rate*seconds,-pads.orbit_y*orbit_rate*seconds);
        camera.pan(-pads.pan_x*pan_rate*seconds,pads.pan_y*pan_rate*seconds);
        camera.zoom(pads.zoom*zoom_rate*seconds);
    });
}
// Mouselook holds the pointer, hidden, at the middle of the window; raw input turns the view.
void hold_mouselook_cursor(Window& window)
{
    RECT client{};if(!GetClientRect(window.handle,&client) || IsRectEmpty(&client))return;
    POINT middle{(client.left+client.right)/2,(client.top+client.bottom)/2};ClientToScreen(window.handle,&middle);
    const RECT hold{middle.x,middle.y,middle.x+1,middle.y+1};ClipCursor(&hold);
}
void set_mouselook(Window& window,bool on)
{
    if(on && (!window.character.active() || !window.raw_mouse || GetForegroundWindow()!=window.handle))return;
    if(on && window.rlv && !window.rlv->mouselook_allowed())return;
    if(on==window.mouselook)return;
    // The camera's heading in the region (z up): where mouselook starts, and where the camera behind the avatar resumes.
    const float heading=std::atan2(-std::cos(window.camera.yaw),std::sin(window.camera.yaw));
    if(on) {
        end_free_drag(window,false);window.free_camera.reset();window.agent_camera=false;
        window.left_pending=window.left_dragging=window.right_pending=window.right_dragging=false;
        if(GetCapture()==window.handle)ReleaseCapture();
    }
    window.mouselook=on;window.mouselook_button=false;
    window.character.set_mouselook(on,heading);
    if(window.renderer)window.renderer->set_first_person(on);
    window.camera_smoothing.reset();
    if(on)hold_mouselook_cursor(window);
    else {ClipCursor(nullptr);center_camera_mouse(window);}
    update_camera_cursor(window);
}
void update_hud_touch(Window& window,bool online,double now) {
    const bool held=window.hud.active();
    if(online)window.hud.tick(now);else window.hud.release();
    if(held && !window.hud.active() && GetCapture()==window.handle)ReleaseCapture();
}

void toggle_borderless(Window& window) {
    const auto hwnd=window.handle;
    if(!window.borderless) {
        MONITORINFO monitor{sizeof(monitor)};
        window.restore_placement.length=sizeof(WINDOWPLACEMENT);
        if(!GetWindowPlacement(hwnd,&window.restore_placement) || !GetMonitorInfo(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor))return;
        SetWindowLongPtr(hwnd,GWL_STYLE,(GetWindowLongPtr(hwnd,GWL_STYLE)&~WS_OVERLAPPEDWINDOW)|WS_POPUP);
        const auto& area=monitor.rcMonitor;
        SetWindowPos(hwnd,HWND_TOP,area.left,area.top,area.right-area.left,area.bottom-area.top,SWP_FRAMECHANGED|SWP_NOOWNERZORDER);
    } else {
        SetWindowLongPtr(hwnd,GWL_STYLE,(GetWindowLongPtr(hwnd,GWL_STYLE)&~WS_POPUP)|WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd,&window.restore_placement);
        SetWindowPos(hwnd,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
    }
    window.borderless=!window.borderless;
}

// The normal (restored) rectangle, whether it was maximized, and whether it is borderless, under "window".
void save_window_state(Window& window) {
    if(!window.remember_placement || !window.handle)return;
    WINDOWPLACEMENT placement{sizeof(placement)};
    if(window.borderless)placement=window.restore_placement;
    else if(!GetWindowPlacement(window.handle,&placement))return;
    const auto& rect=placement.rcNormalPosition;
    if(rect.right-rect.left<64 || rect.bottom-rect.top<64)return;
    const bool maximized=placement.showCmd==SW_SHOWMAXIMIZED || (placement.showCmd==SW_SHOWMINIMIZED && (placement.flags&WPF_RESTORETOMAXIMIZED));
    UserPrefs::Save("window",{{"left",rect.left},{"top",rect.top},{"right",rect.right},{"bottom",rect.bottom},{"maximized",maximized},{"borderless",window.borderless}});
}

// Where keys act now: global always; world when nothing in the interface has the keyboard; build and mouselook within it;
// inventory while that window is focused or under the mouse.
Keymap::Scopes key_scopes(const Window& window) {
    using Scope=Keymap::Scope;
    Keymap::Scopes live=Keymap::bit(Scope::global);
    if(window.ui && window.ui->inventory_keys())live|=Keymap::bit(Scope::inventory);
    if(window.ui && window.ui->contents_keys())live|=Keymap::bit(Scope::contents);
    if(window.ui && window.ui->keyboard_captured())return live;
    live|=Keymap::bit(Scope::world);
    if(window.ui && window.ui->build_mode())live|=Keymap::bit(Scope::build);
    if(window.mouselook)live|=Keymap::bit(Scope::mouselook);
    return live;
}
// The window's own actions; the interface adds its own (Ui::bind_keys).
void add_window_keys(Window& window) {
    using Scope=Keymap::Scope;using Trigger=Keymap::Trigger;
    window.keymap.add({.id="movement.always_run",.label="Always run",.category="Movement",.fallback={'R',KeyChord::ctrl},.scope=Scope::world},
                      [&window]{window.toggle_run_pending=true;});
    window.keymap.add({.id="camera.mouselook",.label="Mouselook",.category="Camera",.fallback={'M'},.scope=Scope::world},
                      [&window]{set_mouselook(window,!window.mouselook);});
    window.keymap.add({.id="view.full_screen",.label="Full screen",.category="View",.fallback={VK_F11},.scope=Scope::global},
                      [&window]{toggle_borderless(window);save_window_state(window);});
    window.keymap.add({.id="build.delete",.label="Delete object",.category="Build",.fallback={VK_DELETE},.scope=Scope::world,
                       .when=[&window]{return bool(window.delete_selected);}},
                      [&window]{dismiss_object_menu(window);window.delete_selected();});
    // Held: the move tool snaps to vertices (the frame reads it with keymap.down).
    window.vertex_snap_key=window.keymap.add({.id="build.vertex_snap",.label="Vertex snap",.category="Build",.fallback={'V'},.scope=Scope::build,
                                              .trigger=Trigger::hold},[](bool){});
    // Push-to-talk, anywhere in the window. A mouse button is captured so its release outside the window still ends it.
    window.push_to_talk_key=window.keymap.add({.id="voice.push_to_talk",.label="Push to talk",.category="Communication",.fallback={VK_MBUTTON},
                                               .scope=Scope::global,.trigger=Trigger::hold},[&window](bool down) {
        window.voice_talk=down;
        const auto key=window.keymap.chord(window.push_to_talk_key).key;
        if(key!=VK_MBUTTON && key!=VK_XBUTTON1 && key!=VK_XBUTTON2)return;
        if(down) {if(!GetCapture())SetCapture(window.handle);}
        else if(GetCapture()==window.handle && !window.free_pressed && !window.left_dragging && !window.right_pending && !window.right_dragging)ReleaseCapture();
    });
}
// A key polled each frame (movement) is down and no action has it: none took its press, none would take it now.
bool polled_key(const Window& window,int key) {
    if(!(GetAsyncKeyState(key)&0x8000))return false;
    if(window.keymap.taken(std::uint16_t(key)))return false;
    return !window.keymap.claims({std::uint16_t(key),held_modifiers()},key_scopes(window));
}

// A window rectangle (screen coordinates) moved and if need be shrunk to lie wholly inside the work area of the monitor
// it is mostly on, or the nearest one: a saved window from a larger or since removed screen, or the first window on a
// small one, opens whole and clear of the taskbar.
RECT fit_to_work_area(RECT rect) {
    MONITORINFO monitor{sizeof(monitor)};
    if(!GetMonitorInfo(MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST),&monitor))return rect;
    const auto& area=monitor.rcWork;
    const LONG width=std::min(rect.right-rect.left,area.right-area.left),height=std::min(rect.bottom-rect.top,area.bottom-area.top);
    const LONG left=std::clamp(rect.left,area.left,area.right-width),top=std::clamp(rect.top,area.top,area.bottom-height);
    return {left,top,left+width,top+height};
}

// Shows the window where it was last left. False when nothing usable was saved (the caller shows it as usual).
bool restore_window_state(Window& window) {
    const auto saved=UserPrefs::Get<nlohmann::json>("window",nlohmann::json{});
    if(!saved.is_object())return false;
    try {
        RECT rect{saved.at("left").get<LONG>(),saved.at("top").get<LONG>(),saved.at("right").get<LONG>(),saved.at("bottom").get<LONG>()};
        if(rect.right-rect.left<64 || rect.bottom-rect.top<64 || rect.right-rect.left>16384 || rect.bottom-rect.top>16384)return false;
        // Saved in workspace coordinates, which start at the primary monitor's work area; fitted in screen coordinates.
        MONITORINFO primary{sizeof(primary)};
        const POINT origin{};
        const POINT shift=GetMonitorInfo(MonitorFromPoint(origin,MONITOR_DEFAULTTOPRIMARY),&primary) ?
            POINT{primary.rcWork.left-primary.rcMonitor.left,primary.rcWork.top-primary.rcMonitor.top} : POINT{};
        OffsetRect(&rect,shift.x,shift.y);rect=fit_to_work_area(rect);OffsetRect(&rect,-shift.x,-shift.y);
        WINDOWPLACEMENT placement{sizeof(placement)};
        placement.showCmd=saved.value("maximized",false) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        placement.rcNormalPosition=rect;
        if(!SetWindowPlacement(window.handle,&placement))return false;
        if(saved.value("borderless",false))toggle_borderless(window);
        return true;
    } catch(const nlohmann::json::exception&) {return false;}
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    struct Sent {
        std::chrono::steady_clock::time_point begin;bool timed=pump_timed && pump_taking;
        Sent() {if(timed)begin=std::chrono::steady_clock::now();}
        ~Sent() {if(timed)pump_sent_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();}
    } sent;
    // Beside a draw: only a hit test, and a cursor request that takes the last choice, touch nothing the draw uses.
    if(pump_overlapped && message!=WM_NCHITTEST && !(message==WM_SETCURSOR && camera_cursor_chosen))pump_sync();
    auto* window = reinterpret_cast<Window*>(GetWindowLongPtr(hwnd,GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        window = static_cast<Window*>(reinterpret_cast<CREATESTRUCT*>(lparam)->lpCreateParams);
        window->handle = hwnd;
        SetWindowLongPtr(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(window));
    }
    if(window && message==WM_COPYDATA) {
        const auto url=slurl::received(lparam);if(!url)return FALSE;
        window->opened_urls.push_back(*url);
        if(IsIconic(hwnd))ShowWindow(hwnd,SW_RESTORE);
        SetForegroundWindow(hwnd);
        return TRUE;
    }
    const bool cursor_event=message==WM_MOUSEMOVE || message==WM_LBUTTONUP ||
        (message>=WM_KEYFIRST && message<=WM_KEYLAST);
    struct CursorUpdate {Window* window;~CursorUpdate(){if(window)update_camera_cursor(*window);}} cursor_update{cursor_event ? window : nullptr};
    if(window && message==WM_SETCURSOR && LOWORD(lparam)==HTCLIENT && update_camera_cursor(*window,false)) return TRUE;
    if(window && window->world_press && (message==WM_LBUTTONUP || message==WM_KILLFOCUS || message==WM_CANCELMODE))window->world_press->released=true;
    if(window && ((message>=WM_KEYFIRST && message<=WM_KEYLAST) || message==WM_MBUTTONDOWN || message==WM_MBUTTONUP ||
                  message==WM_XBUTTONDOWN || message==WM_XBUTTONUP || message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN ||
                  message==WM_KILLFOCUS || message==WM_CANCELMODE) && window->keymap.message(message,wparam,lparam,key_scopes(*window)))
        return message==WM_XBUTTONDOWN || message==WM_XBUTTONUP ? TRUE : 0;
    // Push-to-talk is a keymap action (add_window_keys); losing focus lets go.
    if(window && (message==WM_KILLFOCUS || message==WM_CANCELMODE))window->voice_talk=false;
    // Mouselook: the mouse turns the view and its left button is the scripts' (CONTROL_ML_LBUTTON); Escape, M again,
    // the wheel turned back or leaving the window ends it.
    if(window && window->mouselook) {
        if(message==WM_KILLFOCUS || message==WM_CANCELMODE || message==WM_CLOSE || message==WM_DESTROY)set_mouselook(*window,false);
        else if(message==WM_INPUT) {
            RAWINPUT input{};UINT size=sizeof(input);bool read=false;
            if(pump_input_taken) {if(pump_raw) {input=*pump_raw;read=true;}}
            else read=GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam),RID_INPUT,&input,&size,sizeof(RAWINPUTHEADER))==sizeof(input);
            if(read && input.header.dwType==RIM_TYPEMOUSE && !(input.data.mouse.usFlags&MOUSE_MOVE_ABSOLUTE))
                window->character.look(float(input.data.mouse.lLastX),float(input.data.mouse.lLastY));
            return pump_input_taken ? 0 : DefWindowProc(hwnd,message,wparam,lparam);
        }
        else if(message==WM_LBUTTONDOWN || message==WM_LBUTTONDBLCLK) {window->mouselook_button=true;return 0;}
        else if(message==WM_LBUTTONUP) {window->mouselook_button=false;return 0;}
        else if(message==WM_MOUSEMOVE || message==WM_RBUTTONDOWN || message==WM_RBUTTONUP || message==WM_RBUTTONDBLCLK)return 0;
        else if(message==WM_MOUSEWHEEL) {if(GET_WHEEL_DELTA_WPARAM(wparam)<0)set_mouselook(*window,false);return 0;}
        else if(message==WM_KEYDOWN && wparam==VK_ESCAPE && !(window->ui && window->ui->keyboard_captured())) {set_mouselook(*window,false);return 0;}
    }
    if(window && (message==WM_RBUTTONUP || message==WM_CAPTURECHANGED))window->object_menu_right_held=false;
    // A drag on a pose handle owns the pointer until the button is released. Escape puts the bones back.
    if(window && window->pose_gizmo && window->pose_gizmo->dragging()) {
        auto& gizmo=*window->pose_gizmo;
        if(message==WM_MOUSEMOVE) {gizmo.move(float(GET_X_LPARAM(lparam)),float(GET_Y_LPARAM(lparam)));return 0;}
        if(message==WM_LBUTTONUP) {gizmo.release();if(GetCapture()==hwnd)ReleaseCapture();return 0;}
        if(message==WM_KEYDOWN && wparam==VK_ESCAPE) {gizmo.cancel();if(GetCapture()==hwnd)ReleaseCapture();return 0;}
        if(message==WM_KEYDOWN && (wparam=='Z' || wparam=='Y') && key_down(VK_CONTROL))return 0; // no undo mid-drag
        if(message==WM_KILLFOCUS || message==WM_CANCELMODE || message==WM_CAPTURECHANGED)gizmo.release();
        if(message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN || message==WM_RBUTTONUP || message==WM_MOUSEWHEEL)return 0;
    }
    if(window && window->pose_gizmo && window->renderer && !window->free_pressed && !window->left_dragging && !window->right_dragging &&
       (message==WM_MOUSEMOVE || message==WM_LBUTTONDOWN)) {
        const int x=GET_X_LPARAM(lparam),y=GET_Y_LPARAM(lparam);
        const bool scene=window->width==window->renderer->width() && window->height==window->renderer->height() &&
            (!window->ui || window->ui->scene_at(x,y));
        if(message==WM_MOUSEMOVE)window->pose_gizmo->move(scene ? float(x) : -1e6f,scene ? float(y) : -1e6f);
        // Alt keeps the camera's drags; a press anywhere but on a handle goes on to the world.
        if(message==WM_LBUTTONDOWN && scene && !key_down(VK_MENU) && GetForegroundWindow()==hwnd && window->pose_gizmo->press(float(x),float(y))) {
            window->left_pending=window->left_dragging=false;
            window->ui_releasing_mouse=true;if(window->ui)window->ui->cancel_input();window->ui_releasing_mouse=false;
            if(GetCapture()!=hwnd)SetCapture(hwnd);
            update_camera_cursor(*window);return 0;
        }
    }
    // The Land tool's drags own the pointer likewise. Escape drops the rectangle, or stops the brush.
    if(window && window->land && window->land->dragging()) {
        auto& land=*window->land;
        if(message==WM_MOUSEMOVE) {land.move(float(GET_X_LPARAM(lparam)),float(GET_Y_LPARAM(lparam)));return 0;}
        if(message==WM_LBUTTONUP) {land.release();if(GetCapture()==hwnd)ReleaseCapture();return 0;}
        if(message==WM_KEYDOWN && wparam==VK_ESCAPE) {land.cancel();if(GetCapture()==hwnd)ReleaseCapture();return 0;}
        if(message==WM_KILLFOCUS || message==WM_CANCELMODE || message==WM_CAPTURECHANGED)land.cancel();
        if(message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN || message==WM_RBUTTONUP || message==WM_MOUSEWHEEL)return 0;
    }
    // A drag on a build handle owns the pointer until the button is released. Escape puts the object back.
    if(window && window->editor && window->editor->dragging()) {
        auto& editor=*window->editor;
        if(message==WM_MOUSEMOVE) {editor.move(float(GET_X_LPARAM(lparam)),float(GET_Y_LPARAM(lparam)));return 0;}
        if(message==WM_LBUTTONUP) {editor.release();if(GetCapture()==hwnd)ReleaseCapture();return 0;}
        if(message==WM_KEYDOWN && wparam==VK_ESCAPE) {editor.cancel();if(GetCapture()==hwnd)ReleaseCapture();return 0;}
        if(message==WM_KILLFOCUS || message==WM_CANCELMODE || message==WM_CAPTURECHANGED)editor.release();
        if(message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN || message==WM_RBUTTONUP || message==WM_MOUSEWHEEL)return 0;
    }
    if(window && (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN)) {
        if(window->ui && (window->ui->object_menu_at(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)) ||
                          window->ui->land_menu_at(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)))) {
            window->ui->message(WM_MOUSEMOVE,wparam,lparam);
            window->ui->message(message,wparam,lparam);
            return 0;
        }
        dismiss_object_menu(*window);
    }
    if(window && (message==WM_KILLFOCUS || message==WM_CANCELMODE || message==WM_SIZE ||
                  (message==WM_KEYDOWN && wparam==VK_ESCAPE)))dismiss_object_menu(*window);
    if(window && window->renderer && (message==WM_KILLFOCUS || message==WM_CANCELMODE))
        window->renderer->cancel_world_touch();
    if(window && window->hud.active() && (message==WM_KILLFOCUS || message==WM_CANCELMODE || message==WM_CLOSE || message==WM_DESTROY ||
       message==WM_SIZE || message==WM_MOVE || (message==WM_CAPTURECHANGED && !window->ui_releasing_mouse)))update_hud_touch(*window,false,0);
    if(window && (message==WM_KILLFOCUS || (message==WM_CAPTURECHANGED && window->free_pressed) || message==WM_CANCELMODE ||
                  message==WM_SIZE || message==WM_MOVE || message==WM_CLOSE || message==WM_DESTROY))
        end_free_drag(*window,false);
    if (window && (message == WM_KILLFOCUS || message == WM_CAPTURECHANGED || message == WM_CANCELMODE)) {
        window->left_pending=window->left_dragging=window->right_pending=window->right_dragging=false;
        if (message != WM_CAPTURECHANGED && GetCapture() == hwnd) ReleaseCapture();
        if (window->ui && !window->ui_releasing_mouse && (message == WM_KILLFOCUS || message == WM_CAPTURECHANGED))
            window->ui->cancel_input();
    }
    if(window && window->hud.active()) {
        if(message==WM_MOUSEMOVE) {window->hud.move(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam));return 0;}
        if(message==WM_LBUTTONUP) {window->hud.release(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam));if(GetCapture()==hwnd)ReleaseCapture();return 0;}
    }
    // While the right button turns the camera, a left click turns the avatar to face where the camera looks.
    if(window && (message==WM_LBUTTONDOWN || message==WM_LBUTTONUP) && (window->right_pending || window->right_dragging)) {
        if(message==WM_LBUTTONDOWN && window->character.active() && (GetCapture()==hwnd || window->test_camera_capture)) {
            window->right_pending=false;window->right_dragging=true;window->character.face_camera();
        }
        return 0;
    }
    if(window && message==WM_LBUTTONDOWN && !key_down(VK_MENU) && window->renderer && !window->free_pressed && !window->left_dragging &&
       window->width==window->renderer->width() && window->height==window->renderer->height() &&
       (GetForegroundWindow()==hwnd || window->test_camera_capture) && (!window->ui || window->ui->scene_at(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)))) {
        const auto now=std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // In build mode a HUD is selected for editing instead of touched.
        if(!(window->ui && window->ui->build_mode()) && window->hud.press(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam),now)) {
            window->left_pending=window->left_dragging=false;
            window->ui_releasing_mouse=true;if(window->ui)window->ui->cancel_input();window->ui_releasing_mouse=false;
            if(GetCapture()!=hwnd)SetCapture(hwnd);return 0;
        }
    }
    // Only for the two messages acted on below: asking the interface what is under a point walks its
    // document, and this ran for every message the window received, raw input and timers included.
    if(window && window->editor && window->renderer && !window->free_pressed && !window->left_dragging && !window->right_dragging &&
       (message==WM_MOUSEMOVE || message==WM_LBUTTONDOWN)) {
        const int x=GET_X_LPARAM(lparam),y=GET_Y_LPARAM(lparam);
        const bool scene=window->width==window->renderer->width() && window->height==window->renderer->height() &&
            (!window->ui || window->ui->scene_at(x,y));
        if(window->land && window->land->active()) {
            if(message==WM_MOUSEMOVE)window->land->move(scene ? float(x) : -1e6f,scene ? float(y) : -1e6f);
            if(message==WM_LBUTTONDOWN && scene && !key_down(VK_MENU) && (GetForegroundWindow()==hwnd || window->test_camera_capture)) {
                const auto time=DWORD(GetMessageTime());
                const bool again=time-window->land_press_time<=GetDoubleClickTime() && std::abs(x-window->land_press.x)<=4 && std::abs(y-window->land_press.y)<=4;
                window->land_press_time=again ? 0 : time;window->land_press={x,y};
                window->ui_releasing_mouse=true;if(window->ui)window->ui->cancel_input();window->ui_releasing_mouse=false;
                window->left_pending=window->left_dragging=false;
                if(window->land->press(float(x),float(y),again) && window->land->dragging() && GetCapture()!=hwnd)SetCapture(hwnd);
                return 0;
            }
        }
        if(message==WM_MOUSEMOVE)window->editor->move(scene ? float(x) : -1e6f,scene ? float(y) : -1e6f);
        if(message==WM_LBUTTONDOWN && scene && !key_down(VK_MENU) && (GetForegroundWindow()==hwnd || window->test_camera_capture) &&
           window->editor->press(float(x),float(y),key_down(VK_SHIFT))) {
            // As in the reference viewer, editing ends the camera's attachment to the object it focused on:
            // the focus stays where it is instead of moving with what is dragged.
            window->free_camera.untrack();
            window->left_pending=window->left_dragging=false;
            window->ui_releasing_mouse=true;if(window->ui)window->ui->cancel_input();window->ui_releasing_mouse=false;
            if(GetCapture()!=hwnd)SetCapture(hwnd);
            update_camera_cursor(*window);return 0;
        }
    }
    if(window && window->free_pressed) {
        if(message==WM_LBUTTONUP) {end_free_drag(*window,true);return 0;}
        if(message==WM_INPUT && window->raw_mouse && !window->test_camera_capture && (window->free_picked || window->free_pick_pending) && GetCapture()==hwnd) {
            RAWINPUT input{};UINT size=sizeof(input);
            bool read=false;
            if(pump_input_taken) {if(pump_raw) {input=*pump_raw;read=true;}}
            else read=GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam),RID_INPUT,&input,&size,sizeof(RAWINPUTHEADER))==sizeof(input);
            if(read && input.header.dwType==RIM_TYPEMOUSE) {
                const auto mode=camera_drag_mode(key_down(VK_CONTROL),key_down(VK_SHIFT));
                const auto& mouse=input.data.mouse;
                if(mouse.usFlags&MOUSE_MOVE_ABSOLUTE) {
                    if(window->free_picked)camera_cursor_motion(*window,{},mode);
                }
                else camera_mouse_motion(*window,mouse.lLastX,mouse.lLastY,mode);
            }
            return pump_input_taken ? 0 : DefWindowProc(hwnd,message,wparam,lparam);
        }
        if(message==WM_MOUSEMOVE) {
            if(window->free_picked && (window->test_camera_capture || (!window->raw_mouse && GetCapture()==hwnd)))
                camera_cursor_motion(*window,{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)},
                    camera_drag_mode((wparam&MK_CONTROL)!=0,(wparam&MK_SHIFT)!=0));
            return 0;
        }
        if(message==WM_RBUTTONDOWN || message==WM_RBUTTONUP) return 0;
    }
    if(window && message==WM_LBUTTONDOWN && key_down(VK_MENU) && window->renderer && !window->left_dragging &&
       (GetForegroundWindow()==hwnd || window->test_camera_capture)) {
        if(window->width!=window->renderer->width() || window->height!=window->renderer->height()) return 0;
        if(window->ui) {
            const bool hover=window->ui->message(WM_MOUSEMOVE,wparam,lparam);
            const bool press=window->ui->message(message,wparam,lparam);
            if(!hover || !press) return 0;
            window->ui_releasing_mouse=true;window->ui->cancel_input();window->ui_releasing_mouse=false;
        }
        window->left_pending=window->left_dragging=false;
        if(window->rlv && !window->rlv->focus_allowed()) return 0;
        if(GetCapture()!=hwnd) SetCapture(hwnd);
        window->free_pressed=window->free_pick_pending=true;window->free_picked=false;
        window->free_accum_x=window->free_accum_y=0;
        window->free_pending_motion.clear();
        window->renderer->queue_camera_focus(GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam));
        update_camera_cursor(*window);return 0;
    }
    if(window && message==WM_KEYDOWN && wparam=='Z' && key_down(VK_CONTROL) && !key_down(VK_SHIFT) && !key_down(VK_MENU) && window->land && window->land->active() &&
       (!window->ui || !window->ui->keyboard_captured())) {
        if(!(lparam&(1<<30)))window->land->undo();
        return 0;
    }
    if(window && window->gesture_key && (message==WM_KEYDOWN || message==WM_SYSKEYDOWN || message==WM_KEYUP || message==WM_SYSKEYUP) &&
       (!window->ui || (!window->ui->keyboard_captured() && !(message==WM_KEYDOWN && window->ui->inventory_hotkey_ready(wparam))))) {
        const bool down=message==WM_KEYDOWN || message==WM_SYSKEYDOWN;
        if(!(down && (lparam&(1<<30))) && window->gesture_key(unsigned(wparam),down) && down)return 0;
    }
    if(window && message==WM_KEYDOWN && wparam==VK_ESCAPE && (!window->ui || !window->ui->keyboard_captured())) {
        end_free_drag(*window,false);return_to_avatar(*window);window->character.behind();
        if(window->ui)window->ui->end_camera_pivot();
    }
    if(window) {
        if(message==WM_LBUTTONDOWN && (GetForegroundWindow()==hwnd || window->test_camera_capture)) {
            if(window->ui) {
                const bool scene_hover=window->ui->message(WM_MOUSEMOVE,wparam,lparam);
                const bool scene_press=window->ui->message(message,wparam,lparam);
                if(!scene_hover || !scene_press) {
                    window->left_pending=window->left_dragging=false;return 0;
                }
            }
            if(GetCapture()!=hwnd)SetCapture(hwnd);
            window->left_pending=true;window->left_dragging=false;
            const int x=GET_X_LPARAM(lparam),y=GET_Y_LPARAM(lparam);window->left_x=x;window->left_y=y;
            // Build mode, the eyedropper, the photo focus and the camera pivot act on the release instead, and touch nothing.
            window->world_press.reset();
            if(window->renderer && window->world_touch_epoch && !key_down(VK_MENU) && window->width==window->renderer->width() && window->height==window->renderer->height() &&
               (!window->ui || (!window->ui->build_mode() && !window->ui->texture_pipette_active() && !(window->ui->photo_aperture()>0) &&
                                !window->ui->camera_pivot_picking() && !window->ui->object_commerce_open() && window->ui->scene_at(x,y)))) {
                if(window->covered && window->covered(x,y))return 0;
                window->renderer->queue_world_touch(x,y);
                window->world_press=Window::WorldPress{++window->world_press_serial,false,std::chrono::steady_clock::now()};
            }
            return 0;
        }
        // A left drag over the world does nothing (the camera turns with the right button), but it keeps the release from
        // acting as a click: a touch already began on the press.
        if(message==WM_MOUSEMOVE && (window->left_pending || window->left_dragging) && (GetCapture()==hwnd || window->test_camera_capture)) {
            const int x=GET_X_LPARAM(lparam),y=GET_Y_LPARAM(lparam);
            if(window->left_dragging || std::abs(x-window->left_x)>=4 || std::abs(y-window->left_y)>=4) {
                if(!window->left_dragging && window->ui) {
                    window->ui_releasing_mouse=true;window->ui->cancel_input();window->ui_releasing_mouse=false;
                }
                window->left_pending=false;window->left_dragging=true;return 0;
            }
        }
        // A right drag turns by raw mouse motion where there is any: the pointer is snapped back to the middle, and reading
        // where it is after a snap counts a fast move twice (the system can still report where it was before the snap).
        if(message==WM_INPUT && window->right_dragging && window->raw_mouse && !window->test_camera_capture && GetCapture()==hwnd) {
            RAWINPUT input{};UINT size=sizeof(input);bool read=false;
            if(pump_input_taken) {if(pump_raw) {input=*pump_raw;read=true;}}
            else read=GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam),RID_INPUT,&input,&size,sizeof(RAWINPUTHEADER))==sizeof(input);
            if(read && input.header.dwType==RIM_TYPEMOUSE && !(input.data.mouse.usFlags&MOUSE_MOVE_ABSOLUTE)) {
                window->right_raw=true;
                const LONG dx=input.data.mouse.lLastX,dy=input.data.mouse.lLastY;
                if(dx || dy) {
                    return_to_avatar(*window);
                    if(window->character.active())window->character.orbit(float(dx),float(dy));
                    else {window->camera.yaw-=dx*.004f;window->camera.pitch=std::clamp(window->camera.pitch-dy*.004f,-1.5f,1.5f);}
                }
            }
            return pump_input_taken ? 0 : DefWindowProc(hwnd,message,wparam,lparam);
        }
        if(message==WM_MOUSEMOVE && window->right_dragging && window->right_raw && !window->test_camera_capture && GetCapture()==hwnd) {
            POINT cursor{};
            if(GetCursorPos(&cursor) && ScreenToClient(hwnd,&cursor) && (cursor.x!=window->mouse_x || cursor.y!=window->mouse_y))center_camera_mouse(*window);
            return 0;
        }
        if(message==WM_MOUSEMOVE && (window->right_pending || window->right_dragging) && (GetCapture()==hwnd || window->test_camera_capture)) {
            int x=GET_X_LPARAM(lparam),y=GET_Y_LPARAM(lparam);
            // Once dragging the pointer is hidden and held at the middle, as an Alt drag holds it; queued moves can
            // predate the last recenter, so the pointer is read as it is now.
            if(window->right_dragging && !window->test_camera_capture) {
                POINT cursor{};if(!GetCursorPos(&cursor) || !ScreenToClient(hwnd,&cursor))return 0;
                x=cursor.x;y=cursor.y;
            }
            const int dx=x-window->right_x,dy=y-window->right_y;
            if(window->right_dragging || std::abs(dx)>=4 || std::abs(dy)>=4) {
                if(!window->right_dragging && window->ui) {
                    window->ui_releasing_mouse=true;window->ui->cancel_input();window->ui_releasing_mouse=false;
                }
                if(!window->right_dragging) {confine_camera_mouse(*window);SetCursor(nullptr);window->right_raw=false;}
                window->right_pending=false;window->right_dragging=true;
                return_to_avatar(*window);
                if(window->character.active())window->character.orbit(float(dx),float(dy));
                else {
                    window->camera.yaw-=dx*.004f;
                    window->camera.pitch=std::clamp(window->camera.pitch-dy*.004f,-1.5f,1.5f);
                }
                if(dx || dy) {center_camera_mouse(*window);x=window->mouse_x;y=window->mouse_y;}
                window->right_x=x;window->right_y=y;return 0;
            }
        }
        // A right click (released where it was pressed) opens the menu for what is under it: a HUD prim, a world object
        // or, with no object, the land.
        if(message==WM_RBUTTONUP && (window->right_pending || window->right_dragging)) {
            const bool click=window->right_pending;const int x=window->right_x,y=window->right_y;
            if(window->right_dragging) {
                if(window->free_clipped && !window->free_pressed) {ClipCursor(&window->free_previous_clip);window->free_clipped=false;}
                SetCursor(LoadCursor(nullptr,IDC_ARROW));
            }
            window->right_pending=window->right_dragging=false;
            window->ui_releasing_mouse=true;if(GetCapture()==hwnd)ReleaseCapture();window->ui_releasing_mouse=false;
            if(click && window->renderer && !window->hud.active() && (!window->ui || !window->ui->object_commerce_open()) &&
               window->width==window->renderer->width() && window->height==window->renderer->height()) {
                if(window->ui)window->ui->forget_linked_part();
                if(const auto hud=window->renderer->pick_hud(x,y)) {
                    if(window->select_hud_part)window->select_hud_part(hud->id);
                    if(window->ui)window->ui->show_object_menu(x,y,[window,id=hud->id] {
                        return window->attachment_detach_item ? window->attachment_detach_item(id) : std::nullopt;
                    });
                    if(window->ui && window->limit_object_menu)window->limit_object_menu(hud->id);
                } else if(!(window->covered && window->covered(x,y))) {
                    // As the previous viewer's "Allow right-click on transparent objects" (on by default).
                    if(!window->pick_source_icon || !window->pick_source_icon(x,y))
                        window->renderer->select_object(x,y,window->renderer->show_transparent() || (window->ui && window->ui->right_click_transparent()));
                    window->object_menu_press=POINT{x,y};window->object_menu_zoom.reset();
                    window->object_menu_right_held=false;
                }
            }
            return 0;
        }
        if(message==WM_LBUTTONUP && (window->left_pending || window->left_dragging)) {
            const bool dragged=window->left_dragging;
            const int x=GET_X_LPARAM(lparam),y=GET_Y_LPARAM(lparam);
            const bool build_click=window->left_pending && window->renderer && window->ui && window->ui->build_mode() && !key_down(VK_MENU) &&
               std::abs(x-window->left_x)<4 && std::abs(y-window->left_y)<4 &&
               window->width==window->renderer->width() && window->height==window->renderer->height() && window->ui->scene_at(x,y);
            const bool covered=window->covered && window->covered(window->left_x,window->left_y);
            const bool pipette_click=!covered && window->left_pending && window->renderer && window->ui && window->ui->texture_pipette_active() && !key_down(VK_MENU) &&
               std::abs(x-window->left_x)<4 && std::abs(y-window->left_y)<4 &&
               window->width==window->renderer->width() && window->height==window->renderer->height() && window->ui->scene_at(x,y);
            // Photo mode with its aperture open: the click puts the focus on what it lands on, and touches nothing.
            const bool focus_click=window->left_pending && window->renderer && window->ui && window->ui->photo_aperture()>0 && !key_down(VK_MENU) &&
               std::abs(x-window->left_x)<4 && std::abs(y-window->left_y)<4 &&
               window->width==window->renderer->width() && window->height==window->renderer->height() && window->ui->scene_at(x,y);
            // Camera Controls' Select pivot: the click is an Alt-click focus without the drag, and touches nothing.
            const bool pivot_click=window->left_pending && window->renderer && window->ui && window->ui->camera_pivot_picking() && !window->mouselook &&
               !key_down(VK_MENU) && std::abs(x-window->left_x)<4 && std::abs(y-window->left_y)<4 &&
               window->width==window->renderer->width() && window->height==window->renderer->height() && window->ui->scene_at(x,y);
            if(pivot_click) {
                if(!window->free_pick_pending && !window->create_pick_pending && !window->photo_focus_pending && !window->renderer->camera_focus_pending()) {
                    end_free_drag(*window,false);window->free_pending_motion.clear();
                    window->renderer->queue_camera_focus(window->left_x,window->left_y);window->free_pick_pending=true;
                    window->ui->end_camera_pivot();
                }
            }
            else if(focus_click) {
                if(!window->free_pick_pending && !window->create_pick_pending && !window->photo_focus_pending && !window->renderer->camera_focus_pending()) {
                    window->renderer->queue_camera_focus(window->left_x,window->left_y);
                    window->photo_focus_pending=true;window->photo_focus_click={window->left_x,window->left_y};
                }
            }
            // The texture picker's eyedropper takes the click: it picks any world face, touchable or not, and touches nothing.
            else if(pipette_click) {
                window->renderer->queue_world_touch(window->left_x,window->left_y,true);window->pipette_pending=std::chrono::steady_clock::now();
            }
            // The Create tool makes its shape where a click lands, once the next frame finds the surface there.
            else if(build_click && !covered && window->ui->build_create_shape()) {
                if(!window->free_pick_pending) {window->renderer->queue_camera_focus(window->left_x,window->left_y);window->create_pick_pending=true;}
            }
            // Select face: the click picks a face (of a world prim, or of the agent's own attachment) for the Texture tab;
            // with Shift it adds that face, or takes it away again.
            else if(build_click && window->select_hud &&
                    window->select_hud(window->left_x,window->left_y,window->ui->build_face_mode(),key_down(VK_SHIFT))) {}
            else if(build_click && covered) {} // RLV's overlay is in the way of the world, not of a HUD
            else if(build_click && window->ui->build_face_mode()) {
                window->renderer->queue_world_touch(window->left_x,window->left_y,true,true);
                window->face_pick_pending=std::chrono::steady_clock::now();window->face_pick_add=key_down(VK_SHIFT);
            }
            // In build mode a click selects what it lands on (or nothing) instead of touching it: what is seen, so invisible
            // prims and reflection probes too while Show Transparent draws them.
            else if(build_click){window->select_add=key_down(VK_SHIFT);window->build_click=POINT{window->left_x,window->left_y};
                if(!window->pick_source_icon || !window->pick_source_icon(window->left_x,window->left_y))window->renderer->select_object(window->left_x,window->left_y,window->renderer->show_transparent());}
            window->left_pending=window->left_dragging=false;
            window->ui_releasing_mouse=true;if(GetCapture()==hwnd)ReleaseCapture();window->ui_releasing_mouse=false;
            if(dragged)return 0;
        }
    }
    if(window && message==WM_MOUSEWHEEL && GetForegroundWindow()==hwnd) {
        POINT point{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)};ScreenToClient(hwnd,&point);
        if(!window->ui || window->ui->scene_at(point.x,point.y,true)) {
            const float notches=float(GET_WHEEL_DELTA_WPARAM(wparam))/WHEEL_DELTA;
            if(window->editor && window->editor->on_hud()) window->hud_zoom_target=std::clamp(window->hud_zoom_target*std::pow(.8f,-notches),.1f,1.f);
            else {
                window->agent_camera=false;zoom_camera(*window,notches);
            }
            return 0;
        }
        window->ui->message(WM_MOUSEMOVE,0,MAKELPARAM(point.x,point.y));
    }
    if (window && window->ui) {
        if (message == WM_DPICHANGED) {
            window->ui->message(message,wparam,lparam);
            const auto* rect = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(hwnd,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
            message == WM_MOUSELEAVE || (message >= WM_IME_STARTCOMPOSITION && message <= WM_IME_KEYLAST) ||
            message == WM_IME_CHAR || message == WM_IME_REQUEST) {
            if (message == WM_RBUTTONDOWN) window->ui->message(WM_MOUSEMOVE,wparam,lparam);
            window->ui_releasing_mouse = message == WM_LBUTTONUP;
            const bool propagate = window->ui->message(message,wparam,lparam);
            window->ui_releasing_mouse = false;
            if (!propagate) return 0;
        }
    }
    if (window) switch (message) {
        case WM_SYSCOMMAND: if((wparam&0xfff0)==SC_KEYMENU) return 0;break;
        case WM_CLOSE:
            // Online with a remembered account: one more frame is drawn for its login card, then the loop closes the window.
            if (window->ui && !window->minimized && window->ui->request_close()) return 0;
            save_window_state(*window); PostQuitMessage(0); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        case WM_ENDSESSION:
            // Shutdown, restart or sign-out: the process ends once this returns, with no frame loop to close the session.
            // As the previous viewer does, it logs out first, so the grid does not keep the avatar online.
            if (wparam) {save_window_state(*window);if (window->end_session) window->end_session();}
            return 0;
        case WM_SIZE:
            window->minimized = wparam == SIZE_MINIMIZED;
            if (!window->minimized && LOWORD(lparam) && HIWORD(lparam)) {
                window->width = LOWORD(lparam); window->height = HIWORD(lparam); window->resized = true;
            }
            return 0;
        case WM_RBUTTONDOWN:
            // Placing a new object (the Create tool's ghost): a right click puts the tool away instead.
            if(window->ui && window->ui->build_mode() && window->ui->build_create_shape()) {window->ui->use_edit_tool();return 0;}
            // Over the world: a drag turns the camera, a click opens the object menu on release (WM_RBUTTONUP above).
            if(!window->hud.active() && !window->left_pending && !window->left_dragging &&
               (GetForegroundWindow()==hwnd || window->test_camera_capture)) {
                if(GetCapture()!=hwnd)SetCapture(hwnd);
                window->right_pending=true;window->right_dragging=false;
                window->right_x=GET_X_LPARAM(lparam);window->right_y=GET_Y_LPARAM(lparam);
                // The agent's own attachments open their menu on the press, to be released on an option: a HUD prim at
                // once, an attachment in the world once the next frame's pick finds it (the frame loop, attachment_probe).
                if(window->renderer && window->ui && !window->ui->object_commerce_open() &&
                   window->width==window->renderer->width() && window->height==window->renderer->height()) {
                    const int x=window->right_x,y=window->right_y;
                    if(const auto hud=window->renderer->pick_hud(x,y)) {
                        window->right_pending=false;
                        window->ui_releasing_mouse=true;if(GetCapture()==hwnd)ReleaseCapture();window->ui_releasing_mouse=false;
                        if(window->select_hud_part)window->select_hud_part(hud->id);
                        window->ui->show_object_menu(x,y,[window,id=hud->id] {
                            return window->attachment_detach_item ? window->attachment_detach_item(id) : std::nullopt;
                        },true);
                    } else if(!window->pipette_pending && !window->face_pick_pending && !(window->covered && window->covered(x,y))) {
                        window->renderer->queue_world_touch(x,y,true,true);window->attachment_probe=std::chrono::steady_clock::now();
                    }
                }
            }
            return 0;
    }
    if(message==WM_INPUT && pump_input_taken)return 0; // cleaned up when it was taken
    return DefWindowProc(hwnd,message,wparam,lparam);
}

void check(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
template<class T> T number(std::string_view text) {
    T value{}; const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
    check(result.ec==std::errc{} && result.ptr==text.data()+text.size(),"invalid numeric argument");
    return value;
}
template<std::size_t N> std::string json_counts(const std::array<std::uint64_t,N>& values) {
    std::string result="[";
    for (std::size_t i=0;i<N;++i) { if (i) result+=','; result+=std::to_string(values[i]); }
    result+=']'; return result;
}
Camera local_camera(const std::array<float,6>& value) {
    for (float x:value) check(std::isfinite(x) && std::abs(x)<=65536.f,"invalid camera argument");
    const float x=value[3], y=value[4], z=value[5], length=std::sqrt(x*x+y*y+z*z);
    check(std::isfinite(length) && length>.001f && length<2.f,"invalid camera direction");
    return Camera{{value[0],value[2],-value[1]},std::atan2(x,-y),std::asin(std::clamp(z/length,-1.f,1.f))};
}

// Window messages dispatched by the last pump_messages, for performance captures. While one is
// recording (pump_timed) each dispatch is timed, and the longest is kept with its message number.
static unsigned pumped_messages=0,pump_slowest_message=0,pump_moves=0,pump_inputs=0;
// Time spent taking messages from the queue (which is also when the system calls the window with
// the messages it sends, such as cursor requests) and time spent handing queued ones to the window.
static double pump_slowest_ms=0,pump_peek_ms=0,pump_dispatch_ms=0;
// A mouse that reports a thousand times a second puts ten moves in a frame, and each one handed
// to the window asks the interface what is under the pointer, which walks its document. Only the
// newest move matters: where the pointer is. It is held back while more moves and raw input
// arrive (raw input carries the camera's own motion and is handed on at once) and handed on
// before anything else, so a click or a key still follows the move that put the pointer there.
//
// Taking a move from the queue is itself the larger cost: the system makes a mouse move when a
// message is asked for and the pointer has moved, and making one takes about 0.4 ms in a live
// session, most of it inside the call. Asking for every message but mouse moves does not avoid
// that. It was tried (2026-11-13): the system then does the pointer's work again on each call
// and never hands the move over, and a pump with twenty raw inputs waiting took 5 ms.
bool pump_messages()
{
    MSG message;pumped_messages=0;++pump_serial;pump_slowest_ms=pump_peek_ms=pump_dispatch_ms=pump_sent_ms=0;pump_slowest_message=pump_moves=pump_inputs=0;
    MSG move{};bool holding=false;
    const auto dispatch=[&](const MSG& item) {
        if(!pump_timed) {DispatchMessage(&item);return;}
        const auto begin=std::chrono::steady_clock::now();
        DispatchMessage(&item);
        const double took=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        pump_dispatch_ms+=took;
        if(took>pump_slowest_ms) {pump_slowest_ms=took;pump_slowest_message=item.message;}
    };
    const auto release=[&] {if(holding) {holding=false;dispatch(move);}};
    const auto peek=[&] {return PeekMessage(&message,nullptr,0,0,PM_REMOVE)!=FALSE;};
    const auto take=[&] {
        if(!pump_timed)return peek();
        const auto begin=std::chrono::steady_clock::now();
        pump_taking=true;const bool found=peek();pump_taking=false;
        pump_peek_ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        return found;
    };
    const auto hand=[&](MSG& item,bool translate) {
        ++pumped_messages;pump_moves+=item.message==WM_MOUSEMOVE;pump_inputs+=item.message==WM_INPUT;
        if(item.message==WM_MOUSEMOVE) {
            if(holding && move.hwnd!=item.hwnd)release();
            move=item;holding=true;return;
        }
        if(item.message!=WM_INPUT)release();
        if(translate)TranslateMessage(&item);
        dispatch(item);
    };
    // What was taken beside the last draw comes first, in the order it was taken. It stands for this
    // pump: the queue was emptied then, and asking again would have the system make another mouse move.
    for(std::size_t i=0;i<pump_taken.size();++i) {
        MSG item=pump_taken[i].message;
        pump_input_taken=item.message==WM_INPUT;pump_raw=pump_taken[i].has_raw ? &pump_taken[i].raw : nullptr;
        hand(item,false);
    }
    pump_input_taken=false;pump_raw=nullptr;pump_taken.clear();
    const bool taken=std::exchange(pump_took,false);
    if(std::exchange(pump_quit,false)) {release();return false;}
    if(!taken)while (take()) {
        if (message.message == WM_QUIT) return false;
        hand(message,true);
    }
    release();
    return true;
}

void move_camera(Window& window, float delta)
{
    if(window.character.active())return;
    if (GetForegroundWindow() != window.handle || (window.ui && window.ui->keyboard_captured())) return;
    auto down = [&window](int key) { return polled_key(window,key); };
    if (down(VK_CONTROL)) return; // Ctrl+key is a shortcut, never camera movement.
    // E over the inventory is its own key (open or close a folder), not up.
    const bool inventory_key=window.ui && window.ui->inventory_hotkey_ready('E');
    const auto& camera = window.camera;
    using namespace DirectX;
    const XMVECTOR forward = XMVectorSet(std::sin(camera.yaw)*std::cos(camera.pitch),std::sin(camera.pitch),
                                        std::cos(camera.yaw)*std::cos(camera.pitch),0);
    const XMVECTOR right = XMVectorSet(-std::cos(camera.yaw),0,std::sin(camera.yaw),0);
    XMVECTOR movement = forward * float(int(down('W'))-int(down('S'))) + right * float(int(down('D'))-int(down('A'))) +
                        XMVectorSet(0,float(int(down('E') && !inventory_key)-int(down('Q'))),0,0);
    if (XMVectorGetX(XMVector3LengthSq(movement)) > 0.f) {
        window.free_camera.reset();window.agent_camera=false;
        movement = XMVector3Normalize(movement) * (delta * (down(VK_SHIFT) ? 21.f : 7.f));
        XMStoreFloat3(&window.camera.position, XMLoadFloat3(&window.camera.position) + movement);
    }
}
}

namespace {
// One task at a time beside the calling thread. wait() returns when the task has finished and
// rethrows whatever it threw. Destroy it before anything its tasks refer to.
class FrameWorker {
public:
    explicit FrameWorker(const char* name):thread_([this,name]{counters::name_thread(name);run();}) {}
    ~FrameWorker() {
        {std::lock_guard lock(mutex_);closing_=true;}
        changed_.notify_all();
    }
    FrameWorker(const FrameWorker&)=delete;
    FrameWorker& operator=(const FrameWorker&)=delete;
    void start(std::function<void()> task) {
        {std::lock_guard lock(mutex_);task_=std::move(task);busy_=true;ResetEvent(done_.handle);}
        changed_.notify_all();
    }
    // Signalled while no task is running: for waiting beside window messages. wait() still collects the task's error.
    HANDLE done() const {return done_.handle;}
    void wait() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock,[&]{return !busy_;});
        if(error_)std::rethrow_exception(std::exchange(error_,nullptr));
    }
private:
    void run() {
        std::unique_lock lock(mutex_);
        for(;;) {
            changed_.wait(lock,[&]{return closing_ || task_;});
            if(!task_)return; // closing, nothing left to run
            auto task=std::exchange(task_,nullptr);
            lock.unlock();
            std::exception_ptr error;
            try {task();} catch(...) {error=std::current_exception();}
            lock.lock();
            error_=error;busy_=false;SetEvent(done_.handle);changed_.notify_all();
        }
    }
    struct Event {
        HANDLE handle=CreateEventW(nullptr,TRUE,TRUE,nullptr);
        ~Event() {if(handle)CloseHandle(handle);}
    } done_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::function<void()> task_;
    std::exception_ptr error_;
    bool busy_=false,closing_=false;
    std::jthread thread_; // last: joined first, before the state it uses goes away
};
}

// Prism is a windowed program (no console). Started by a pipe or into a file (the agent tools, a redirect), its output
// goes there; started any other way (Explorer, a shortcut, a batch file's console), to prism.log in the logs folder,
// the last run's kept as prism.previous.log, as the official viewer keeps SecondLife.log. A second viewer, finding
// prism.log in use, writes prism-<pid>.log. True when the output went to a log file of its own.
bool open_output_log() {
    const auto out=GetStdHandle(STD_OUTPUT_HANDLE);
    if(out && out!=INVALID_HANDLE_VALUE && (GetFileType(out)==FILE_TYPE_PIPE || GetFileType(out)==FILE_TYPE_DISK)) return false;
    std::error_code error;const auto folder=prism::log_directory();std::filesystem::create_directories(folder,error);
    auto path=folder/L"prism.log";
    if(std::filesystem::exists(path,error)) {
        std::filesystem::rename(path,folder/L"prism.previous.log",error);
        if(error) path=folder/(L"prism-"+std::to_wstring(GetCurrentProcessId())+L".log");
    }
    // Emptied, then both streams append to it, so neither writes over the other.
    {std::ofstream empty(path,std::ios::binary|std::ios::trunc);if(!empty) return false;}
    // Shared: _wfreopen_s opens a file for one stream alone, so stderr was refused and left closed, and the first line
    // written to it ended the process through the C runtime's invalid argument check.
#pragma warning(suppress:4996)
    if(!_wfreopen(path.c_str(),L"a",stdout)) return false;
#pragma warning(suppress:4996)
    if(!_wfreopen(path.c_str(),L"a",stderr)) return true;
    // One file, written in order: both streams unbuffered past each line the code ends with std::endl or a flush.
    setvbuf(stdout,nullptr,_IONBF,0);setvbuf(stderr,nullptr,_IONBF,0);
    return true;
}

int main(int argc, char** argv)
{
    counters::name_thread("Application");
    // A link opened while a viewer runs goes to that viewer, before this process touches the log or anything else. One
    // Prism does not open (another grid's) does nothing at all.
    const auto opened_url=slurl::command_line_url(argc,argv);
    if(slurl::started_for_url(argc,argv) && (!opened_url || slurl::send_to_running_viewer(*opened_url)))return 0;
    crash::install();
    const bool output_logged=open_output_log();
    try {
        Audio audio;
        ParcelMusic parcel_music(audio.ready());
        if (audio.ready() && !audio.load(UiSound::typing, PRISM_TYPING_SOUND))
            std::cerr << "Could not load typing sound.\n";
        if (audio.ready() && !audio.load_click(PRISM_UI_CLICK))
            std::cerr << "Could not load UI click sound.\n";
        const auto sound_dir = std::filesystem::path(PRISM_UI_CLICK).parent_path();
        for (const auto& [sound, filename] : {
            std::pair{UiSound::window_open, "be704bcf-675c-0ee0-9178-1cd04db347e9.wav"},
            std::pair{UiSound::window_close, "9b19d313-5247-4f80-944e-8ce8244eab1b.wav"},
            std::pair{UiSound::dm_new, "56dad84d-f292-4dae-bea5-5295cfea3546.wav"},
            std::pair{UiSound::dm_reply, "c4db972c-3828-4f3d-98ea-26bd5f989e9d.wav"},
            std::pair{UiSound::dm_send, "dae9e30e-8719-4431-bc3c-9cdfcb2bc879.wav"}})
            // The reply cue was recorded 12 dB below the new conversation's, too quiet to notice.
            if (audio.ready() && !audio.load(sound, sound_dir / filename, sound == UiSound::dm_reply ? 4.f : 1.f))
                std::cerr << "Could not load UI sound: " << filename << '\n';
        if (audio.ready() && !audio.load(UiSound::flying, PRISM_FLYING_SOUND))
            std::cerr << "Could not load flying sound.\n";
        bool vsync = true, fixed_tick = false, permit_tearing = true, background = false;
        bool no_ui = false, no_blur = false, hidden = false, indexed_indirect = false, direct_renderer = false;
        bool default_settings = false; // --default-settings: a first run's settings, and nothing saved (for reproducing a tester's)
        bool agent_control_on = false; // --agent-control: the pipe of doc/mcp-server.md, open from the start
        bool no_activate = false; // --no-activate (the MCP bridge's launches): the keyboard stays where it was
        bool occlusion=true,shadow_benchmark=false,page_bound_indirect=false,cpu_visibility=false;
        bool cpu_skin_palettes=false,cpu_pose_palettes=false;
        auto shadow_mode=shadows::Mode::on;
        bool light_culling=true,probe_shadow_reuse=true,shading_benchmark=false,occlusion_always=false;unsigned probe_benchmark=0;std::string shading_off;
        // Seconds between refreshes of static reflection probes while the scene or its lighting keeps changing.
        float probe_refresh_hold=10;
        // Milliseconds between scene membership batches, in place of the setting; for comparisons.
        std::optional<float> scene_batch_override;
        bool automatic_exposure=true;
        bool ui_style_sample = false, fps_hud = false, evidence_images = true;
        bool shader_reload = !prism::packaged();  // development builds rebuild and swap in edited shaders (shader_reload.h)
        unsigned frame_limit = 0;
        std::optional<unsigned> record_seconds;
        unsigned requested_width=1280, requested_height=720;bool view_size_given=false;
        unsigned avatar_workers=avatar::automatic_workers;
        unsigned avatar_copies=0;
        bool avatar_alternate=false;
        bool timed_replay=false;
        std::optional<double> replay_time;
        std::optional<Camera> requested_camera;
        std::optional<bool> adaptive_streaming;
        std::optional<bool> texture_compression;
        // Evaluate and publish the next frame's avatar poses on a second thread while the current
        // frame is drawn from a snapshot of the scene. Default: live sessions only, to keep
        // bounded replays frame-for-frame deterministic.
        std::optional<bool> overlap_avatars_option;
        // Draw each frame on a render thread, beside the window's messages and the particles (see the frame loop).
        std::optional<bool> render_thread_option;
        bool render_overlap=false; // whether this frame is; set as each frame begins
        // With the render thread: update the scene and publish avatar content for the next frame beside the draw.
        std::optional<bool> scene_ahead_option;
        // Benchmark overrides for settings the UI otherwise owns.
        std::optional<unsigned> max_full_avatars_override;std::optional<bool> temporal_aa_override,ambient_occlusion_override,screen_gi_override,screen_reflections_override;std::optional<std::optional<lighting::Preset>> time_of_day_override;std::shared_ptr<const environment::RegionEnvironment> environment_reply;std::optional<float> day_position_override,resolution_scale_override,fog_density_override,fog_start_override,projector_shadows_override;std::optional<bool> physical_sky_override;std::optional<bool> planar_reflections_override;bool wake_test=false;std::optional<float> water_height_override;bool exact_transparency=true,transparency_cover=true,show_transparent=false;bool frame_generation_override=false,dlss_override=false,no_hdr_override=false;std::optional<float> frame_generator_override;
        // --environment-local: a sky, water or day from a file, drawn as the person's own environment (environment_control.h).
        std::optional<environment::Layer> environment_local;
        std::optional<std::filesystem::path> environment_edit; // --environment-edit: a settings file opened in the environment editor
        // Clouds for this run (--clouds, --cloud-quality, and each slider of the Clouds page by its id).
        std::optional<CloudMode> clouds_override;std::optional<CloudQuality> cloud_quality_override;std::vector<std::pair<float CloudSettings::*,float>> cloud_value_overrides;
        std::optional<RezStyle> rez_override; // --rez: the rez effect's style for this run
        // Turns the camera at this many degrees a second of simulated time, for checking what follows the view offline.
        float camera_turn_rate=0;
        std::filesystem::path performance_root;
        double performance_seconds=15.;
        unsigned performance_warmup=0;
        std::filesystem::path capture, metrics, world_replay, world_record, mesh_evidence, asset_bundle, asset_diagnostics;
        // --test-scene: a test scene (test_scenes.h) as the offline replay, with the interface; --test-view: where to open it.
        std::optional<test_scenes::Scene> test_scene;std::string test_view;
        // --rlv-script: commands run through the RLV engine in a test scene, what came of them printed, and the viewer ends
        // (rlv_script.h). --rlv-log: a session's commands and their results go to the log.
        std::filesystem::path rlv_script;bool rlv_log=false;
        // --set key=value: a Graphics setting for this run by its agent control key (agent_settings.h), held as agent overrides are.
        std::vector<std::pair<const AgentSetting*,nlohmann::json>> command_settings;
        std::optional<float> fixed_fov; // --fov: the camera's vertical field of view, degrees
        std::optional<float> view_fov; // the test view's lens, degrees, until another view is chosen
        std::vector<HeldSetting> scene_held,view_held; // the test scene's settings, and its view's
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "-url" || arg == "--url") break; // last, and what follows it is ignored (slurl_handoff.h)
            else if (arg == "--no-vsync") vsync = false;
            else if (arg == "--no-tearing") permit_tearing = false;
            else if (arg == "--indexed-indirect") indexed_indirect = true;
            else if (arg == "--cpu-visibility") cpu_visibility=true;
            else if (arg == "--cpu-skin-palettes") cpu_skin_palettes=true;
            else if (arg == "--cpu-pose-palettes") cpu_pose_palettes=true;
            else if (arg == "--page-bound-indirect") page_bound_indirect=true;
            else if (arg == "--direct") direct_renderer = true;
            else if (arg == "--agent-control") agent_control_on = true;
            else if (arg == "--no-activate") no_activate = true;
            else if (arg == "--no-shader-reload") shader_reload = false;
            else if (arg == "--no-shadows") shadow_mode=shadows::Mode::off;
            else if (arg == "--fixed-exposure") automatic_exposure=false;
            else if (arg == "--no-light-culling") light_culling=false;
            else if (arg == "--no-probe-shadow-reuse") probe_shadow_reuse=false;
            else if (arg == "--probe-refresh-hold" && i+1 < argc) {
                // Zero refreshes static probes on every change, as before the hold existed; for comparisons.
                probe_refresh_hold=number<float>(argv[++i]);
                check(probe_refresh_hold>=0 && probe_refresh_hold<=600,"--probe-refresh-hold expects 0 to 600 seconds");
            }
            else if (arg == "--scene-batch" && i+1 < argc) {
                scene_batch_override=number<float>(argv[++i]);
                check(*scene_batch_override>=0 && *scene_batch_override<=1000,"--scene-batch expects 0 to 1000 milliseconds");
            }
            else if (arg == "--no-evidence-image") evidence_images=false;
            else if (arg == "--shadow-depth-only") shadow_mode=shadows::Mode::depth_only;
            else if (arg == "--shadow-benchmark") shadow_benchmark=true;
            // The same scene lit and drawn as the viewer draws a busy region; add --environment-reply for a region's sky.
            else if (arg == "--shading-benchmark") {shadow_benchmark=shading_benchmark=true;probe_benchmark=6;}
            else if (arg == "--shading-off" && i+1 < argc) shading_off=argv[++i];
            // The same fixture as a still region with this many static reflection probes (1 to 15).
            else if (arg == "--probe-benchmark" && i+1 < argc) {
                shadow_benchmark=true;probe_benchmark=number<unsigned>(argv[++i]);
                check(probe_benchmark>=1 && probe_benchmark<=15,"--probe-benchmark expects 1 to 15 probes");
            }
            else if (arg == "--no-occlusion") occlusion = false;
            // Occlusion culling on every frame, as before it could rest where it hides nothing; for comparisons.
            else if (arg == "--occlusion-always") occlusion_always = true;
            else if (arg == "--background") background = true;
            else if (arg == "--default-settings") default_settings = true;
            else if (arg == "--no-ui") no_ui = true;
            else if (arg == "--no-blur") no_blur = true;
            else if (arg == "--ui-style-sample") ui_style_sample = true;
            else if (arg == "--fps-hud") fps_hud = true;
            else if (arg == "--fixed-tick") fixed_tick = true;
            else if (arg == "--hidden") hidden = true;
            else if (arg == "--adaptive-streaming") adaptive_streaming=true;
            else if (arg == "--no-adaptive-streaming") adaptive_streaming=false;
            else if (arg == "--texture-compression") texture_compression=true;
            else if (arg == "--no-texture-compression") texture_compression=false;
            else if (arg == "--max-full-avatars" && i+1 < argc) max_full_avatars_override=number<unsigned>(argv[++i]);
            else if (arg == "--taa") temporal_aa_override=true;
            else if (arg == "--frame-generation") frame_generation_override=true;
            else if (arg == "--dlss") dlss_override=true;
            else if (arg == "--no-hdr") no_hdr_override=true;
            else if (arg == "--frame-generator" && i+1 < argc) {
                frame_generator_override=number<float>(argv[++i]);
                check(std::ranges::contains(frame_generator_choices,*frame_generator_override),"--frame-generator expects 0 (AMD FSR) or 2, 3, 4 or 6 (NVIDIA DLSS)");
            }
            else if (arg == "--show-transparent") show_transparent=true;
            else if (arg == "--resolution-scale" && i+1 < argc) {
                resolution_scale_override=number<float>(argv[++i]);
                check(*resolution_scale_override>=.5f && *resolution_scale_override<=1,"--resolution-scale expects a share of the window from 0.5 to 1");
            }
            else if (arg == "--environment-reply" && i+1 < argc) {
                // A captured ExtEnvironment reply in place of the region's, for offline comparisons.
                std::ifstream file(argv[++i],std::ios::binary);const std::string text{std::istreambuf_iterator<char>(file),{}};
                const auto xml=session::parse_inventory_llsd(text);
                const auto value=xml ? std::optional(environment::from_session(*xml)) : std::nullopt;
                const auto* map=value ? std::get_if<llsd::Value::Map>(&value->data) : nullptr;
                const auto found=map ? map->find("environment") : decltype(map->end()){};
                auto region=map && found!=map->end() ? environment::read_region_reply(found->second) : std::nullopt;
                check(region.has_value(),"--environment-reply needs a captured ExtEnvironment reply with a usable day cycle");
                environment_reply=std::make_shared<const environment::RegionEnvironment>(std::move(*region));
            }
            else if (arg == "--environment-local" && i+1 < argc) {
                // A settings asset file (or a WindLight sky or water .xml) as the person's own environment, so the layers
                // can be checked offline with --world-replay or --test-scene. Not fatal: one line says what came of it.
                const std::filesystem::path path=argv[++i];
                std::ifstream file(path,std::ios::binary);const std::string text{std::istreambuf_iterator<char>(file),{}};
                const auto value=environment::decode_llsd({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
                auto settings=value ? environment::read_settings(*value) : std::nullopt;
                if (value && !settings) {
                    if (auto sky=environment::read_legacy_sky(*value)) {settings.emplace();settings->sky=std::make_shared<const environment::Sky>(std::move(*sky));}
                    else if (auto water=environment::read_legacy_water(*value)) {settings.emplace();settings->water=std::make_shared<const environment::Water>(std::move(*water));}
                }
                if (!settings) std::cout << "--environment-local: " << path.string() << (!file.is_open() ? " could not be opened" : !value ? " is not LLSD" : " is not a sky, water or day cycle") << '\n';
                else {
                    environment::Layer layer;layer.name=settings->name.empty() ? path.stem().string() : settings->name;layer.revision=1;
                    if (settings->day) layer.day=settings->day;
                    else {
                        layer.sky=settings->sky ? settings->sky : std::make_shared<const environment::Sky>(environment::default_sky());
                        layer.water=settings->water ? settings->water : std::make_shared<const environment::Water>(environment::default_water());
                    }
                    std::cout << "Personal environment: " << (settings->day ? "day" : settings->sky ? "sky" : "water") << " '" << layer.name << "' from " << path.string() << '\n';
                    environment_local=std::move(layer);
                }
            }
            else if (arg == "--environment-edit" && i+1 < argc) environment_edit=std::filesystem::path(argv[++i]);
            else if (arg == "--day-position" && i+1 < argc) {
                day_position_override=number<float>(argv[++i]);
                check(*day_position_override>=0 && *day_position_override<=1,"--day-position expects 0 to 1");
            }
            else if (arg == "--capture-environment" && i+1 < argc) {
                // Saves raw region environment replies for test fixtures (doc/environment-settings.md).
                const std::filesystem::path folder=argv[++i];
                session::capture_environment_replies(folder);std::cout << "Capturing environment replies to " << folder.string() << '\n';
            }
            else if (arg == "--time-of-day" && i+1 < argc) {
                const std::string_view name=argv[++i];const auto preset=lighting::preset_from_name(name);
                check(preset || name=="region","--time-of-day expects region, sunrise, midday, sunset or midnight");
                time_of_day_override=preset;
            }
            else if (arg == "--overlap-avatars") overlap_avatars_option=true;
            else if (arg == "--no-overlap-avatars") overlap_avatars_option=false;
            else if (arg == "--render-thread") render_thread_option=true;
            else if (arg == "--no-render-thread") render_thread_option=false;
            else if (arg == "--scene-ahead") scene_ahead_option=true;
            else if (arg == "--no-scene-ahead") scene_ahead_option=false;
            else if (arg == "--no-taa") temporal_aa_override=false;
            else if (arg == "--ambient-occlusion") ambient_occlusion_override=true;
            else if (arg == "--no-ambient-occlusion") ambient_occlusion_override=false;
            // Light found on screen, for this run only: bounced light (SSGI) and reflections (SSR).
            else if (arg == "--ssgi") screen_gi_override=true;
            else if (arg == "--no-ssgi") screen_gi_override=false;
            else if (arg == "--ssr") screen_reflections_override=true;
            else if (arg == "--no-ssr") screen_reflections_override=false;
            // Projector lights with shadows at once (0 to 8), for this run only.
            else if (arg == "--projector-shadows" && i+1 < argc) projector_shadows_override=float(number<unsigned>(argv[++i]));
            else if (arg == "--volumetric-fog" && i+1 < argc) {
                // Volumetric fog on, with this extra mist density (0 to 1; 0 shadows Second Life's haze alone).
                fog_density_override=number<float>(argv[++i]);
                check(*fog_density_override>=0 && *fog_density_override<=1,"--volumetric-fog expects a mist density from 0 to 1");
            }
            // The experimental physical sky for this run (doc/environment-settings.md, section 21); absolute
            // takes a fixed gain instead of matching Second Life's brightness, for comparison.
            else if (arg == "--camera-turn" && i+1 < argc) camera_turn_rate=number<float>(argv[++i]);
            else if (arg == "--clouds" && i+1 < argc) {
                clouds_override=cloud_mode(argv[++i]);
                check(bool(clouds_override),"--clouds expects off, flat or volumetric");
            }
            else if (arg == "--rez" && i+1 < argc) {
                rez_override=rez_style(argv[++i]);
                check(bool(rez_override),"--rez expects off, prism, crystallize, gem or refine");
            }
            else if (arg == "--cloud-quality" && i+1 < argc) {
                cloud_quality_override=cloud_quality(argv[++i]);
                check(bool(cloud_quality_override),"--cloud-quality expects low, medium or high");
            }
            else if (arg.starts_with("--cloud-") && i+1 < argc && std::ranges::any_of(cloud_controls,[&](const CloudControl& c) {return arg.substr(2)==c.id;})) {
                const auto& control=*std::ranges::find_if(cloud_controls,[&](const CloudControl& c) {return arg.substr(2)==c.id;});
                const float value=number<float>(argv[++i]);
                check(value>=control.minimum && value<=control.maximum,"a cloud setting is outside its range (see src/cloud_settings.h)");
                cloud_value_overrides.emplace_back(control.member,value);
            }
            // The water's planar reflection on or off for this run (Settings > Graphics > Water).
            else if (arg == "--planar-reflections") planar_reflections_override=true;
            else if (arg == "--wake-test") wake_test=true;
            // Budgets as on a card or machine with this many GB (Dev > VRAM limit / RAM limit).
            else if ((arg == "--vram-limit" || arg == "--ram-limit") && i+1 < argc) {
                const auto gb=number<float>(argv[++i]);
                check(gb>=0 && gb<=1024,"--vram-limit and --ram-limit expect gigabytes");
                (arg=="--vram-limit" ? memory::simulate_vram : memory::simulate_ram)(std::uint64_t(double(gb)*double(1ull<<30)));
            }
            else if (arg == "--water-height" && i+1 < argc) {
                // Water at this height where the scene names none: the offline replay's recording has no water.
                water_height_override=number<float>(argv[++i]);
                check(std::abs(*water_height_override)<=4096,"--water-height expects a height in metres");
            }
            else if (arg == "--no-planar-reflections") planar_reflections_override=false;
            else if (arg == "--physical-sky") physical_sky_override=false;
            else if (arg == "--physical-sky-absolute") physical_sky_override=true;
            else if (arg == "--volumetric-fog-start" && i+1 < argc) {
                fog_start_override=number<float>(argv[++i]);
                check(*fog_start_override>=0 && *fog_start_override<=16,"--volumetric-fog-start expects 0 to 16 metres");
            }
            else if (arg == "--no-oit") exact_transparency=false;
            else if (arg == "--no-oit-cover") transparency_cover=false;
            else if (arg == "--world-replay" && i+1 < argc) world_replay = argv[++i];
            else if (arg == "--test-scene" && i+1 < argc) {
                test_scene=test_scenes::find(argv[++i]);
                check(test_scene.has_value(),"--test-scene expects the name of a scene in data/scenes (tools/test_scenes.py writes them)");
                world_replay=test_scene->events;
            }
            else if (arg == "--test-view" && i+1 < argc) test_view=argv[++i];
            else if (arg == "--rlv-script" && i+1 < argc) rlv_script=argv[++i];
            else if (arg == "--rlv-log") rlv_log=true;
            else if (arg == "--set" && i+1 < argc) {
                const std::string text=argv[++i];const auto equals=text.find('=');
                check(equals!=std::string::npos,"--set expects key=value, e.g. graphics.sun_elevation=30");
                const auto* setting=agent_setting(std::string_view(text).substr(0,equals));
                check(setting!=nullptr,"--set names no setting that agent control lists (settings_list)");
                auto value=nlohmann::json::parse(text.substr(equals+1),nullptr,false);
                if(value.is_discarded())value=text.substr(equals+1); // a choice by its name
                GraphicsSettings trial;
                try {setting->set(trial,value);} catch(const std::invalid_argument& e) {throw std::runtime_error(std::string("--set: ")+e.what());}
                command_settings.emplace_back(setting,std::move(value));
            }
            else if (arg == "--fov" && i+1 < argc) {
                fixed_fov=number<float>(argv[++i]);
                check(*fixed_fov>=1 && *fixed_fov<=140,"--fov expects a vertical field of view from 1 to 140 degrees");
            }
            else if (arg == "--timed-replay") timed_replay=true;
            else if (arg == "--replay-time" && i+1 < argc) {
                replay_time=number<double>(argv[++i]);check(std::isfinite(*replay_time) && *replay_time>=0 && *replay_time<=86400,"invalid replay time");
            }
            else if (arg == "--record-world" && i+1 < argc) world_record = argv[++i];
            else if (arg == "--record-seconds" && i+1 < argc) {
                record_seconds=number<unsigned>(argv[++i]);
                check(*record_seconds>0 && *record_seconds<=600,"invalid recording duration");
            }
            else if (arg == "--mesh-evidence" && i+1 < argc) mesh_evidence = argv[++i];
            else if (arg == "--asset-diagnostics" && i+1 < argc) asset_diagnostics = argv[++i];
            else if (arg == "--asset-bundle" && i+1 < argc) asset_bundle=argv[++i];
            else if (arg == "--avatar-workers" && i+1 < argc) {
                const std::string value=argv[++i];avatar_workers=value=="auto" ? avatar::automatic_workers : number<unsigned>(value.c_str());
                check(avatar_workers==avatar::automatic_workers || avatar_workers<=32,"invalid avatar worker count");
            }
            else if (arg == "--camera-local" && i+6 < argc) {
                std::array<float,6> values{}; for (auto& value:values) value=number<float>(argv[++i]);
                requested_camera=local_camera(values);
            }
            else if (arg == "--view-size" && i+2 < argc) {
                requested_width=number<unsigned>(argv[++i]); requested_height=number<unsigned>(argv[++i]);view_size_given=true;
                check(requested_width>=64 && requested_width<=8192 && requested_height>=64 && requested_height<=8192,"invalid view size");
            }
            else if (arg == "--capture" && i+1 < argc) capture = argv[++i];
            else if (arg == "--avatar-benchmark-alternate") avatar_alternate=true;
            else if (arg == "--avatar-benchmark-copies" && i+1 < argc) {
                avatar_copies=number<unsigned>(argv[++i]);check(avatar_copies>=1 && avatar_copies<=64,"invalid avatar fixture count");
            }
            else if (arg == "--perf-capture" && i+1 < argc) performance_root=argv[++i];
            else if (arg == "--perf-seconds" && i+1 < argc) {
                performance_seconds=number<double>(argv[++i]);
                check(std::isfinite(performance_seconds) && performance_seconds>0 && performance_seconds<=300,"invalid performance capture duration");
            }
            else if (arg == "--perf-warmup-frames" && i+1 < argc) performance_warmup=number<unsigned>(argv[++i]);
            else if (arg == "--metrics" && i+1 < argc) metrics = argv[++i];
            else if (arg == "--crash-test") {volatile int* nothing=nullptr;*nothing=1;} // checks crash reporting (src/crash_report.cpp)
            else if (arg == "--crash-test-thread") std::thread([]{throw std::runtime_error("crash test");}).join(); // an exception leaving a thread
            else if (arg == "--frames" && i+1 < argc) {
                const auto count = std::stoul(argv[++i]);
                check(count > 0 && count <= 1000000, "invalid frame limit");
                frame_limit = unsigned(count);
            } else throw std::runtime_error("usage: prism [--capture file.bmp] [--frames N --metrics file.csv] [--perf-capture directory --perf-seconds N --perf-warmup-frames N] [--no-vsync] [--no-tearing] [--background]");
        }
        check(!performance_root.empty() || (performance_seconds==15. && performance_warmup==0),"performance options require --perf-capture");
        check(performance_root.empty() || !frame_limit || performance_warmup<frame_limit,"performance warmup must be shorter than --frames");
        check(!shadow_benchmark || (world_replay.empty() && world_record.empty() && !frame_limit),"benchmarks run on their own scene");
        check(!avatar_alternate || avatar_copies,"alternating worker experiment requires the crowd fixture");
        check(!avatar_copies || (hidden && frame_limit && !world_replay.empty() && !asset_bundle.empty()),"avatar crowd fixture requires hidden bounded replay and asset bundle");
        check(capture.empty() || frame_limit,"capture requires --frames");
        // The MCP bridge sends the output to a file and reads it while the viewer runs; unbuffered, it is there at once.
        if (agent_control_on) setvbuf(stdout,nullptr,_IONBF,0);
        check(!background || frame_limit,"background mode requires a bounded scene run");
        check(!(no_ui || no_blur) || frame_limit,"UI comparison modes require a bounded scene run");
        check(!(no_ui && no_blur),"no-blur requires the UI");
        check(world_record.empty() || (!frame_limit && world_replay.empty() && !no_ui),"world recording requires an interactive session");
        check(!record_seconds || !world_record.empty(),"recording duration requires --record-world");
        // Recording the world and its assets is a development tool; a packaged viewer does not offer it.
        check(world_record.empty() || !prism::packaged(),"world recording is not available in a packaged viewer");
        check(mesh_evidence.empty() || (!frame_limit && world_replay.empty() && !no_ui),"mesh evidence requires an interactive session");
        check(!hidden || (!world_replay.empty() && frame_limit),"hidden mode requires a bounded offline world replay");
        check(!(timed_replay || replay_time) || (!world_replay.empty() && !(timed_replay && replay_time)),"choose timed or fixed-time playback with an offline world replay");
        check(asset_bundle.empty() || (!world_record.empty() != !world_replay.empty()),"asset bundle requires a world recording or replay");
        check(asset_bundle.empty() || world_record.empty() || !mesh_evidence.empty(),"asset capture requires aggregate evidence");
        check(asset_bundle.empty() || world_record.empty() || !adaptive_streaming.value_or(false),
              "asset capture requires full-resolution streaming");
        check(!ui_style_sample || !no_ui,"UI style sample requires a normal scene or offline replay");
        check(!fps_hud || !no_ui,"FPS HUD requires a normal scene or offline replay with UI");
        check(test_view.empty() || (test_scene && test_scene->view(test_view)),"--test-view names a view of the --test-scene (its data/scenes JSON)");
        check(rlv_script.empty() || test_scene,"--rlv-script needs a --test-scene");
        // A test scene someone looks around keeps the interface, for Settings and the Dev menu's Test scenes window.
        if (!world_replay.empty() && !ui_style_sample && !fps_hud && !(test_scene && !frame_limit)) no_ui = true;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSEX wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = window_proc;
        wc.hInstance = GetModuleHandle(nullptr);
        wc.hCursor = LoadCursor(nullptr,IDC_ARROW);
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)); // what shows until the first frame
        wc.hIcon = static_cast<HICON>(LoadImage(wc.hInstance,MAKEINTRESOURCE(101),IMAGE_ICON,GetSystemMetrics(SM_CXICON),GetSystemMetrics(SM_CYICON),LR_SHARED));
        wc.hIconSm = static_cast<HICON>(LoadImage(wc.hInstance,MAKEINTRESOURCE(101),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
        check(wc.hIcon && wc.hIconSm,"application icons unavailable");
        wc.lpszClassName = L"PrismWindow";
        check(RegisterClassEx(&wc) != 0, "window class registration failed");
        Window window;
        window.zoom_cursor=LoadCursor(wc.hInstance,L"TOOLZOOMIN");
        window.orbit_cursor=LoadCursor(wc.hInstance,L"TOOLCAMERA");
        window.pan_cursor=LoadCursor(wc.hInstance,L"TOOLPAN");
        window.buy_cursor=LoadCursor(wc.hInstance,L"TOOLBUY");
        window.create_cursor=LoadCursor(wc.hInstance,L"TOOLCREATE");
        window.sit_cursor=LoadCursor(wc.hInstance,L"TOOLSIT");
        check(window.zoom_cursor && window.orbit_cursor && window.pan_cursor && window.buy_cursor,"viewer cursors unavailable");
        window.width=requested_width; window.height=requested_height;
        RECT rect{0,0,LONG(window.width),LONG(window.height)};
        AdjustWindowRect(&rect,WS_OVERLAPPEDWINDOW,FALSE);
        check(CreateWindowEx(0,wc.lpszClassName,L"Prism",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,
                             rect.right-rect.left,rect.bottom-rect.top,nullptr,nullptr,wc.hInstance,&window) != nullptr,
              "window creation failed");
        // A near-black caption like the top bar (Windows 11; older systems ignore these and keep their own).
        {const BOOL dark=TRUE;const COLORREF caption=RGB(16,16,16),caption_text=RGB(230,230,230);
         DwmSetWindowAttribute(window.handle,20,&dark,sizeof(dark));DwmSetWindowAttribute(window.handle,35,&caption,sizeof(caption));
         DwmSetWindowAttribute(window.handle,34,&caption,sizeof(caption));DwmSetWindowAttribute(window.handle,36,&caption_text,sizeof(caption_text));}
        const RAWINPUTDEVICE mouse{1,2,0,window.handle}; // Generic Desktop mouse, foreground only.
        window.raw_mouse=RegisterRawInputDevices(&mouse,1,sizeof(mouse))!=FALSE;
        window.remember_placement=!hidden && !shadow_benchmark && !no_ui && !frame_limit && !background && !view_size_given && !default_settings && (world_replay.empty() || test_scene.has_value());
        add_window_keys(window);
        // Preferences load again with the interface below; read here so the window opens where it was left.
        if (window.remember_placement) UserPrefs::Load(UserPrefs::DefaultPath());
        // A saved placement shows the window as it was left, maximized included, which Windows cannot do without activating
        // it; with --no-activate whatever had the keyboard gets it straight back.
        const HWND previous_foreground=no_activate ? GetForegroundWindow() : nullptr;
        const bool restored=!hidden && !shadow_benchmark && window.remember_placement && restore_window_state(window);
        // The first launch: the default size at the screen's scale, kept on the screen and centred in its work area.
        if (!restored && window.remember_placement) {
            const float scale=float(GetDpiForWindow(window.handle))/96.f;
            RECT first{0,0,LONG(window.width*scale),LONG(window.height*scale)};
            AdjustWindowRectExForDpi(&first,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForWindow(window.handle));
            RECT placed{};GetWindowRect(window.handle,&placed);
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfo(MonitorFromRect(&placed,MONITOR_DEFAULTTONEAREST),&monitor)) {
                const auto& area=monitor.rcWork;
                OffsetRect(&first,area.left+(area.right-area.left-(first.right-first.left))/2-first.left,area.top+(area.bottom-area.top-(first.bottom-first.top))/2-first.top);
                first=fit_to_work_area(first);
                SetWindowPos(window.handle,nullptr,first.left,first.top,first.right-first.left,first.bottom-first.top,SWP_NOZORDER|SWP_NOACTIVATE);
            }
        }
        if (!hidden && !shadow_benchmark && !restored)
            ShowWindow(window.handle,background || no_activate ? SW_SHOWNOACTIVATE : SW_SHOW);
        if (previous_foreground && previous_foreground!=window.handle && IsWindow(previous_foreground) && GetForegroundWindow()==window.handle)
            SetForegroundWindow(previous_foreground);
        // Black until the first frame: the pump validates paint requests, so Windows would leave the window white.
        if (!hidden && !shadow_benchmark) {
            RECT client{};GetClientRect(window.handle,&client);
            if (const HDC dc=GetDC(window.handle)) {FillRect(dc,&client,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));ReleaseDC(window.handle,dc);}
        }
        pump_messages();
        // Seconds since the process was made, for the line the first frame prints.
        const auto since_launch=[] {
            FILETIME made{},ended{},kernel{},user{},now{};
            if(!GetProcessTimes(GetCurrentProcess(),&made,&ended,&kernel,&user))return 0.;
            GetSystemTimeAsFileTime(&now);
            const auto ticks=[](const FILETIME& t) {return (std::uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
            return double(ticks(now)-ticks(made))*1e-7;
        };
        const double window_shown=since_launch();
        Scene scene{};
        if(shadow_benchmark) {
            ShadingBenchmark shading{{},shading_off};
            if(environment_reply)if(const auto sky=environment::sample_sky(environment_reply->day,day_position_override.value_or(.4f),1))
                shading.environment=lighting::sky_environment(*sky);
            renderer_shadow_benchmark(window.handle,window.width,window.height,indexed_indirect,shadow_mode,
                performance_root.empty() ? prism::performance_directory() : performance_root,performance_seconds,probe_benchmark,probe_refresh_hold,
                shading_benchmark ? &shading : nullptr);
        }
        else {
            Renderer renderer(window.handle,window.width,window.height,scene,metrics,permit_tearing,0,indexed_indirect || !direct_renderer,shader_reload);
            const double renderer_made=since_launch();
            window.renderer=&renderer;
            renderer.set_loading_screen(!frame_limit);
            renderer.set_occlusion_enabled(occlusion);
            renderer.set_cross_page_indirect(!page_bound_indirect);
            renderer.set_gpu_visibility(!cpu_visibility);renderer.set_exact_transparency(exact_transparency);renderer.set_transparency_cover(transparency_cover);
            renderer.set_gpu_skin_palettes(!cpu_skin_palettes);
            renderer.set_shadow_mode(shadow_mode);
            renderer.set_light_culling(light_culling);renderer.set_probe_shadow_reuse(probe_shadow_reuse);
            renderer.set_occlusion_adaptive(!occlusion_always);
            // RLV (doc/rlv.md): declared before what asks it, so it outlives them. The parts are made further down, once what
            // they use of the viewer is there; the time they run on can be moved ahead by a script (rlv_script.h).
            rlv::Engine rlv_engine;
            std::unique_ptr<rlv::Parts> rlv_parts;
            std::unique_ptr<rlv::ScriptRunner> rlv_runner;
            std::optional<float> rlv_zoom;                                 // the person's camera distance, while a script's offsets are in force
            std::shared_ptr<const environment::DayCycle> rlv_default_day;  // for a sky set by the time of day, where the land has none
            std::unique_ptr<environment::Control> rlv_sky;                 // the Ui's stand-in for --rlv-script without an interface
            Clock::duration rlv_ahead{};
            const auto rlv_now=[&rlv_ahead] {return Clock::now()+rlv_ahead;};
            std::unique_ptr<session::Session> online;
            // Windows ends the process soon after WM_ENDSESSION returns, so the logout happens there, briefly.
            window.end_session=[&online]{if(online)online->logout_now(std::chrono::seconds(3));};
            struct EndSessionHook {Window& window;~EndSessionHook(){window.end_session=nullptr;}} end_session_hook{window};
            std::unique_ptr<WindowsCredentialStore> credentials;
            std::unique_ptr<Ui> ui;
            std::unique_ptr<voice::Voice> voice_chat;
            GraphicsSettings graphics;
            graphics.vsync=vsync;graphics.automatic_exposure=automatic_exposure;graphics.sun_shadows=shadow_mode!=shadows::Mode::off;
            // What a run with no Settings window draws with, before this run's options and the agent's settings.
            const GraphicsSettings unattended_graphics=graphics;
            std::shared_ptr<prism::capture::BundleWriter> bundle;
            if (!asset_bundle.empty() && !world_record.empty()) {
                bundle=std::make_shared<prism::capture::BundleWriter>(asset_bundle);
                check(bundle->good(),"asset bundle could not be created");
            }
            const bool adaptive=adaptive_streaming.value_or(world_replay.empty() && world_record.empty() && !frame_limit);
            // BC1/BC7 for scene textures in live sessions; replays and smokes keep exact RGBA
            // unless asked, so their pixel checks stay deterministic.
            texture::set_block_compression(texture_compression.value_or(world_replay.empty() && !frame_limit));
            world::WorldWorker world_worker(world_record,std::chrono::seconds(record_seconds.value_or(bundle?310u:15u)),bundle,!adaptive || bool(bundle));
            world::WorldScene world_scene;
            // Simulator sounds (gestures, llPlaySound, llTriggerSound): classified on the world worker, fetched here.
            SoundAssets sound_assets([&online](const session::Uuid& id,std::stop_token stop) {
                if (online) return online->sound_get(id,stop);
                session::HttpResult result; result.error=session::HttpError::cancelled; return result;
            });
            WorldSounds world_sounds(audio,sound_assets);
            if(const auto id=session::parse_uuid(region_restart_sound))world_sounds.keep(*id);
            // Gestures (gestures.h): the active ones from login, played from chat triggers and bound keys.
            gesture::Library gesture_library([&online](const session::Uuid& id,std::stop_token stop) {
                if (online) return online->gesture_get(id,stop);
                session::HttpResult result; result.error=session::HttpError::cancelled; return result;
            });
            std::uint64_t gesture_revision=0,gesture_shown_revision=0;
            std::minstd_rand gesture_random(unsigned(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::optional<session::Vec3> gesture_sound_at; // the agent's place in its region, for a sound step
            std::optional<session::Uuid> gesture_play_pending; std::chrono::steady_clock::time_point gesture_play_since{}; // the inventory's Play, until its asset arrives
            gesture::Player gesture_player({
                [&](const session::Uuid& id){if(online)online->start_animation(id);},
                [&](const session::Uuid& id){if(online)online->finish_animation(id);},
                [&](const session::Uuid& id){if(online && gesture_sound_at)online->send_sound_trigger(id,*gesture_sound_at);},
                [&](const std::string& text){if(online)online->send_local_chat(text);}});
            const auto gesture_mask=[] {
                return (GetKeyState(VK_CONTROL)<0 ? gesture::mask_control : 0u)|(GetKeyState(VK_MENU)<0 ? gesture::mask_alt : 0u)|
                       (GetKeyState(VK_SHIFT)<0 ? gesture::mask_shift : 0u);
            };
            std::vector<world::HoverTextPlacement> hover_text_placements;
            // Script particles (particle_simulation.h): placed, simulated and built each frame on this thread.
            std::vector<world::ParticleSourcePlacement> particle_placements;particles::Simulation particle_simulation;
            std::vector<WaterWake> water_wakes;std::optional<std::array<float,2>> wake_test_centre;std::array<WaterOutline,2> wake_test_before{};
            ParticleTextures particle_textures;ParticleFrame particle_frame;std::vector<session::Uuid> particle_images;
            world::ParticlePlacementCounts particle_counts;
            auto avatar_content=avatar::load_avatar_content(PRISM_AVATAR_CONTENT);
            const auto avatar_definition=avatar_content.definition;
            avatar::AvatarFrameCoordinator avatars(std::move(avatar_content),avatar_workers);
            // Pictures of the player's avatar (shape editor previews) and the editor's live shape: hidden
            // copies and an override joined to every avatar frame, captured by the renderer after it.
            avatar::AvatarPreviews avatar_previews;
            // Pose workers leave palette contents to the GPU expansion pass and bound skins from
            // joints. The reference path forms every palette on the CPU, as the CPU upload mode needs.
            avatars.set_cpu_palettes(cpu_pose_palettes || cpu_skin_palettes);
            std::uint64_t avatar_epoch=0;
            double avatar_target=0,root_target=0;
            // The moving linksets of the avatar frame being posed: the scene places their prims from it (predict_motion).
            std::shared_ptr<const world::LinksetMotions> frame_linksets;
            // Photo tools' frozen world: the avatar frame last posed (`avatar_frame_shown`) stays, on the clocks it was posed
            // against; particles, flexible prims, clouds, water and texture animations stop; the day keeps `frozen_day`.
            bool world_frozen=false;double frozen_day=0;
            std::shared_ptr<const avatar::AvatarFrame> avatar_frame_shown;
            // Blocked people are left out of the avatar frame, and so is everything they wear (Animesh included): nothing of
            // theirs is drawn, as in the reference viewer. The filtered frame is kept while its source and the list hold.
            std::shared_ptr<const avatar::AvatarFrame> blocked_source,blocked_frame;std::uint64_t blocked_revision=~0ull;std::vector<session::Uuid> blocked_people;
            Metrics self_motion; // only the self_* fields: the agent's root as the camera last followed it
            double avatar_lead=0; // averaged frame time: poses evaluated a frame ahead must not inherit each frame's jitter
            session::Uuid self_id{};
            std::uint64_t scene_origin=0, avatar_region=0, origin_generation=0;
            // The selected parcel's outline, built again when the selection, the ground or the scene's origin changes.
            struct ParcelLines {std::uint64_t revision=0;std::shared_ptr<const world::Terrain> ground;session::Vec3 offset{};std::vector<build::OverlayVertex> vertices;} parcel_lines;
            // Each region's property lines and parcel walls, made again when what they were made from changes.
            struct PropertyLines {std::uint64_t revision=0;std::shared_ptr<const world::Terrain> ground;session::Vec3 offset{};bool lines=false,owners=false;
                                  std::optional<float> top,water;std::vector<build::OverlayVertex> vertices;};
            std::map<std::uint64_t,PropertyLines> property_lines;
            bool crossing_controller=false;
            bool locomotion_online=false;
            // The world touch a left press began, held until the release (HudController does the same for HUDs).
            struct HeldWorldTouch {std::uint64_t serial=0;session::Touch touch;Clock::time_point sent;};std::optional<HeldWorldTouch> world_touch_held;
            window.hud.bind([&](std::optional<SceneId> held,int x,int y)->std::optional<HudController::Target> {
                // Hidden HUDs (Ctrl+Alt+F2) take no touches; the click goes to the world.
                if(!locomotion_online || !online || (ui && ui->huds_hidden()))return {};
                const auto view=renderer.hud_view();
                const auto px=float(x)+.5f,py=float(y)+.5f;
                std::optional<unsigned> face;
                if(!held) {
                    if(const auto target=world_scene.pick_hud_touch(view,px,py))return HudController::Target{target->first,target->second};
                    const auto pick=renderer.pick_hud(x,y);if(!pick)return {};held=pick->id;face=pick->face;
                }
                const auto touch=world_scene.hud_touch(*held,face,view,px,py);
                if(!touch)return {};return HudController::Target{*held,*touch};
            },[&](const session::Touch& touch) {
                if(!online)return false;
                // A HUD that may not be touched (RLV) still takes the click, so that it does not go on to what is behind it.
                // One held when that began is let go; the circuit passes over an end without a beginning.
                if(touch.phase!=session::Touch::Phase::end && window.rlv_world && !window.rlv_world->may_touch(touch.object)) {
                    if(touch.phase==session::Touch::Phase::update) {auto end=touch;end.phase=session::Touch::Phase::end;online->touch(end);}
                    return true;
                }
                return online->touch(touch);
            });
            window.attachment_detach_item=[&](SceneId id)->std::optional<session::AttachmentItem> {
                if(!online || !locomotion_online)return {};
                return world_scene.attachment_detach_item(id,self_id);
            };
            // `part` is the prim's scene id: its local id names it only in the first region the world saw.
            const auto commerce_live=[&](SceneId part,const world::WorldScene::CommerceSelection& target) {
                return online && locomotion_online && world_scene.object_commerce(part)==target;
            };
            window.inspect_object_commerce=[&](SceneId id) {
                if(!online || !locomotion_online || !ui)return;
                if(const auto target=world_scene.object_commerce(id)) {
                    // Any world prim, in any region: the request goes to the prim's own region, as the reference sends it.
                    if(!window.rlv_world || window.rlv_world->may_sit_on(target->target.part.id))ui->set_sit_action([&,id,pinned=*target]() -> std::optional<session::CommerceObject> {
                        if(commerce_live(id,pinned))return pinned.target.part;
                        return {};
                    });
                    ui->inspect_object_commerce(target->target,[&,id,pinned=*target] {return commerce_live(id,pinned);});
                    if(target->target.root.region==avatar_region && (!window.rlv_world || window.rlv_world->may_edit(target->target.part.id)))
                        ui->set_open_action([&,id,pinned=*target]() -> std::optional<Ui::OpenTarget> {
                            if(avatar_region!=pinned.target.root.region || !commerce_live(id,pinned))return {};
                            const auto edit=world_scene.edit_target(pinned.selection);if(!edit)return {};
                            if((edit->flags&world::object_inventory_empty_flag) || !(edit->flags&(world::object_you_owner_flag|world::object_modify_flag)))return {};
                            return Ui::OpenTarget{edit->root,edit->flags};
                        });
                }
            };
            struct ResetHud {HudController& controller;~ResetHud(){controller.bind({},{});}} reset_hud{window.hud};
            build::Editor build_editor;window.editor=&build_editor;
            build::LandTool land_tool;window.land=&land_tool;
            pose::Studio pose_studio;pose::Gizmo pose_gizmo;window.pose_gizmo=&pose_gizmo;
            struct ResetPose {Window& window;std::unique_ptr<Ui>& ui;~ResetPose(){window.pose_gizmo=nullptr;window.posing=false;if(ui)ui->set_pose_studio(nullptr);}} reset_pose{window,ui};
            // The Build window's Contents tab and the script editor (declared after the session, so it goes first).
            build::ContentsController build_contents;
            // The script editor's VS Code button (script_link.h): listens from its first click.
            ScriptLink script_link;
            // poseBOX showing its pose on the player's avatar (posebox_link.h).
            PoseBoxLink posebox_link;bool posebox_offline=false;
            struct ResetEditor {Window& window;~ResetEditor(){window.editor=nullptr;window.land=nullptr;window.offer_object_delete={};window.delete_selected={};window.select_hud={};window.pick_source_icon={};window.select_hud_part={};window.gesture_key={};window.land_menu={};window.rlv_world=nullptr;window.note_click={};window.prim_id={};window.limit_object_menu={};window.covered={};window.rlv=nullptr;}} reset_editor{window};
            // The Build window's General tab: what the simulator has said about the selected linkset, shown as the
            // agent's rights allow, and changes sent back only where they do.
            std::map<session::Uuid,session::ObjectProperties> object_properties;
            bool attachment_outlined=false; // the worn attachments window's hovered row is outlined
            std::optional<Clock::time_point> general_reselect,general_refresh;
            // What the Build window edits: the selected linkset, or with Edit linked parts the one prim picked in it, its
            // members narrowed to the faces Select face picked. Worn attachments are the agent's own to edit (a rigged
            // one has nothing of its own to move); anything else must be in the agent's region.
            std::vector<std::pair<SceneId,std::uint32_t>> picked_faces;SelectionKey picked_key;
            // Shift+click: the other objects selected besides the renderer's (the last clicked, which the handles act on),
            // and that one as last seen. With Edit linked parts each is one prim of a linkset.
            std::vector<Renderer::Selected> more_selected;Renderer::Selected last_selected;
            // About Land's Show: the linksets ForceObjectSelect named, looked up again as more of them arrive (LLSelectMgr::highlightObjectAndFamily).
            std::vector<Renderer::Selected> parcel_outline;std::uint64_t parcel_outline_revision=0;Clock::time_point parcel_outline_polled{},parcel_outline_resolved{};
            const auto edit_target_now=[&](const SelectionKey& key) {
                const bool parts=ui && ui->build_edit_parts();
                const auto faces=key==picked_key ? std::span<const std::pair<SceneId,std::uint32_t>>(picked_faces) : std::span<const std::pair<SceneId,std::uint32_t>>{};
                return world_scene.edit_target(key,parts ? renderer.selected_part() : 0,faces);
            };
            // The faces Select face picked on one prim of a target (empty: all its faces).
            const auto picked_of=[](const world::WorldScene::EditTarget& target,const session::CommerceObject& object)->std::span<const std::uint32_t> {
                for(const auto& member:target.members)if(member.object==object)return member.faces;
                return {};
            };
            // Select face: a face picked selects its object and prim; with `add` (Shift) it is added to, or taken from, those
            // already picked on the same object.
            const auto choose_face=[&](const SelectionKey& key,SceneId prim,std::uint32_t index,bool add) {
                const std::pair<SceneId,std::uint32_t> face{prim,index};
                if(add && picked_key==key) {
                    if(const auto found=std::find(picked_faces.begin(),picked_faces.end(),face);found!=picked_faces.end())picked_faces.erase(found);
                    else if(picked_faces.size()<256)picked_faces.push_back(face);
                } else picked_faces={face};
                picked_key=key;
                renderer.highlight_part(key,prim);
            };
            // A child prim is selected by itself, with Edit linked parts on; a root's icon selects as a click on the root does.
            window.pick_source_icon=[&](int x,int y) {
                for(auto icon=window.source_icons.rbegin();icon!=window.source_icons.rend();++icon) {
                    if(std::hypot(float(x)-icon->x,float(y)-icon->y)>icon->radius)continue;
                    const auto key=world_scene.selection_of(icon->id);if(!key)continue;
                    const auto target=world_scene.edit_target(*key,icon->id);if(!target)continue;
                    if(ui && target->child)ui->edit_linked_part();
                    renderer.pick_part(*key,icon->id);return true;
                }
                return false;
            };
            window.select_hud=[&](int x,int y,bool face,bool add) {
                const auto pick=renderer.pick_hud(x,y);if(!pick)return false;
                const auto key=world_scene.selection_of(pick->id);if(!key)return false;
                if(face)choose_face(*key,pick->id,pick->face,add);else renderer.highlight_part(*key,pick->id);
                return true;
            };
            window.select_hud_part=[&](SceneId id) {
                if(const auto key=world_scene.selection_of(id)){more_selected.clear();renderer.highlight_part(*key,id);}
            };
            const auto editable_target=[&](const world::WorldScene::EditTarget& target) {
                return (target.attachment ? target.self_attachment : target.root.region==avatar_region) &&
                       (!window.rlv_world || window.rlv_world->may_edit(target.root.id));
            };
            const auto general_input=[&](const world::WorldScene::EditTarget& target) {
                build::GeneralInput input;
                if(const auto found=object_properties.find(target.root.id);found!=object_properties.end())input.properties=&found->second;
                input.update_flags=target.flags;input.click_action=target.click_action;input.agent=self_id;
                if(online) {
                    input.groups=online->groups();
                    input.group_name=[&](const session::Uuid& id){return online->group_name(id).value_or(std::string{});};
                    input.person=[&,names=online->avatar_names()](const session::Uuid& id)->std::string {
                        const auto name=names ? names->get(id) : std::nullopt;
                        if(!name)return {};
                        const auto real=name->username.empty() ? name->display : name->display.empty() || name->display_is_default ? name->username : name->display+" ("+name->username+")";
                        return ui ? ui->listed_name(id,real) : real;
                    };
                }
                return input;
            };
            const auto send_property=[&](const session::PropertyChange& change) {
                if(!online || !locomotion_online)return;
                const auto target=edit_target_now(renderer.selected_object());
                if(!target || !editable_target(*target))return;
                const auto input=general_input(*target);
                const auto model=build::describe_general(input);
                if(!build::allowed(model,change))return;
                const auto send=[&](const session::PropertyChange& item) {
                    session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::property;edit.object=target->root;edit.property=item;
                    return online->edit_object(edit);
                };
                if(!send(change))return;
                // As in the reference viewer, putting a touchable object up for sale makes clicking it buy it,
                // and taking it off sale puts the click back.
                if(change.field==session::PropertyChange::Field::sale && model.click_enabled) {
                    const bool was=input.properties && input.properties->sale_type!=session::sale_not,now=change.sale_type!=session::sale_not;
                    if(was!=now && (target->click_action==session::click_touch || target->click_action==session::click_buy_object)) {
                        session::PropertyChange click;click.field=session::PropertyChange::Field::click_action;
                        click.click_action=now ? session::click_buy_object : session::click_touch;
                        send(click);
                    }
                }
                // The simulator describes the object again when it is selected: ask, then show what it says.
                general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);
            };
            // The Object and Features tabs. What the simulator says about the root, its physics, and the agent's rights
            // give a model to show; an edit is turned into steps (build_object.h) and each is sent where the rights allow.
            std::map<std::uint32_t,session::PhysicsParams> object_physics;
            const auto object_state=[&](const world::WorldScene::EditTarget& target,bool self_owned) {
                build::ObjectState state;
                state.present=true;state.flags=target.flags;state.click_action=target.click_action;state.parts=target.parts;
                state.shape=target.shape;state.material=target.material;state.asset_id=target.asset_id;state.flexible=target.flexible;
                state.light=target.light;state.projector=target.projector;state.probe=target.probe;state.self_owned=self_owned;
                // One texture on every face, or several.
                std::set<session::Uuid> textures;
                bool first=true;
                const auto colour=[&](const world::TextureFace& face) {
                    if(first){state.face_color=face.color;first=false;return;}
                    for(unsigned i=0;i<3;++i)if(face.color[i]!=state.face_color[i])state.color_mixed=true;
                    if(face.color[3]!=state.face_color[3])state.alpha_mixed=true;
                };
                for(const auto& member:target.members)if(member.appearance) {
                    state.diffuse_known=true;
                    // Faces picked with Select face show alone.
                    if(!member.faces.empty()) {
                        for(const auto index:member.faces){const auto& face=member.appearance->face(index);textures.insert(face.texture);colour(face);}
                        continue;
                    }
                    textures.insert(member.appearance->base.texture);
                    // The faces listed first (face 0 onward), then the base the rest share.
                    for(const auto& face:member.appearance->faces){textures.insert(face.texture);colour(face);}
                    colour(member.appearance->base);
                }
                if(textures.size()==1)state.diffuse=*textures.begin();
                // The Texture tab's other rows: the first face shown (as above), with its prim's size and index, and which of
                // its values the other faces do not share; its legacy material, PBR material and whether it hides water.
                bool seen=false;std::optional<std::pair<session::Uuid,std::uint32_t>> media_face;
                const auto look=[&](const world::WorldScene::EditTarget::Member& member,const world::TextureFace& face,std::uint32_t index) {
                    bool pending=false;
                    const auto found=face.material==session::Uuid{} ? nullptr : world_scene.legacy_material(face.material,&pending);
                    const std::optional<prism::legacy::Material> material=found ? std::optional<prism::legacy::Material>(*found) : std::nullopt;
                    const bool water=build::hides_water(face,material);
                    session::Uuid pbr{};for(const auto& p:member.pbr)if(p.face==index)pbr=p.material;
                    if(face.media&1){state.media=true;if(!media_face)media_face.emplace(member.object.id,index);}
                    state.legacy_pending=state.legacy_pending || pending;
                    if(!seen) {
                        seen=true;state.face=face;state.face_index=index;state.face_scale=member.scale;
                        state.legacy=material;state.hide_water=water;state.pbr=pbr;
                        return;
                    }
                    state.face_mixed|=build::face_differences(face,index,member.scale,state.face,state.face_index,state.face_scale);
                    if(water!=state.hide_water)state.face_mixed|=build::face_mixed_hide_water;
                    if(pbr!=state.pbr)state.pbr_mixed=true;
                };
                for(const auto& member:target.members)if(member.appearance) {
                    const auto& entry=*member.appearance;
                    if(!member.faces.empty()){for(const auto index:member.faces)look(member,entry.face(index),index);continue;}
                    const auto count=std::max<std::size_t>({std::size_t(member.face_count),entry.faces.size(),std::size_t(1)});
                    for(std::uint32_t i=0;i<count;++i)look(member,entry.face(i),i);
                }
                state.legacy_capable=online && (online->legacy_material_capability_flags()&2u);
                state.pbr_capable=online && online->can_apply_pbr();state.media_capable=online && online->can_set_media();
                // The media's home URL, once ObjectMedia has said (asked for once per object).
                if(online && media_face)if(const auto media=online->object_media(media_face->first);media && media_face->second<media->home.size()) {
                    state.media_url=media->home[media_face->second];state.media_auto_play=media->auto_play[media_face->second];
                }
                if(const auto found=object_properties.find(target.root.id);found!=object_properties.end())state.properties=&found->second;
                if(const auto found=object_physics.find(target.root.local);found!=object_physics.end())state.physics=&found->second;
                return state;
            };
            // The faces of a linkset as they were when a colour started being picked (see build::SurfaceEdit).
            std::optional<std::pair<SelectionKey,std::vector<std::pair<session::CommerceObject,world::TextureEntry>>>> surface_snapshot;
            const auto send_object=[&](const build::ObjectEditRequest& request) {
                if(!online || !locomotion_online)return;
                const auto target=edit_target_now(renderer.selected_object());
                if(!target || !editable_target(*target))return;
                const auto state=object_state(*target,build::describe_general(general_input(*target)).self_owned);
                const auto model=build::describe_object(state);
                using Kind=build::ObjectEditRequest::Kind;
                // The other objects selected (Shift+click) take the edit too, each keeping its own values for the rest.
                std::vector<world::WorldScene::EditTarget> others;
                for(const auto& s:more_selected) {
                    if(s.key==target->key)continue;
                    auto other=world_scene.edit_target(s.key,ui && ui->build_edit_parts() ? s.part : 0);
                    if(other && editable_target(*other))others.push_back(std::move(*other));
                }
                if(request.kind!=Kind::surface) {
                bool any=false;
                const auto send_to=[&](const world::WorldScene::EditTarget& one,const build::ObjectEditRequest& request,const build::ObjectState& state,const build::ObjectModel& model) {
                const auto* target=&one;
                std::vector<build::Step> steps;
                if(request.kind==Kind::flag) {
                    const bool allowed=request.flag==build::ObjectFlag::locked ? model.locked.enabled : request.flag==build::ObjectFlag::physical ? model.physical.enabled :
                        request.flag==build::ObjectFlag::temporary ? model.temporary.enabled : model.phantom.enabled;
                    if(allowed)steps=build::flag_steps(request.flag,request.on);
                } else if(request.kind==Kind::feature) {
                    using Section=build::FeatureSection;
                    const auto& v=request.features;
                    bool allowed=false;
                    switch(request.feature) {
                    case Section::physics: allowed=model.physics_enabled;break;
                    case Section::material: allowed=model.material_enabled;break;
                    case Section::flexible: allowed=v.flexible!=state.shape.flexible ? model.flexible.enabled : model.flexible_values_enabled;break;
                    case Section::light: allowed=v.light!=state.light.has_value() ? model.light.enabled : model.light_values_enabled;break;
                    case Section::probe: allowed=model.probe.enabled;break;
                    case Section::animesh: allowed=model.animesh.enabled;break;
                    case Section::light_paste: allowed=model.light.enabled;break;
                    }
                    if(allowed)steps=build::feature_steps(request.feature,v,state);
                } else if(model.shape_enabled) steps=build::object_steps(request.shape,request.values,state);
                const auto property_edit=[&](const session::CommerceObject& object,const session::PropertyChange& change) {
                    session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::property;edit.object=object;edit.property=change;
                    return online->edit_object(edit);
                };
                for(const auto& step:steps) {
                    if(step.uniform_scale) {
                        // A probe's sphere is the same size on all three axes.
                        session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::transform;edit.object=target->root;
                        edit.type=(target->part ? 0 : session::update_linked)|session::update_scale|session::update_position;
                        const auto local=target->parent ? build::local_placement(*target->parent,target->placement) : target->placement;
                        for(unsigned i=0;i<3;++i)edit.position[i]=local.position[i]-(target->parent ? 0.f : target->region_origin[i]);
                        const float size=std::clamp(target->placement.scale[0],build::min_prim_size,build::max_prim_size);
                        edit.scale={size,size,size};
                        online->edit_object(edit);
                    } else if(step.flags) {
                        const auto make=[&](std::uint32_t own) {
                            session::PropertyChange change;change.field=session::PropertyChange::Field::flags;
                            change.physical=step.flags->physical.value_or((own&world::object_use_physics_flag)!=0);
                            change.temporary=step.flags->temporary.value_or((own&world::object_temporary_flag)!=0);
                            change.phantom=step.flags->phantom.value_or((own&world::object_phantom_flag)!=0);
                            change.physics=step.flags->physics;
                            return change;
                        };
                        if(step.every_prim && !target->members.empty())for(const auto& member:target->members)property_edit(member.object,make(member.flags));
                        else property_edit(target->root,make(target->flags));
                    } else if(step.change) {
                        if(step.every_prim && !target->members.empty())for(const auto& member:target->members)property_edit(member.object,*step.change);
                        else property_edit(target->root,*step.change);
                    }
                }
                any=any || !steps.empty();
                };
                send_to(*target,request,state,model);
                for(const auto& other:others) {
                    const auto other_state=object_state(other,build::describe_general(general_input(other)).self_owned);
                    const auto other_model=build::describe_object(other_state);
                    send_to(other,build::edit_for_other(request,other_model),other_state,other_model);
                }
                // As after a General tab change: ask for the object again, then show what the simulator reports.
                if(any){general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);}
                return;
                }
                {
                    // Every prim the agent may modify, whose faces carry no media, gets its faces rewritten; while a colour
                    // is being picked the faces remembered at the start are the base, so Cancel restores each face exactly.
                    using Action=build::SurfaceEdit::Action;
                    const auto& edit=request.surface;
                    if(surface_snapshot && surface_snapshot->first!=target->key)surface_snapshot.reset();
                    if(edit.action==Action::end){surface_snapshot.reset();return;}
                    if(edit.action==Action::begin && !model.texture_enabled)return;
                    if(edit.action==Action::apply && !build::surface_allowed(model,edit))return;
                    // A texture pasted or chosen for a map: only one the agent holds (the texture picker's rule).
                    for(const auto& id:{edit.texture,edit.normal_map,edit.specular_map})
                        if(id && *id!=session::Uuid{} && ui && !picker::usable(ui->texture_holdings().access(*id))) {
                            ui->set_build_message("That texture isn't in your inventory or the library, so it can't be used.");return;
                        }
                    if(edit.pbr && *edit.pbr!=session::Uuid{} && ui && !picker::usable(ui->material_holdings().access(*edit.pbr))) {
                        ui->set_build_message("That material isn't in your inventory or the library, so it can't be used.");return;
                    }
                    if(edit.action==Action::begin) {
                        std::vector<std::pair<session::CommerceObject,world::TextureEntry>> faces;
                        const auto remember=[&](const world::WorldScene::EditTarget& one) {
                            for(const auto& member:one.members)
                                if(member.appearance && (member.flags&world::object_modify_flag) && !world::has_media(*member.appearance))faces.emplace_back(member.object,*member.appearance);
                        };
                        remember(*target);for(const auto& other:others)remember(other);
                        surface_snapshot.emplace(target->key,std::move(faces));
                        return;
                    }
                    const auto send_image=[&](const session::CommerceObject& object,const world::TextureEntry& entry) {
                        session::PropertyChange change;change.field=session::PropertyChange::Field::texture_entry;change.texture_entry=world::encode_texture_entry(entry);
                        session::ObjectEdit image;image.kind=session::ObjectEdit::Kind::property;image.object=object;image.property=change;
                        return online->edit_object(image);
                    };
                    if(edit.action==Action::revert) {
                        if(!surface_snapshot)return;
                        for(const auto& [object,entry]:surface_snapshot->second)send_image(object,entry);
                        surface_snapshot.reset();
                        general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);
                        return;
                    }
                    // Each prim's faces get the edit's own values (one ObjectImage, from the faces remembered while a colour is
                    // picked); faces whose legacy material changes are sent together by RenderMaterials, at most put_limit a time.
                    const bool own=build::changes_faces(edit);
                    const bool materials=(build::changes_materials(edit) || (edit.align_planar && edit.all_layers)) && state.legacy_capable;
                    std::vector<prism::legacy::FaceMaterial> puts;bool waiting=false,sent=false;
                    std::vector<session::Session::PbrApply> pbr;
                    std::size_t kept_media=0;
                    // Align planar faces: the first face shown, after the edit, is what every other planar face lines up with
                    // (the reference viewer's last selected face; this tab shows the first).
                    struct Reference {SceneId scene=0;std::uint32_t index=0;build::PlanarFace face;build::FaceMapping mapping;};
                    std::optional<Reference> reference;
                    if(edit.align_planar) {
                        for(const auto& member:target->members) {
                            if(!member.appearance)continue;
                            const auto picked=picked_of(*target,member.object);
                            const std::uint32_t index=picked.empty() ? 0 : picked.front();
                            const auto after=build::surface_entry(*member.appearance,edit,picked,member.face_count,member.scale);
                            const auto& face=after.face(index);
                            if(build::planar_mapping(face))if(const auto frame=world_scene.face_frame(member.scene,index))
                                reference=Reference{member.scene,index,build::planar_face((*frame)[0],(*frame)[1],member.placement.rotation,member.placement.position),build::face_mapping(face)};
                            break;
                        }
                        if(!reference){if(ui)ui->set_build_message("The first face isn't a planar prim face, so nothing can line up with it.");return;}
                    }
                    // One prim's faces (`picked`, or all of them): the edit, then the alignment, then what that sends. Another
                    // object selected (`other`, Align) only lines up: it takes nothing else of the edit.
                    const auto edit_prim=[&](const world::WorldScene::EditTarget::Member& member,std::span<const std::uint32_t> picked,bool other) {
                        // Faces with media are left alone (ObjectImage would lose it), except to give them media or to take it
                        // off a whole prim.
                        if(!member.appearance || !(member.flags&world::object_modify_flag))return;
                        const bool has_media=world::has_media(*member.appearance);
                        if(edit.remove_media ? !has_media : has_media && !edit.media_url)return;
                        if(edit.remove_media && world::has_media(build::surface_entry(*member.appearance,edit,picked))){++kept_media;return;}
                        const world::TextureEntry* remembered=nullptr;
                        if(surface_snapshot && !other)for(const auto& [object,entry]:surface_snapshot->second)if(object==member.object)remembered=&entry;
                        const auto& before=remembered ? *remembered : *member.appearance;
                        auto after=other ? before : build::surface_entry(before,edit,picked,member.face_count,member.scale);
                        const auto count=std::max<std::uint32_t>({member.face_count,std::uint32_t(before.faces.size()),1u});
                        std::vector<std::uint32_t> indices(picked.begin(),picked.end());
                        if(indices.empty())for(std::uint32_t i=0;i<count;++i)indices.push_back(i);
                        std::map<std::uint32_t,build::SurfaceEdit> lined_up;
                        if(reference)for(const auto index:indices) {
                            if(member.scene==reference->scene && index==reference->index)continue;
                            if(!build::planar_mapping(after.face(index)))continue;
                            const auto frame=world_scene.face_frame(member.scene,index);
                            if(!frame)continue;
                            const auto here=build::planar_face((*frame)[0],(*frame)[1],member.placement.rotation,member.placement.position);
                            const auto mapping=build::aligned_planar(reference->face,reference->mapping,here);
                            if(!mapping)continue;
                            const auto& line=lined_up[index]=build::aligned_edit(*mapping,edit.all_layers);
                            const std::uint32_t only[]{index};
                            after=build::surface_entry(after,line,only,member.face_count,member.scale);
                        }
                        if((own || !lined_up.empty()) && !(after==before))sent=send_image(member.object,after) || sent;
                        if(!other) {
                            if(edit.media_url)sent=online->set_object_media(member.object.id,indices,count,*edit.media_url,edit.media_auto_play) || sent;
                            if(edit.pbr)for(const auto index:indices)pbr.push_back({member.object.id,std::int32_t(index),*edit.pbr});
                        }
                        if(!materials)return;
                        for(const auto index:indices) {
                            const auto line=lined_up.find(index);
                            if(other && line==lined_up.end())continue;
                            const auto& face=before.face(index);
                            std::optional<prism::legacy::Material> current;
                            if(face.material!=session::Uuid{}) {
                                bool pending=false;const auto found=world_scene.legacy_material(face.material,&pending);
                                // A material still coming would be lost: that face is left alone.
                                if(!found && pending){waiting=true;continue;}
                                if(found)current=*found;
                            }
                            auto next=other ? current : build::material_edit(current,edit,after.face(index),index,member.scale);
                            if(line!=lined_up.end())next=build::material_edit(next,line->second,after.face(index),index,member.scale);
                            if(next!=current)puts.push_back({member.object.local,std::uint8_t(std::min<std::uint32_t>(index,44)),next});
                        }
                    };
                    for(const auto& member:target->members)edit_prim(member,picked_of(*target,member.object),false);
                    // The other objects selected (Shift+click) take the edit too; Align planar faces lines up only the object
                    // shown, Align the others as well.
                    if(!edit.align_planar || edit.align_others)for(const auto& other:others)for(const auto& member:other.members)edit_prim(member,{},false);
                    if(!pbr.empty())sent=online->apply_pbr_materials(std::move(pbr)) || sent;
                    for(std::size_t i=0;i<puts.size();i+=prism::legacy::put_limit)
                        if(const auto body=prism::legacy::make_put(std::span(puts).subspan(i,std::min(prism::legacy::put_limit,puts.size()-i))))sent=online->put_legacy_materials(*body) || sent;
                    if(waiting && ui)ui->set_build_message("Some faces' materials are still loading; those faces were left as they are.");
                    if(kept_media && ui)ui->set_build_message("Media can only be removed from every face of a prim at once.");
                    // As the reference viewer: a face that stops being full bright stops the "light" material too (glass instead).
                    if(edit.fullbright && !*edit.fullbright && (state.material&0x0f)==7) {
                        session::PropertyChange change;change.field=session::PropertyChange::Field::material;change.material=std::uint8_t(2|(state.material&0xf0));
                        session::ObjectEdit glass;glass.kind=session::ObjectEdit::Kind::property;glass.object=target->root;glass.property=change;
                        sent=online->edit_object(glass) || sent;
                    }
                    if(sent){general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);}
                    return;
                }
            };
            // Stretch textures: prims whose size is changing (a stretch let go, a size typed), with their size before. Once
            // the scene shows a prim's new size, its faces' repeats follow (build::stretch_entry), and its legacy materials'
            // maps with them; given up after a few seconds (a size the simulator refused never shows).
            struct StretchWait {SelectionKey key;std::map<SceneId,build::Vec3> before;Clock::time_point until{};bool stretch=true;};
            std::vector<StretchWait> stretch_waits;
            const auto wait_for_stretch=[&](const SelectionKey& key,SceneId id,const build::Vec3& before) {
                if(!ui)return;
                auto found=std::find_if(stretch_waits.begin(),stretch_waits.end(),[&](const StretchWait& w){return w.key==key;});
                if(found==stretch_waits.end()){stretch_waits.push_back({key,{},{},ui->build_stretch_textures()});found=std::prev(stretch_waits.end());}
                found->before[id]=before;found->until=Clock::now()+std::chrono::seconds(4);
            };
            const auto follow_stretches=[&] {
                if(stretch_waits.empty())return;
                const bool materials=online && (online->legacy_material_capability_flags()&2u);
                std::vector<prism::legacy::FaceMaterial> puts;bool sent=false;
                for(auto& wait:stretch_waits) {
                    std::optional<world::WorldScene::EditTarget> target;
                    if(online && locomotion_online)target=world_scene.edit_target(wait.key);
                    if(!target || (window.rlv_world && !window.rlv_world->may_edit(target->root.id))){wait.before.clear();continue;}
                    for(const auto& member:target->members) {
                        const auto found=wait.before.find(member.scene);
                        if(found==wait.before.end())continue;
                        const auto old=found->second;
                        bool changed=false;
                        for(unsigned i=0;i<3;++i)changed=changed || std::abs(member.scale[i]-old[i])>std::max(.0005f,old[i]*1e-4f);
                        if(!changed)continue;
                        wait.before.erase(found);
                        // Faces with media are left alone (ObjectImage would lose it), as the Texture tab leaves them.
                        if(!member.appearance || !(member.flags&world::object_modify_flag) || world::has_media(*member.appearance))continue;
                        auto entry=*member.appearance;
                        const auto faces=build::stretch_entry(entry,member.face_count,old,member.scale,wait.stretch);
                        if(faces.empty())continue;
                        session::PropertyChange change;change.field=session::PropertyChange::Field::texture_entry;change.texture_entry=world::encode_texture_entry(entry);
                        session::ObjectEdit image;image.kind=session::ObjectEdit::Kind::property;image.object=member.object;image.property=change;
                        sent=online->edit_object(image) || sent;
                        if(!materials)continue;
                        for(const auto& face:faces) {
                            const auto id=entry.face(face.index).material;
                            if(id==session::Uuid{})continue;
                            const auto material=world_scene.legacy_material(id);
                            if(!material)continue; // still coming, or failed: its maps keep their repeats
                            auto next=*material;
                            for(auto* map:{&next.normal,&next.specular}){map->transform.scale[0]*=face.s;map->transform.scale[1]*=face.t;}
                            puts.push_back({member.object.local,std::uint8_t(std::min<std::uint32_t>(face.index,44)),next});
                        }
                    }
                }
                const auto now=Clock::now();
                std::erase_if(stretch_waits,[&](const StretchWait& w){return w.before.empty() || now>w.until;});
                for(std::size_t i=0;i<puts.size();i+=prism::legacy::put_limit)
                    if(const auto body=prism::legacy::make_put(std::span(puts).subspan(i,std::min(prism::legacy::put_limit,puts.size()-i))))sent=online->put_legacy_materials(*body) || sent;
                if(sent){general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);}
            };
            // The linked part counter's link order, found again when the selection changes and once a second.
            struct PartOrder {SelectionKey key;std::vector<SceneId> order;Clock::time_point at{};} part_order;
            // The selection's land impact, asked for again a second after its prims last changed.
            struct LandImpactShown {std::vector<SelectionKey> keys;std::uint64_t signature=0,query=0;bool due=false;std::optional<int> value;Clock::time_point polled{},ask_at{};} land_impact;
            // The Object tab's transform rows: typed values go to the simulator as a placement of the linkset
            // root, where move rights allow (size also needs modify rights, as stretching does).
            const auto send_transform=[&](build::TransformField field,const build::Vec3& typed) {
                if(!online || !locomotion_online)return;
                const auto target=edit_target_now(renderer.selected_object());
                if(!target || !editable_target(*target) || target->rigged)return;
                const bool resize=field==build::TransformField::size;
                if(build::Editor::permission(target->flags,resize ? build::Tool::stretch : build::Tool::move)!=build::Selection::State::editable)return;
                session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::transform;edit.object=target->root;
                // One prim alone (Edit linked parts) moves without the rest of its linkset.
                edit.type=target->part ? 0 : session::update_linked;
                // As the rows show it: region coordinates, except a worn root's offset from its attachment point. What is
                // sent is relative to the parent frame for a child prim or a worn root.
                const auto& parent=target->parent;const bool offset=parent && !target->child;
                const auto send=[&](const build::Placement& placed) {
                    const auto local=parent ? build::local_placement(*parent,placed) : placed;
                    for(unsigned i=0;i<3;++i)edit.position[i]=local.position[i]-(parent ? 0.f : target->region_origin[i]);
                    edit.rotation=local.rotation;
                };
                auto placed=target->placement;
                if(field==build::TransformField::position) {
                    if(offset) {
                        // A worn root: the typed offset is sent as it is (within reach of the attachment point).
                        for(unsigned i=0;i<3;++i)if(!std::isfinite(typed[i]) || std::abs(typed[i])>8)return;
                        edit.position=typed;edit.type|=session::update_position;online->edit_object(edit);return;
                    }
                    // Only inside this region, and no higher than the world allows.
                    if(typed[0]<0 || typed[0]>=256 || typed[1]<0 || typed[1]>=256)return;
                    placed.position={typed[0]+target->region_origin[0],typed[1]+target->region_origin[1],std::clamp(typed[2],0.f,4096.f)+target->region_origin[2]};
                    send(placed);edit.type|=session::update_position;
                } else if(resize) {
                    send(placed);
                    for(unsigned i=0;i<3;++i)edit.scale[i]=std::clamp(typed[i],build::min_prim_size,build::max_prim_size);
                    edit.type|=session::update_scale|session::update_position;
                    // Stretch textures, once the new size shows (the linkset's prims, or the one prim edited).
                    if(const auto whole=world_scene.edit_target(target->key))for(const auto& member:whole->members)
                        if(!target->part || member.scene==target->part)wait_for_stretch(target->key,member.scene,member.scale);
                } else {
                    const float radians=std::numbers::pi_v<float>/180;
                    const auto rotation=build::from_euler({typed[0]*radians,typed[1]*radians,typed[2]*radians});
                    send(placed);
                    // Typed for a worn root as its turn on the point; otherwise as its turn in the region.
                    edit.rotation=offset ? rotation : parent ? build::multiply(build::conjugate(parent->rotation),rotation) : rotation;
                    edit.type|=session::update_rotation;
                }
                online->edit_object(edit);
            };
            // Link (Ctrl+L) joins the selected linksets, the last one clicked becoming the root; Unlink (Ctrl+Shift+L)
            // separates every selected prim (a whole linkset, or with Edit linked parts the prims picked). As in the reference
            // viewer: never attachments, only what the agent may modify, in this region, at most 256 prims to a linkset.
            const auto link_selection=[&](bool unlink) {
                if(!online || !locomotion_online || !ui)return;
                const bool parts=ui->build_edit_parts();
                std::vector<Renderer::Selected> chosen;
                if(renderer.selected_object().root)chosen.push_back({renderer.selected_object(),parts ? renderer.selected_part() : 0});
                chosen.insert(chosen.end(),more_selected.begin(),more_selected.end());
                std::vector<world::WorldScene::EditTarget> targets;
                for(const auto& s:chosen) {
                    const auto target=world_scene.edit_target(s.key,s.part);
                    if(!target)continue;
                    if(target->attachment){ui->set_build_message("Attachments can't be linked or unlinked.");return;}
                    if(target->root.region!=avatar_region){ui->set_build_message("Everything must be in this region.");return;}
                    if(!(target->flags&world::object_modify_flag)){ui->set_build_message("You can't modify all of these objects.");return;}
                    targets.push_back(*target);
                }
                if(targets.empty()){ui->set_build_message("Select objects first.");return;}
                session::ObjectEdit edit;
                if(!unlink) {
                    if(parts){ui->set_build_message("Turn off Edit linked parts to link objects.");return;}
                    if(targets.size()<2){ui->set_build_message("Select two or more objects to link (Shift+click adds one).");return;}
                    unsigned prims=0;for(const auto& target:targets)prims+=target.parts;
                    if(prims>256){ui->set_build_message("A linkset can hold at most 256 prims.");return;}
                    edit.kind=session::ObjectEdit::Kind::link;edit.object=targets.front().root;
                    for(const auto& target:targets)edit.locals.push_back(target.root.local);
                } else {
                    edit.kind=session::ObjectEdit::Kind::delink;
                    std::vector<session::CommerceObject> prims;
                    for(const auto& target:targets) {
                        if(parts){prims.push_back(target.root);continue;}
                        if(target.parts<2)continue; // a single prim has nothing to separate from
                        for(const auto& member:target.members)prims.push_back(member.object);
                    }
                    if(prims.empty()){ui->set_build_message("Nothing selected is linked.");return;}
                    if(prims.size()>256)prims.resize(256);
                    edit.object=prims.front();
                    for(const auto& prim:prims)if(std::find(edit.locals.begin(),edit.locals.end(),prim.local)==edit.locals.end())edit.locals.push_back(prim.local);
                }
                if(!online->edit_object(edit)){ui->set_build_message("Not connected; nothing was sent.");return;}
                ui->set_build_message(unlink ? "Unlinked." : "Linked.");
                more_selected.clear();
                general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);
            };
            // Duplicate (Ctrl+D) copies every selected linkset half a metre east and north, the copies coming back selected in
            // place of the originals; a Shift+drag with the move tool leaves a copy where the selection stood. As in the
            // reference viewer: whole linksets, never attachments, in this region, and only what the agent may copy (every prim).
            std::optional<Clock::time_point> duplicate_sent;std::size_t duplicate_awaited=0;bool duplicate_first=false;
            // The selected linksets the agent may copy, or none (with the reason on the selection line).
            const auto copyable_selection=[&]()->std::vector<world::WorldScene::EditTarget> {
                std::vector<SelectionKey> chosen;
                if(renderer.selected_object().root)chosen.push_back(renderer.selected_object());
                for(const auto& s:more_selected)chosen.push_back(s.key);
                const auto copyable=[](std::uint32_t flags){return (flags&world::object_copy_flag)!=0;};
                std::vector<world::WorldScene::EditTarget> targets;
                for(const auto& key:chosen) {
                    const auto target=world_scene.edit_target(key);
                    if(!target || std::any_of(targets.begin(),targets.end(),[&](const auto& t){return t.root==target->root;}))continue;
                    if(target->attachment){ui->set_build_message("Attachments can't be duplicated.");return {};}
                    if(target->root.region!=avatar_region){ui->set_build_message("Everything must be in this region.");return {};}
                    if(!copyable(target->flags) || !std::all_of(target->members.begin(),target->members.end(),[&](const auto& m){return copyable(m.flags);})) {
                        ui->set_build_message(chosen.size()>1 ? "You can't copy all of these objects." : "You can't copy this object.");return {};
                    }
                    targets.push_back(*target);
                }
                if(targets.empty()){ui->set_build_message("Select objects first.");return {};}
                if(targets.size()>254){ui->set_build_message("Too many objects to duplicate at once.");return {};}
                return targets;
            };
            const auto duplicate_selection=[&](const session::Vec3& offset,bool select_copies) {
                if(!online || !locomotion_online || !ui)return;
                const auto targets=copyable_selection();
                if(targets.empty())return;
                session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::duplicate;edit.object=targets.front().root;
                edit.position=offset;edit.flags=select_copies ? session::create_selected_flag : 0;edit.group=online->agent_data().active_group;
                for(const auto& target:targets)edit.locals.push_back(target.root.local);
                if(!online->edit_object(edit)){ui->set_build_message("Not connected; nothing was sent.");return;}
                if(select_copies){duplicate_sent=Clock::now();duplicate_awaited=targets.size();duplicate_first=true;}
            };
            // The texture picker. A session starts on the selected linkset and remembers what its faces (or its sculpt
            // map, or its projector) show, so Revert and Cancel can put exactly that back. Every texture to apply is
            // checked against the picker's rule again here: built in, in the library, a texture item of the agent's
            // that they may copy, or one of this computer's files.
            struct TextureSession {
                picker::Target target=picker::Target::diffuse;SelectionKey key;
                std::vector<std::pair<session::CommerceObject,world::TextureEntry>> faces;
                session::Uuid sculpt{};std::optional<world::Projector> projector;
                session::Uuid map{}; // a normal or specular map as it was (Cancel puts it back)
            };
            std::optional<TextureSession> texture_session;
            const auto texture_request=[&](const picker::Request& request)->picker::Reply {
                using Action=picker::Request::Action;
                if(request.action==Action::close){texture_session.reset();return {};}
                if(!online || !locomotion_online || !ui)return {"You're not connected to a region."};
                const auto key=renderer.selected_object();
                const auto target=edit_target_now(key);
                if(!target || !editable_target(*target))return {"Select an object of yours in this region first."};
                const auto general=build::describe_general(general_input(*target));
                const auto state=object_state(*target,general.self_owned);
                const auto model=build::describe_object(state);
                const auto property=[&](const session::CommerceObject& object,const session::PropertyChange& change) {
                    session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::property;edit.object=object;edit.property=change;
                    return online->edit_object(edit);
                };
                const auto send_steps=[&](const std::vector<build::Step>& steps) {
                    bool sent=false;
                    for(const auto& step:steps)if(step.change)sent=property(target->root,*step.change) || sent;
                    return sent;
                };
                const auto send_faces=[&](const session::CommerceObject& object,const world::TextureEntry& entry) {
                    session::PropertyChange change;change.field=session::PropertyChange::Field::texture_entry;change.texture_entry=world::encode_texture_entry(entry);
                    return property(object,change);
                };
                const auto answered=[&]{general_reselect=Clock::now()+std::chrono::milliseconds(400);general_refresh=Clock::now()+std::chrono::milliseconds(1500);};
                if(request.action==Action::open) {
                    TextureSession s;s.target=request.target;s.key=key;
                    picker::Reply reply;reply.subject=general.name.empty() ? "Selected object" : general.name;
                    switch(request.target) {
                    case picker::Target::diffuse:
                        if(!model.texture_enabled)return {"You can't change this object's textures."};
                        for(const auto& member:target->members)
                            if(member.appearance && (member.flags&world::object_modify_flag))s.faces.emplace_back(member.object,*member.appearance);
                        // The other objects selected (Shift+click) take the texture too.
                        for(const auto& o:more_selected) {
                            if(o.key==key)continue;
                            const auto other=world_scene.edit_target(o.key,ui->build_edit_parts() ? o.part : 0);
                            if(other && editable_target(*other))for(const auto& member:other->members)
                                if(member.appearance && (member.flags&world::object_modify_flag))s.faces.emplace_back(member.object,*member.appearance);
                        }
                        if(s.faces.empty())return {"You can't change this object's textures."};
                        reply.current=state.diffuse;
                        break;
                    case picker::Target::sculpt:
                        if(!model.sculpt_mirror.enabled)return {"Only a sculpted prim you can modify has a sculpt map."};
                        s.sculpt=state.asset_id;reply.current=state.asset_id;
                        break;
                    case picker::Target::projector:
                        if(!model.light_values_enabled)return {"Turn on Light first: the projector is part of the light."};
                        s.projector=state.projector;reply.current=state.projector ? state.projector->texture : session::Uuid{};
                        break;
                    case picker::Target::material:
                        if(!model.pbr_enabled)return {"You can't change this object's PBR materials here."};
                        if(!state.pbr_mixed)reply.current=state.pbr;
                        s.map=state.pbr;
                        break;
                    case picker::Target::normal: case picker::Target::specular: {
                        if(!model.materials_enabled)return {"You can't change this object's materials here."};
                        const bool normal=request.target==picker::Target::normal;
                        const auto& map=state.legacy ? (normal ? state.legacy->normal : state.legacy->specular) : prism::material::Texture{};
                        // A map the faces differ in shows none chosen.
                        if(!(state.face_mixed&build::face_mixed_material))reply.current=map.image.value_or(session::Uuid{});
                        s.map=map.image.value_or(session::Uuid{});
                        break;
                    }
                    default: return {"That can't be chosen here."};
                    }
                    texture_session=std::move(s);
                    return reply;
                }
                if(!texture_session || texture_session->key!=key || texture_session->target!=request.target)
                    return {"The selection changed. Close this window and open it again."};
                auto& s=*texture_session;
                if(request.action==Action::revert) {
                    bool sent=false;
                    switch(s.target) {
                    case picker::Target::diffuse: for(const auto& [object,entry]:s.faces)if(!world::has_media(entry))sent=send_faces(object,entry) || sent;break;
                    case picker::Target::sculpt: sent=send_steps(build::sculpt_texture_steps(s.sculpt,state));break;
                    case picker::Target::projector: sent=send_steps(build::projector_texture_steps(s.projector ? s.projector->texture : session::Uuid{},state));break;
                    case picker::Target::normal: case picker::Target::specular: {
                        build::ObjectEditRequest map;map.kind=build::ObjectEditRequest::Kind::surface;
                        (s.target==picker::Target::normal ? map.surface.normal_map : map.surface.specular_map)=s.map;
                        send_object(map);
                        break;
                    }
                    case picker::Target::material: {
                        build::ObjectEditRequest material;material.kind=build::ObjectEditRequest::Kind::surface;material.surface.pbr=s.map;
                        send_object(material);
                        break;
                    }
                    default: break;
                    }
                    if(sent)answered();
                    return {};
                }
                // Apply: the rule, checked again before anything is sent.
                if(request.local) {
                    if(!picker::allows_local(s.target) || !ui->local_textures()->by_id(request.texture))return {"That file can't be used here."};
                } else if(request.texture==session::Uuid{}) {
                    if(s.target!=picker::Target::projector && s.target!=picker::Target::normal && s.target!=picker::Target::specular && s.target!=picker::Target::material)
                        return {"Choose a texture."};
                } else if(s.target==picker::Target::material) {
                    if(!picker::usable(ui->material_holdings().access(request.texture)))return {"That material isn't in your inventory or the library, so it can't be used."};
                } else if(!picker::usable(ui->texture_holdings().access(request.texture)))
                    return {"That texture isn't in your inventory or the library, so it can't be used."};
                bool sent=false;std::size_t skipped=0;
                switch(s.target) {
                case picker::Target::diffuse:
                    for(const auto& [object,entry]:s.faces) {
                        if(world::has_media(entry)){++skipped;continue;}
                        sent=send_faces(object,world::with_texture(entry,request.texture,picked_of(*target,object))) || sent;
                    }
                    if(!sent && skipped)return {"Faces with media on them can't be retextured yet."};
                    break;
                case picker::Target::sculpt: sent=send_steps(build::sculpt_texture_steps(request.texture,state));break;
                case picker::Target::projector: sent=send_steps(build::projector_texture_steps(request.texture,state));break;
                case picker::Target::normal: case picker::Target::specular: {
                    build::ObjectEditRequest map;map.kind=build::ObjectEditRequest::Kind::surface;
                    (s.target==picker::Target::normal ? map.surface.normal_map : map.surface.specular_map)=request.texture;
                    send_object(map);sent=true;
                    break;
                }
                case picker::Target::material: {
                    build::ObjectEditRequest material;material.kind=build::ObjectEditRequest::Kind::surface;material.surface.pbr=request.texture;
                    send_object(material);sent=true;
                    break;
                }
                default: break;
                }
                if(!sent)return {"The change couldn't be sent."};
                answered();
                return {};
            };
            // Local files the picker has loaded are shown on faces that use their ids, and follow their changes.
            std::uint64_t local_textures_seen=UINT64_MAX,upload_preview_seen=0;
            constexpr session::Uuid upload_preview_id{0x70,0x72,0x69,0x73,0x6d,0x75,0x40,0x70,0x80,0x6c,0x6f,0x61,0x64,0x70,0x72,0x76};
            const auto sync_local_textures=[&] {
                if(!ui)return;
                // The picture about to be uploaded, tried on what is selected (the texture upload window).
                {
                    const auto& upload=ui->upload_on_faces();
                    if(upload.revision!=upload_preview_seen) {
                        upload_preview_seen=upload.revision;
                        const world::WorldScene::LocalImage image{upload_preview_id,upload.image,upload.revision};world_scene.set_local_textures({&image,1});
                    }
                    const auto selected=renderer.selected_object();ui->set_upload_selected(selected.root!=0);
                    world_scene.set_face_preview(upload.image ? upload_preview_id : session::Uuid{},selected,ui->build_edit_parts() ? renderer.selected_part() : 0,
                        picked_key==selected ? std::span<const std::pair<SceneId,std::uint32_t>>(picked_faces) : std::span<const std::pair<SceneId,std::uint32_t>>{});
                }
                const auto local=ui->local_textures();
                if(local->revision()==local_textures_seen)return;
                local_textures_seen=local->revision();
                std::vector<world::WorldScene::LocalImage> images;
                for(const auto& t:local->textures())images.push_back({t.id,t.image,t.revision});
                world_scene.set_local_textures(images);
            };
            // Faces near the camera for the picker's scene source; which of them it may offer is the picker's rule.
            const auto texture_scene=[&] {
                std::vector<picker::SceneFace> faces;
                for(const auto& face:world_scene.nearby_textures(renderer.selected_object(),window.camera.position,32))faces.push_back({face.texture,face.selected});
                return faces;
            };
            // Delete sends a linkset to the Trash when the simulator lets this agent take it, asking first
            // when it is locked, the only copy, or someone else's.
            const auto deletable=[&](const SelectionKey& key)->std::optional<world::WorldScene::EditTarget> {
                if(!online || !locomotion_online || !key.root)return {};
                auto target=world_scene.edit_target(key);
                if(!target || target->attachment || target->root.region!=avatar_region || !build::Editor::deletable(target->flags))return {};
                if(window.rlv_world && (!window.rlv_world->may_rez() || !window.rlv_world->may_edit(target->root.id)))return {};
                return target;
            };
            const auto delete_object=[&](const SelectionKey& key) {
                const auto target=deletable(key);if(!target)return;
                const auto send=[&,root=target->root,key] {
                    if(!online || !locomotion_online)return;
                    const auto inventory=online->inventory();
                    const auto trash=inventory ? inventory->trash_folder() : std::nullopt;
                    const auto folder=trash ? session::parse_uuid(*trash) : std::nullopt;
                    if(!folder)return;
                    session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::remove;edit.object=root;edit.folder=*folder;
                    if(online->edit_object(edit) && renderer.selected_object()==key)renderer.clear_selection();
                };
                const auto warning=build::Editor::delete_warning(target->flags);
                if(warning.empty() || !ui)send();else ui->confirm_object_delete(warning,send);
            };
            // The Create tool, as the reference viewer places a prim: on land the viewer's own hit point
            // is used; on an object the simulator casts the click's ray against that object.
            std::optional<Clock::time_point> create_sent;
            const auto create_at=[&](const Renderer::CameraPick& hit,const Camera& view) {
                if(!online || !locomotion_online || !ui)return;
                const auto shape=ui->build_create_shape();if(!shape)return;
                // Copy selection: the ray below sets the selection's copies down instead of a new prim.
                const auto copy=ui->build_create_copy();
                auto prim=copy ? std::optional<session::ObjectCreate>(session::ObjectCreate{}) : build::new_prim(*shape,std::random_device{}());if(!prim)return;
                std::optional<session::CommerceObject> target;
                if(hit.anchor.id) {
                    target=world_scene.world_part(hit.anchor.id,hit.anchor.lifetime);
                    if(!target || target->region!=avatar_region)return; // nothing is built on avatars or attachments
                }
                const auto offset=session::region_offset(avatar_region,scene_origin);
                const auto region_point=[&](const DirectX::XMFLOAT3& p){return session::Vec3{p.x-offset[0],-p.z-offset[1],p.y};};
                const auto point=region_point(hit.point),eye=region_point(view.position);
                if(point[0]<0 || point[0]>=256 || point[1]<0 || point[1]>=256)return; // only in the agent's region
                const session::Vec3 to{point[0]-eye[0],point[1]-eye[1],point[2]-eye[2]};
                const float distance=std::sqrt(to[0]*to[0]+to[1]*to[1]+to[2]*to[2]);
                if(!(distance>.01f) || distance>127)return;
                const float sy=std::sin(view.yaw),cy=std::cos(view.yaw),sp=std::sin(view.pitch),cp=std::cos(view.pitch);
                const session::Vec3 at{sy*cp,-cy*cp,sp};
                for(unsigned i=0;i<3;++i)prim->ray_start[i]=eye[i]+at[i]*.11f; // just past the near plane
                prim->bypass_raycast=!target;
                for(unsigned i=0;i<3;++i)prim->ray_end[i]=target ? eye[i]+to[i]/distance*128 : point[i];
                if(target)prim->ray_target=target->id;
                if(copy) {
                    const auto targets=copyable_selection();
                    if(targets.empty())return;
                    session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::duplicate_ray;edit.object=targets.front().root;edit.create=*prim;
                    edit.group=online->agent_data().active_group;edit.copy_centers=copy->centers;edit.copy_rotates=copy->rotates;
                    for(const auto& t:targets)edit.locals.push_back(t.root.local);
                    if(!online->edit_object(edit)){ui->set_build_message("Not connected; nothing was sent.");return;}
                    if(!ui->build_keep_create())ui->use_edit_tool();
                    return;
                }
                session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::create;edit.object.region=avatar_region;edit.create=*prim;
                if(!online->edit_object(edit))return;
                // A tree or grass is not selected when it arrives; anything else is, in place of what was.
                if(prim->flags&session::create_selected_flag){renderer.clear_selection();create_sent=Clock::now();}
                if(!ui->build_keep_create())ui->use_edit_tool();
            };
            // Objects dragged from the inventory window onto the world, rezzed where the pointer meets land or an object. As in
            // the reference viewer, on land the simulator's ray is bypassed and the point used; on an object the ray goes on
            // past the hit (it can fall a little short) and is cast against that object only.
            // `entries` from the inventory; or `items` out of the contents of the prim `from`. Not `rez`: into the contents of
            // the object the pointer is on, scripts running unless Ctrl is held.
            struct WorldDrop {std::vector<std::string> entries;std::vector<session::TaskItem> items;session::Uuid from{};bool rez=true,control=false;};
            std::optional<WorldDrop> rez_pending;
            std::vector<session::Uuid> skeleton_resets; // the avatar menu's Reset Skeleton, handed over between frames
            // Where a rez would land: in the agent's region, on land or an object (not an avatar or attachment).
            const auto rez_target=[&](const Renderer::CameraPick& hit,std::optional<session::CommerceObject>& target) {
                if(hit.anchor.id) {
                    target=world_scene.world_part(hit.anchor.id,hit.anchor.lifetime);
                    if(!target || target->region!=avatar_region)return false;
                }
                const auto offset=session::region_offset(avatar_region,scene_origin);
                const float x=hit.point.x-offset[0],y=-hit.point.z-offset[1];
                return x>=0 && x<256 && y>=0 && y<256 && (!window.rlv_world || window.rlv_world->may_rez());
            };
            // Where inventory dropped on an object goes, as in the reference viewer: into the root prim, but with Ctrl held
            // objects, textures, materials, meshes and folders go into the very prim the pointer is on. Without Ctrl those
            // are not for the contents. None unless every entry may go in.
            struct ContentsDrop {build::ContentsController::Target target;SelectionKey key;SceneId part=0;std::vector<std::string> entries;};
            const auto contents_drops=[&](const Renderer::CameraPick& hit,const std::vector<std::string>& entries,bool control) {
                std::vector<ContentsDrop> drops;
                const auto inventory=online ? online->inventory() : nullptr;
                const auto prim=hit.anchor.id ? world_scene.world_part(hit.anchor.id,hit.anchor.lifetime) : std::nullopt;
                const auto key=prim ? world_scene.selection_of(hit.anchor.id) : std::nullopt;
                if(!ui || !inventory || !key || prim->region!=avatar_region)return drops;
                std::array<std::vector<std::string>,2> into; // the root, the prim itself
                for(const auto& id:entries) {
                    const auto item=inventory->item_record(id);const auto task=item ? build::task_item(*item) : std::nullopt;
                    const bool prim_only=!task || task->type==session::asset_object || task->type==session::asset_texture || task->type==session::asset_material || task->type==session::asset_mesh;
                    if(prim_only && !control)return drops;
                    into[prim_only].push_back(id);
                }
                for(unsigned i=0;i<2;++i)if(!into[i].empty()) {
                    const auto target=world_scene.edit_target(*key,i ? hit.anchor.id : 0);
                    if(!target || target->attachment || (window.rlv_world && !window.rlv_world->may_edit(target->root.id)) ||
                       !ui->may_drop_into(into[i],target->flags,false)){drops.clear();return drops;}
                    drops.push_back({{target->root,target->flags,false},*key,i ? hit.anchor.id : SceneId{0},std::move(into[i])});
                }
                return drops;
            };
            std::optional<Renderer::Selected> drop_outlined; // the object under a drag that would go into it
            // The marker shown while an object is dragged over the world: the last pick under the pointer, picked again when
            // the pointer moves (a camera pick waits for the GPU, so not every frame).
            // The same target shows where the Create tool would make its prim, with a ghost of that prim on it.
            struct RezMarker {
                std::optional<DirectX::XMFLOAT3> point;bool allowed=false,picking=false,ghost=false;std::array<int,2> pixel{-1,-1};Clock::time_point asked{};
                std::string shape;session::ObjectCreate prim;std::vector<DirectX::XMFLOAT3> triangles; // the ghost, made once per shape
                // Where it is drawn: eased toward `point` each frame, since picks land only every few frames.
                std::optional<DirectX::XMFLOAT3> shown;Clock::time_point drawn{};
            } rez_marker;
            // Build mode's surface snap has a camera pick on its way (Editor::take_surface_pick).
            bool surface_picking=false;
            const auto rez_at=[&](const Renderer::CameraPick& hit,const Camera& view,const WorldDrop& drop) {
                if(!online || !locomotion_online)return;
                const auto inventory=online->inventory();if(!inventory)return;
                if(!drop.rez) {
                    for(const auto& into:contents_drops(hit,drop.entries,drop.control))
                        if(build_contents.drop(into.target,into.entries,!drop.control) && ui && renderer.selected_object()==into.key)ui->show_build_contents();
                    return;
                }
                std::optional<session::CommerceObject> target;
                if(!rez_target(hit,target))return;
                const auto offset=session::region_offset(avatar_region,scene_origin);
                const auto region_point=[&](const DirectX::XMFLOAT3& p){return session::Vec3{p.x-offset[0],-p.z-offset[1],p.y};};
                const auto point=region_point(hit.point),eye=region_point(view.position);
                unsigned sent=0;
                auto items=drop.items;
                for(const auto& id:drop.entries) {
                    const auto found=inventory->resolve_item(id);
                    const auto item=found ? build::task_item(*found) : std::nullopt;
                    if(item && item->type==session::asset_object && !(rlv_parts && !rlv_parts->wardrobe.may_let_go(found->id)))items.push_back(*item);
                }
                for(const auto& item:items) {
                    session::TaskRequest request;request.kind=session::TaskRequest::Kind::rez_object;request.object.region=avatar_region;
                    auto& rez=request.rez;rez.item=item;rez.from_task=drop.from;rez.ray_start=eye;rez.bypass_raycast=!target;
                    for(unsigned i=0;i<3;++i)rez.ray_end[i]=target ? point[i]+(point[i]-eye[i]) : point[i];
                    if(target)rez.ray_target=target->id;
                    rez.rez_selected=ui && ui->build_mode();
                    // A no-copy object leaves the inventory when it is rezzed.
                    rez.remove_item=drop.from==session::Uuid{} && !(item.owner_mask&session::permission_copy);
                    if(online->task_request(request) && ++sent>=8)break;
                }
            };
            // Take moves a linkset into the Objects folder (owner, or allowed to modify it); Take Copy copies it there
            // and leaves it (allowed to copy). The simulator checks again.
            const auto take_object=[&](const SelectionKey& key,bool copy) {
                if(!online || !locomotion_online || !key.root)return;
                const auto target=world_scene.edit_target(key);
                if(!target || target->attachment || target->root.region!=avatar_region)return;
                const auto inventory=online->inventory();
                const auto folder=inventory ? inventory->folder_for_asset(6) : std::nullopt;
                if(!folder)return;
                session::ObjectEdit edit;edit.kind=session::ObjectEdit::Kind::remove;edit.object=target->root;edit.folder=*folder;
                edit.destination=copy ? session::derez_take_copy : session::derez_take;
                if(online->edit_object(edit) && !copy && renderer.selected_object()==key)renderer.clear_selection();
            };
            // The ground under a pixel: the drawn camera's ray marched over the agent's region's heights, then narrowed.
            window.land_menu=[&](int x,int y,bool held) {
                if(!ui || !online || !locomotion_online || !avatar_region)return;
                const auto ground=world_worker.terrain(avatar_region);const auto view=renderer.drawn_camera();
                if(!ground || !view)return;
                const auto far_point=camera_surface(*view,x,y,.5f,renderer.width(),renderer.height());
                if(!far_point)return;
                const auto offset=session::region_offset(avatar_region,scene_origin);
                // Renderer space is (x, z, -y) of the scene's; the region's own coordinates are offset from the scene's.
                const auto local=[&](const DirectX::XMFLOAT3& p){return session::Vec3{p.x-offset[0],-p.z-offset[1],p.y-offset[2]};};
                const auto origin=local(view->position),toward=local(*far_point);
                session::Vec3 direction{toward[0]-origin[0],toward[1]-origin[1],toward[2]-origin[2]};
                const float length=std::sqrt(direction[0]*direction[0]+direction[1]*direction[1]+direction[2]*direction[2]);
                if(!(length>0))return;
                for(auto& d:direction)d/=length;
                const auto at=[&](float t){return session::Vec3{origin[0]+direction[0]*t,origin[1]+direction[1]*t,origin[2]+direction[2]*t};};
                const auto below=[&](float t)->std::optional<bool> {
                    const auto p=at(t);if(p[0]<0 || p[1]<0 || p[0]>=256 || p[1]>=256)return std::nullopt;
                    const auto h=ground->height_at(p[0],p[1]);return h ? std::optional(p[2]<=*h) : std::nullopt;
                };
                float previous=0;
                for(float t=.25f;t<=std::min(view->draw_distance,1024.f);t+=.25f) {
                    const auto under=below(t);
                    if(under && *under) {
                        float low=previous,high=t;
                        for(int i=0;i<12;++i){const float mid=(low+high)*.5f;const auto m=below(mid);if(m && *m)high=mid;else low=mid;}
                        auto hit=at(high);
                        if(const auto h=ground->height_at(hit[0],hit[1]))hit[2]=*h;
                        ui->show_land_menu(x,y,hit,held);
                        return;
                    }
                    previous=t;
                }
            };
            window.offer_object_delete=[&](const SelectionKey& key) {
                if(!ui)return;
                if(deletable(key))ui->set_delete_action([&,key]{delete_object(key);});
                const auto target=online && locomotion_online && key.root ? world_scene.edit_target(key) : std::nullopt;
                if(!target || target->attachment || target->root.region!=avatar_region)return;
                const bool take=(target->flags&(world::object_you_owner_flag|world::object_modify_flag))!=0;
                const bool copy=(target->flags&world::object_copy_flag)!=0;
                if(window.rlv_world && !window.rlv_world->may_reach(target->root.id))return;
                ui->set_take_actions(take ? std::function<void()>([&,key]{take_object(key,false);}) : std::function<void()>{},
                                     copy ? std::function<void()>([&,key]{take_object(key,true);}) : std::function<void()>{});
            };
            window.delete_selected=[&] {if(!build_editor.dragging())delete_object(renderer.selected_object());};
            window.gesture_key=[&](unsigned virtual_key,bool down) {
                const auto key=gesture::key_from_virtual(virtual_key);
                if(key==gesture::no_key || !online || !locomotion_online || rlv_engine.held(rlv::Behaviour::sendgesture))return false;
                const auto mask=gesture_mask();
                if(!down) {gesture_player.key_released(key,mask);return false;}
                // A gesture held at its key-release wait is not started again by the same key.
                if(gesture_player.waiting_for_key(key,mask))return true;
                auto gesture=gesture::trigger_key(gesture_library.active(),key,mask,gesture_random);
                if(!gesture)return false;
                gesture_player.play(std::move(gesture),true,std::chrono::steady_clock::now());return true;
            };
            std::shared_ptr<const avatar::AvatarFrame> controller_frame;
            bool local_typing_animation=false;
            std::uint64_t typing_epoch=0;
            std::map<session::Uuid,bool> remote_typing;
            std::vector<session::Uuid> typing_avatars; // everyone typing in local chat now, for the mini radar
            const auto update_audio=[&](const Camera& camera) {
                const bool local_typing=online && locomotion_online && ui && ui->typing() &&
                    GetForegroundWindow()==window.handle && controller_frame && !controller_frame->failed && controller_frame->find(self_id);
                if (local_typing && !local_typing_animation && online->set_typing(true)) {
                    online->start_animation(ao::Controller::stock(20)); local_typing_animation=true;
                }
                else if (!local_typing && local_typing_animation) {
                    if (online) { online->set_typing(false); online->finish_animation(ao::Controller::stock(20)); }
                    local_typing_animation=false;
                }
                if (!online || !locomotion_online || !controller_frame || controller_frame->failed) {
                    remote_typing.clear(); typing_epoch=0;
                    if (online) online->poll_typing();
                } else {
                    if (typing_epoch!=controller_frame->epoch) { remote_typing.clear(); typing_epoch=controller_frame->epoch; }
                    for (const auto& event : online->poll_typing()) {
                        if (event.source==session::Uuid{} || event.source==self_id) continue;
                        if (remote_typing.size()>=4096 && !remote_typing.contains(event.source)) continue;
                        remote_typing[event.source]=event.type==4 && event.audible!=255;
                    }
                }
                const float cp=std::cos(camera.pitch);
                const std::array<float,3> listener{camera.position.x,camera.position.y,camera.position.z};
                const std::array<float,3> forward{std::sin(camera.yaw)*cp,std::sin(camera.pitch),std::cos(camera.yaw)*cp};
                std::vector<Audio::Emitter> emitters;
                typing_avatars.clear();
                if (online && locomotion_online && controller_frame && !controller_frame->failed) {
                    const auto typing_id=ao::Controller::stock(20);
                    for (const auto& actor : controller_frame->avatars) {
                        if (!actor || !actor->pose) continue;
                        const auto signal=remote_typing.find(actor->id);
                        const bool typing=actor->id==self_id ? local_typing : signal!=remote_typing.end() ? signal->second :
                            actor->animations && std::any_of(actor->animations->playing.begin(),actor->animations->playing.end(),
                                [&](const auto& animation) { return animation.id==typing_id; });
                        if (!typing) continue;
                        typing_avatars.push_back(actor->id);
                        const auto pose=actor->motion.valid ? avatar::evaluate_root(actor->motion,root_target,avatar_target) : *actor->pose;
                        const std::array<float,3> p{pose.position[0],pose.position[2],-pose.position[1]};
                        const float dx=p[0]-listener[0],dy=p[1]-listener[1],dz=p[2]-listener[2];
                        if (dx*dx+dy*dy+dz*dz<=32.f*32.f) emitters.push_back({actor->id,p});
                    }
                }
                audio.update_typing(listener,forward,emitters);
                {
                    bool flying=false;float speed=0;
                    if (online && locomotion_online && controller_frame && !controller_frame->failed && window.character.flying())
                        if (const auto* me=controller_frame->find(self_id);me && me->root && me->root->description.parent_id==0) {
                            const auto& m=me->motion;const auto v=m.observed ? m.travel : m.kinematics.velocity.value_or(world::Vec3{});
                            flying=true;speed=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
                        }
                    audio.update_flying(flying,speed);
                }
                if (online && locomotion_online) {
                    if (const auto active=online->active_gestures();active.revision!=gesture_revision) {
                        gesture_revision=active.revision;gesture_library.set_active(active.items);
                    }
                    gesture_library.update();
                    // RLV's @sendgesture: none starts (a trigger word is then plain text), and one that plays ends here.
                    if (rlv_engine.held(rlv::Behaviour::sendgesture)) {gesture_player.stop();gesture_play_pending.reset();}
                    if (gesture_play_pending) {
                        if (auto gesture=gesture_library.asset(*gesture_play_pending)) {gesture_player.play(std::move(gesture),false,std::chrono::steady_clock::now());gesture_play_pending.reset();}
                        else if (std::chrono::steady_clock::now()-gesture_play_since>std::chrono::seconds(20)) gesture_play_pending.reset();
                    }
                    // Activating a gesture turned off others with its trigger or key.
                    if (auto displaced=gesture_library.take_displaced();!displaced.empty()) online->deactivate_gestures(displaced);
                    if (gesture_library.revision()!=gesture_shown_revision) {gesture_shown_revision=gesture_library.revision();if(ui)ui->gestures_changed();}
                    const auto* self_actor=controller_frame && !controller_frame->failed ? controller_frame->find(self_id) : nullptr;
                    gesture_sound_at.reset();
                    if (self_actor && self_actor->pose) {
                        const auto offset=session::region_offset(avatar_region,scene_origin);
                        const auto& p=self_actor->pose->position;
                        gesture_sound_at=session::Vec3{p[0]-offset[0],p[1]-offset[1],p[2]};
                    }
                    gesture_player.update(std::chrono::steady_clock::now(),[&](const session::Uuid& id) {
                        return self_actor && self_actor->animations && std::any_of(self_actor->animations->playing.begin(),self_actor->animations->playing.end(),
                            [&](const auto& animation){return animation.id==id;});
                    });
                } else gesture_player.clear();
                if (ui) audio.set_volumes(ui->audio_volumes());
                if (online) world_worker.submit_sounds(online->poll_sounds());
                world_sounds.update(world_worker.take_sounds(),world_worker.sound_positions());
            };
            double replay_target=0;
            avatar::benchmark::Crowd crowd(avatar_copies);
            std::ofstream avatar_metrics;
            if(!metrics.empty()) {
                avatar_metrics.open(metrics.string()+".avatars.csv");check(bool(avatar_metrics),"avatar metrics could not be created");
                avatar_metrics<<"frame,avatars,ready,workers,jobs,estimate_ms,gather_ms,worker_cpu_ms,join_ms,publication_ms,decoding,decode_queued,fetching,fetch_queued,automatic,adaptive,requested_lod0,requested_lod1,requested_lod2,requested_lod3,resident_lod0,resident_lod1,resident_lod2,resident_lod3,lod_pending,lod_fallbacks,components,vertices,triangles,pending,failed,clips_pending,clips_failed,constraints_applied,constraints_pending,constraints_masked,procedural_cpu_ms,hud_components,look_targets\n";
            }
            const auto record_avatar_metrics=[&](std::uint64_t frame,const streaming::AssetClient& assets,const avatar::AvatarRenderFrame& rendered) {
                if(!avatar_metrics.is_open())return;
                auto hud_count=std::count_if(rendered.draws.begin(),rendered.draws.end(),[](const auto& draw){return draw.content->hud;});
                for(const auto& group:rendered.groups)hud_count+=std::count_if(group.draws.begin(),group.draws.end(),[](const auto& draw){return draw.content->hud;});
                const auto& a=avatars.stats();const auto p=assets.stats();
                avatar_metrics<<frame<<','<<a.avatars<<','<<a.ready<<','<<a.work.workers<<','<<a.work.jobs<<','<<a.estimated_ms
                    <<','<<a.gather_ms<<','<<a.work.worker_ms<<','<<a.work.wait_ms<<','<<a.publication_ms
                    <<','<<p.decoding<<','<<p.decode_queued<<','<<p.fetching<<','<<p.fetch_queued<<','<<a.automatic<<','<<a.adaptive;
                for(const auto count:a.requested_lods)avatar_metrics<<','<<count;
                for(const auto count:a.resident_lods)avatar_metrics<<','<<count;
                avatar_metrics<<','<<a.lod_pending<<','<<a.lod_fallbacks<<','<<a.components<<','<<a.vertices<<','<<a.triangles
                    <<','<<a.pending<<','<<a.failed<<','<<a.clips_pending<<','<<a.clips_failed
                    <<','<<a.constraints_applied<<','<<a.constraints_pending<<','<<a.constraints_masked<<','<<a.pose.procedural_ms
                    <<','<<hud_count
                    <<','<<rendered.look_targets.size()<<'\n';
            };
            // Changing the preview is only legal between avatar frames; UI events can arrive while one is in flight.
            std::optional<std::optional<session::Uuid>> pending_preview;
            // Build mode has one of the agent's own worn attachments selected: its avatar's animations hold still so the
            // attachment does not move under the handles (as last seen by the build window's update; HUDs do not count).
            bool editing_worn=false;
            // The coordinator call of a deferred begin, with everything it needs held by value.
            std::function<void()> deferred_begin;
            // `lead`: seconds until the frame these poses will be shown in is expected to start.
            // `defer`: do the main-thread part now and leave the coordinator call in deferred_begin.
            const auto begin_avatars=[&](const streaming::AssetClient& client,double lead=0,bool defer=false) {
                if(pending_preview) {avatars.set_preview_animation(*pending_preview);pending_preview.reset();}
                avatars.set_preview_hold(ui ? ui->animation_hold() : std::nullopt);
                avatars.set_frozen(editing_worn ? self_id : session::Uuid{});
                avatars.set_pose_hold(pose_studio.wants_skeleton(),pose_studio.hold());
                avatar_previews.set_self(self_id);
                if(const bool frozen=ui && ui->world_frozen();frozen!=world_frozen) {
                    world_frozen=frozen;freeze_animation_clock(frozen);
                    frozen_day=std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
                }
                auto changes=avatar_previews.changes(crowd.changes(world_worker.take_avatars()));
                if(online && changes.frame) {
                    if(const auto revision=online->block_revision();revision!=blocked_revision){blocked_revision=revision;blocked_people=online->blocked_avatars();blocked_source.reset();}
                    if(!blocked_people.empty()) {
                        if(changes.frame!=blocked_source) {
                            blocked_source=changes.frame;
                            const auto hidden=[&](const auto& input){return !input->preview && std::binary_search(blocked_people.begin(),blocked_people.end(),input->control ? input->wearer : input->id);};
                            if(std::any_of(changes.frame->avatars.begin(),changes.frame->avatars.end(),hidden)) {
                                auto copy=std::make_shared<avatar::AvatarFrame>(*changes.frame);std::erase_if(copy->avatars,hidden);blocked_frame=std::move(copy);
                            } else blocked_frame=changes.frame;
                        }
                        changes.frame=blocked_frame;
                    }
                }
                // Frozen: animation commands are dropped; the live frame's animation lists restart them when the freeze ends.
                const bool held=world_frozen && avatar_frame_shown;
                if(held) {changes.frame=avatar_frame_shown;changes.commands.clear();}
                avatar_frame_shown=changes.frame;frame_linksets=changes.frame ? changes.frame->linksets : nullptr;
                if(changes.frame && !held) {
                    if(avatar_epoch!=changes.frame->epoch) {avatar_epoch=changes.frame->epoch;avatar_target=root_target=0;window.character.reset();}
                    const double observed=double(changes.frame->time_us)*1e-6;
                    const double target=(timed_replay || replay_time) ? replay_target : observed+(world_replay.empty() ? std::max(0.,std::chrono::duration<double>(Clock::now()-changes.frame->observed).count())+lead : 1.);
                    avatar_target=std::max({avatar_target,observed,target});
                    double motion_limit=avatar_target;
                    if(online && world_replay.empty()) {
                        const auto received=online->last_packet();
                        motion_limit=received==Clock::time_point{} ? observed :
                            observed+std::chrono::duration<double>(received+std::chrono::seconds(2)-changes.frame->observed).count();
                    }
                    root_target=std::max(root_target,std::min(avatar_target,motion_limit));
                    // A sample is first drawn some time after it arrived: tell the world worker how far the roots
                    // have been drawn, so the next sample carries on from there. Live only; a replay keeps its own times.
                    if(online && world_replay.empty() && !timed_replay && !replay_time) world_worker.set_avatars_shown(root_target);
                }
                controller_frame=changes.frame;
                if(ui && world_replay.empty()) {
                    ao::Controller::Context context;const auto* self=controller_frame?controller_frame->find(self_id):nullptr;
                    context.online=online && locomotion_online && self && self->root && !controller_frame->failed;
                    if(context.online) {
                        context.animations=self->animations.get();context.region=self->root->description.region;
                        context.seated=self->root->description.parent_id!=0;context.airborne=window.character.flying();context.grounded=window.character.grounded();
                        context.travelling=self->motion.observed && std::hypot(self->motion.travel[0],self->motion.travel[1])>.5f;
                        if(self->pose)context.below_water=self->pose->position[2]<0; // UI applies the current region water height.
                        if(context.seated && context.animations)for(const auto& source:context.animations->sources)
                            if(source!=self_id && std::none_of(self->attachments.begin(),self->attachments.end(),[&](const auto& object){return object && object->description.global_id==source;}))context.scripted_sit=true;
                    }
                    ui->update_ao(context);
                }
                std::optional<avatar::QualityView> view;
                const auto camera=window.camera_smoothing.view(window.camera);
                if(adaptive)view=avatar::QualityView{camera.position,camera.yaw,camera.pitch,float(std::max(1u,window.width))/std::max(1u,window.height),std::max(1u,window.height),graphics.draw_distance,graphics.avatar_detail,avatar_lod_by_distance,avatar_lod_hold};
                const auto hover=online?online->hover_height():session::Session::HoverHeight{};
                avatars.set_hover_height(hover.avatar,hover.height);
                for(const auto& avatar:std::exchange(skeleton_resets,{}))avatars.reset_skeleton(avatar);
                // Photo mode's Eye contact: every avatar's eyes on the camera (render axes to Second Life's).
                avatars.set_eye_contact(ui && ui->photo_eye_contact() ?
                    std::optional<DirectX::XMFLOAT3>{DirectX::XMFLOAT3{camera.position.x,-camera.position.z,camera.position.y}} : std::nullopt);
                // Auto hover height from shoes: the hover height window's attachment list, and a measurement it asked for.
                if(ui && ui->shoe_height_open()) {
                    ui->set_worn_attachments(avatars.worn_attachments(hover.avatar));
                    if(const auto attachment=ui->take_shoe_request())ui->finish_shoe_height(avatars.measure_sole(hover.avatar,*attachment));
                }
                // The worn attachments window lists whoever it was opened for.
                if(ui)if(const auto shown=ui->worn_attachments_avatar())ui->set_avatar_attachments(avatars.worn_attachments(*shown));
                // Layers over the skin while skin is shaded or shown; openness only feeds light through thin skin: measure nothing that will not show.
                avatars.set_skin_outfit(graphics.skin.enabled || graphics.skin.show,graphics.skin.enabled && graphics.skin.outfit && graphics.skin.transmission>0);
                avatars.set_physics(graphics.avatar_physics);avatars.set_shadow_copies(graphics.shadows.avatar_lod);
                const avatar::HudContext hud{self_id,float(std::max(1u,window.width))/std::max(1u,window.height)};
                if(!defer) {
                    avatars.begin(std::move(changes),client,avatar_target,root_target,view,hud,renderer.impostor_avatars(),renderer.impostor_refreshes());
                    return;
                }
                // The renderer rewrites its impostor lists while it draws: copy them.
                const auto full=renderer.impostor_avatars(),refresh=renderer.impostor_refreshes();
                deferred_begin=[&avatars,changes=std::move(changes),client,target=avatar_target,root=root_target,view,hud,
                                impostors=std::vector<SceneId>(full.begin(),full.end()),
                                refreshes=std::vector<SceneId>(refresh.begin(),refresh.end())]() mutable {
                    avatars.begin(std::move(changes),client,target,root,view,hud,impostors,refreshes);
                };
            };
            const auto observe_avatars=[&]() -> std::shared_ptr<const avatar::AvatarFrame> {
                auto live=avatar_previews.frame(crowd.frame(world_worker.latest_avatars()));
                return world_frozen && avatar_frame_shown ? avatar_frame_shown : live;
            };
            auto last_character_update=Clock::now();
            // The agent's avatar as drawn (renderer axes) while the camera follows it: camera smoothing eases relative to it.
            std::optional<DirectX::XMFLOAT3> camera_subject;
            // Seated in mouselook: the agent's frame in the region (seat times the mouse's turn), the camera the simulator
            // is told of in place of the drawn view, which follows the head's animation.
            std::optional<world::Rotation> mouselook_frame;
            const auto update_character=[&]() -> std::optional<session::AgentInput> {
                camera_subject.reset();mouselook_frame.reset();
                const auto now=Clock::now();
                window.self_eyes.reset();if(rlv_parts) {rlv_parts->view.set_body({});rlv_parts->vision.set_places({});}
                update_hud_touch(window,locomotion_online,std::chrono::duration<double>(now.time_since_epoch()).count());
                const float movement_delta=std::chrono::duration<float>(now-last_character_update).count();last_character_update=now;
                const auto* self=controller_frame ? controller_frame->find(self_id) : nullptr;
                if (ui && self && self->root && self->pose && !controller_frame->failed) {
                    const auto pose=self->motion.valid ? avatar::evaluate_root(self->motion,root_target,avatar_target) : *self->pose;
                    auto position=pose.position;
                    const auto offset=session::region_offset(avatar_region,scene_origin);
                    position[0]-=offset[0];position[1]-=offset[1];
                    ui->set_location_position(position);
                    {const auto& q=pose.rotation;ui->set_location_facing({1-2*(q[1]*q[1]+q[2]*q[2]),2*(q[0]*q[1]+q[3]*q[2]),2*(q[0]*q[2]-q[3]*q[1])});}
                    ui->set_agent_region(avatar_region);
                }
                if (crossing_controller && online && locomotion_online && (!self || !self->root || !self->pose)) return {};
                if(!online || !locomotion_online || !world_replay.empty() || !self || !self->root || !self->pose || controller_frame->failed) {
                    if(window.character.active()) {
                        set_mouselook(window,false);
                        session::AgentInput stopped;if(online)online->set_agent_input(stopped);window.character.reset();
                        end_free_drag(window,false);window.free_camera.reset();window.camera_smoothing.reset();
                        window.left_pending=window.left_dragging=window.right_pending=window.right_dragging=false;
                        if(GetCapture()==window.handle)ReleaseCapture();
                    }
                    return {};
                }
                bool body_turning=false;
                const auto physical=self->motion.valid ? avatar::evaluate_root(self->motion,root_target,avatar_target,&body_turning) : *self->pose;
                {
                    const auto& m=self->motion;const auto& q=m.sample.rotation;const auto& v=m.kinematics.velocity;
                    self_motion.self_x=physical.position[0];self_motion.self_y=physical.position[1];self_motion.self_z=physical.position[2];
                    self_motion.self_yaw=2.*std::atan2(physical.rotation[2],physical.rotation[3]);
                    self_motion.self_heading=std::atan2(2.*(q[0]*q[1]+q[3]*q[2]),1.-2.*(q[1]*q[1]+q[2]*q[2]));
                    self_motion.self_speed=v ? std::hypot((*v)[0],(*v)[1]) : 0.;self_motion.self_sample_time=m.time;self_motion.self_root_target=root_target;
                    const auto& a=m.kinematics.acceleration;const auto& plane=m.kinematics.collision_plane;const auto& at=self->root->local.position;
                    self_motion.self_sample_z=m.sample.position[2];self_motion.self_velocity_z=v ? (*v)[2] : 0.;self_motion.self_acceleration_z=a ? (*a)[2] : 0.;
                    self_motion.self_seated=m.seated ? 1. : 0.;
                    self_motion.self_ground=!m.seated && plane && (*plane)[2]>.1f ? ((*plane)[3]-(*plane)[0]*at[0]-(*plane)[1]*at[1])/(*plane)[2] : 0.;
                    self_motion.self_sample_x=m.sample.position[0];self_motion.self_sample_y=m.sample.position[1];
                    self_motion.self_velocity_x=v ? (*v)[0] : 0.;self_motion.self_velocity_y=v ? (*v)[1] : 0.;
                    self_motion.self_acceleration_x=a ? (*a)[0] : 0.;self_motion.self_acceleration_y=a ? (*a)[1] : 0.;
                    self_motion.self_in_air=m.in_air ? 1. : 0.;self_motion.self_finished=0;
                    self_motion.self_observed=m.observed ? 1. : 0.;self_motion.self_travel_x=m.travel[0];self_motion.self_travel_y=m.travel[1];
                    std::uint64_t states=0;std::uint32_t newest=0;std::size_t count=0;
                    if(self->animations)for(const auto& playing:self->animations->playing) {
                        const int s=ao::Controller::state_for(playing.id);states|=std::uint64_t(1)<<(s<0 ? 30 : s);
                        if(!count || world::newer(playing.sequence,newest))newest=playing.sequence;
                        ++count;
                    }
                    self_motion.self_animation_states=double(states);self_motion.self_animation_count=double(count);self_motion.self_animation_sequence=double(newest);
                }
                {
                    // The eyes, for photo mode's lens: region axes (z up) to the camera's (y up).
                    using namespace DirectX;
                    const auto head=window.self_head.value_or(avatar::SelfHead{{0,0,.75f}});
                    XMFLOAT3 eyes;
                    XMStoreFloat3(&eyes,XMVectorSet(physical.position[0],physical.position[1],physical.position[2],0)+
                        XMVector3Rotate(XMLoadFloat3(&head.eyes),XMVectorSet(physical.rotation[0],physical.rotation[1],physical.rotation[2],physical.rotation[3])));
                    window.self_eyes=XMFLOAT3{eyes.x,eyes.z,-eyes.y};
                }
                window.character.bind(self->lifetime,physical,self->root->description.region==avatar_region && crossing_controller);
                if (self->root->description.region==avatar_region) crossing_controller=false;
                window.character.observe(*self->root,self->animations.get());self_motion.self_grounded=window.character.grounded() ? 1. : 0.;
                if(ui) window.character.settings.shoulder=ui->shoulder_camera();
                if(const auto& rig=rlv_parts->view.rig();rig!=window.character.settings.rig) {
                    // Offsets are for the usual distance; the person's zoom is back when they end.
                    auto& settings=window.character.settings;
                    if(!settings.rig) {rlv_zoom=settings.distance;settings.distance=CharacterController::Settings{}.distance;}
                    else if(!rig)settings.distance=std::exchange(rlv_zoom,std::nullopt).value_or(settings.distance);
                    settings.rig=rig;
                }
                LocomotionInput input;input.enabled=!world_frozen && !window.posing && !window.minimized && GetForegroundWindow()==window.handle && !(window.ui && window.ui->keyboard_captured());
                // Keys an action has (Freeze world's F while Photo is open, a key bound to anything) do not move the avatar.
                const auto down=[&window](int key){return polled_key(window,key);};
                input.fly=(down('F') || down(VK_HOME)) && !down(VK_MENU) && !down(VK_CONTROL) && !down(VK_SHIFT);
                input.toggle_run=std::exchange(window.toggle_run_pending,false);
                // Ctrl+key is a shortcut (Ctrl+W closes a window), never movement: the key can read as held a frame before
                // the interface sees the shortcut, and that one frame would pull the camera back to the avatar.
                if(input.enabled && !down(VK_CONTROL)) {
                    input.forward=down('W') || down(VK_UP);input.back=down('S') || down(VK_DOWN);input.left=down('A');input.right=down('D');
                    input.turn_left=down(VK_LEFT);input.turn_right=down(VK_RIGHT);input.slide=down(VK_SHIFT);
                    // E over the inventory is its own key (open or close a folder): no jump, and the camera stays where it is.
                    input.jump=(down('E') && !(window.ui && window.ui->inventory_hotkey_ready('E'))) || down(VK_PRIOR);input.crouch=down('C') || down(VK_NEXT);
                    input.stop=down(VK_SPACE);
                }
                if(input.enabled && (input.forward || input.back || input.left || input.right || input.turn_left || input.turn_right || input.jump || input.crouch || input.fly || input.stop)) {
                    end_free_drag(window,false);return_to_avatar(window);
                }
                // Movement waits until the camera is back on the avatar; keys still held then start it, released ones never do.
                if(window.free_camera.active() || window.free_camera.returning())
                    input.forward=input.back=input.left=input.right=input.turn_left=input.turn_right=input.jump=input.crouch=input.fly=input.stop=false;
                const bool seated=self->root->description.parent_id!=0;window.seated=seated;
                const auto script_controls=online->script_controls();
                window.character.set_script_controls(script_controls.held(),script_controls.taken,window.script_camera.following() || window.script_camera.seat_camera());
                if(window.rlv_world) {
                    const auto held=window.rlv_world->moves();
                    window.character.set_limits({held.no_fly,held.no_jump,held.no_temporary_run,held.no_always_run});
                }
                auto state=window.character.update(physical,input,seated,movement_delta);
                const float facing=2.f*std::atan2(state.body_rotation[2],state.body_rotation[3]);
                world_worker.set_self_facing(self->root->description.parent_id ? std::nullopt : std::optional<float>(facing));
                if(rlv_engine.enabled()) {
                    // Where RLV measures the camera from.
                    const auto rest=rlv_parts->view.camera_rest();const auto& p=physical.position;
                    const float yaw=seated ? 2.f*std::atan2(physical.rotation[2],physical.rotation[3]) : facing,c=std::cos(yaw),s=std::sin(yaw);
                    rlv_parts->view.set_body(rlv::View::Body{*window.self_eyes,
                        {p[0]+c*rest[0]-s*rest[1],p[2]+window.character.settings.focus_height+rest[2],-(p[1]+s*rest[0]+c*rest[1])},{p[0],p[2],-p[1]}});
                    rlv_parts->vision.set_places(rlv::Vision::Places{{p[0],p[2],-p[1]},*window.self_eyes});
                }
                // Turning in place: the reference viewer sets TURN_LEFT/RIGHT while the body is in a turn toward its facing,
                // which is when the simulator plays its turn animations (and an animation overrider its own). Never from the
                // angle alone: the hips hold up to 1.5 degrees off their facing, and a turn set there never ended.
                if(!self->root->description.parent_id && !(state.controls&(session::control_forward|session::control_back|session::control_up|session::control_down|session::control_fly))) {
                    const float drawn=2.f*std::atan2(physical.rotation[2],physical.rotation[3]);
                    state.controls|=window.character.turn_controls(body_turning,std::remainder(facing-drawn,2.f*std::numbers::pi_v<float>));
                }
                self_motion.self_controls=double(state.controls);
                // Scripted cameras (script_camera.h): llSetCameraParams' follow camera, else the seat's camera offsets.
                for(const auto& change:online->poll_follow_cams())window.script_camera.apply(change);
                for(const auto& sit:online->poll_sit_responses())window.script_camera.seat(sit);
                {
                    // As the reference viewer's getOffObject: standing up (or moving to another seat) turns off the cameras
                    // the seat's linkset turned on, and the vehicle keys with them, at once. The seat is known by its id,
                    // which a vehicle keeps across region crossings (World::full); while the avatar's link to it waits for
                    // the seat in the new region, the seat is unchanged.
                    const auto in=[](const std::vector<session::Uuid>& ids,const session::Uuid& id){return std::find(ids.begin(),ids.end(),id)!=ids.end();};
                    const auto gone=[&](const session::Uuid& id){return in(window.camera_seen,id) && !world_scene.has_prim(id);};
                    const SceneId seat=seated ? self->root->parent : 0;
                    auto& held=window.camera_seat;
                    if(held && (!seated || (seat && seat!=held))) {
                        const auto left=world_scene.linkset_prims(held);
                        const auto kept=seat ? world_scene.linkset_prims(seat) : std::vector<session::Uuid>{};
                        window.script_camera.release([&](const session::Uuid& id){return (in(left,id) && !in(kept,id)) || (!seated && gone(id));});
                        held=0;
                    }
                    if(seat)held=seat;
                    // As the reference does when an object is killed or detached: a camera whose prim has left the scene (a
                    // vehicle derezzed, an attachment taken off) goes off. The scene is looked through twice a second, and
                    // only a prim once seen there counts.
                    window.camera_check+=movement_delta;
                    if(window.camera_check>=.5f && world_scene.active()) {
                        window.camera_check=0;
                        window.script_camera.release(gone);
                        for(const auto& id:window.script_camera.sources())if(!in(window.camera_seen,id) && world_scene.has_prim(id))window.camera_seen.push_back(id);
                        std::erase_if(window.camera_seen,[&](const session::Uuid& id){return !in(window.script_camera.sources(),id);});
                    }
                }
                std::optional<world::Pose> seat_root;
                if(seated) {
                    // The seat's linkset root: the avatar's drawn pose less its place on that root.
                    const auto& local=self->root->local;
                    const auto rotation=world::multiply(physical.rotation,{-local.rotation[0],-local.rotation[1],-local.rotation[2],local.rotation[3]});
                    const auto offset=world::rotate(rotation,local.position);
                    seat_root=world::Pose{{physical.position[0]-offset[0],physical.position[1]-offset[1],physical.position[2]-offset[2]},rotation};
                }
                if(const auto view=window.script_camera.update({physical.position,seated ? physical.rotation : state.body_rotation},seat_root,
                                                               session::region_offset(avatar_region,scene_origin),state.camera.position,movement_delta)) {
                    auto& camera=state.camera;camera.position=view->position;
                    const float dx=view->focus[0]-view->position[0],dy=view->focus[1]-view->position[1],dz=view->focus[2]-view->position[2];
                    const float length=std::sqrt(dx*dx+dy*dy+dz*dz),flat=std::hypot(dx,dy);
                    if(length>1e-3f && flat>1e-4f) {
                        camera.at={dx/length,dy/length,dz/length};camera.left={-dy/flat,dx/flat,0};
                        camera.up={-camera.at[0]*camera.at[2]/(flat/length),-camera.at[1]*camera.at[2]/(flat/length),flat/length};
                        window.character.align(std::atan2(dy,dx));
                    }
                }
                if(window.character.mouselook()) {
                    using namespace DirectX;
                    // From the head, just in front of the eyes (about at the nose). Standing, the view is level and
                    // looks where the mouse turned it; seated, the mouse turns it from where the head looks, tilt and all.
                    const auto body=XMVectorSet(physical.rotation[0],physical.rotation[1],physical.rotation[2],physical.rotation[3]);
                    const auto head=window.self_head.value_or(avatar::SelfHead{{0,0,.75f}});
                    const auto rotation=XMQuaternionMultiply(XMLoadFloat4(&head.rotation),body);
                    const auto eye=XMVectorSet(physical.position[0],physical.position[1],physical.position[2],0)+
                        XMVector3Rotate(XMLoadFloat3(&head.eyes),body)+XMVector3Rotate(XMVectorSet(.05f,0,0,0),rotation);
                    const float ly=window.character.look_yaw(),lp=window.character.look_pitch();
                    const float cy=std::cos(ly),sy=std::sin(ly),cp=std::cos(lp),sp=std::sin(lp);
                    auto forward=XMVectorSet(cp*cy,cp*sy,sp,0),up=XMVectorSet(-sp*cy,-sp*sy,cp,0);
                    if(seated) {forward=XMVector3Rotate(forward,rotation);up=XMVector3Rotate(up,rotation);}
                    XMFLOAT3 p,f,u;XMStoreFloat3(&p,eye);XMStoreFloat3(&f,XMVector3Normalize(forward));XMStoreFloat3(&u,XMVector3Normalize(up));
                    if(seated) {
                        // The agent's frame as the reference viewer's mouselook turns it: what a vehicle steering by mouselook
                        // (VEHICLE_FLAG_MOUSELOOK_STEER) steers toward. Seated it is in the seat's frame (setupSitCamera), the
                        // mouse alone turns it from the avatar's own heading there, level to its up (getReferenceUpVector), and
                        // the head's animation moves only the view (the old viewer's animated mouselook). Taken from the view,
                        // the head's tilt and turn read as a constant pitch and turn.
                        const auto look=XMQuaternionRotationMatrix(XMMATRIX(XMVectorSet(cp*cy,cp*sy,sp,0),XMVectorSet(-sy,cy,0,0),XMVectorSet(-sp*cy,-sp*sy,cp,0),XMVectorSet(0,0,0,1)));
                        const auto& s=self->root->local.rotation;
                        XMFLOAT4 q;XMStoreFloat4(&q,XMQuaternionNormalize(XMQuaternionMultiply(look,XMVectorSet(s[0],s[1],s[2],s[3]))));
                        state.body_rotation={q.x,q.y,q.z,q.w};
                        // The reference viewer's mouselook camera is that frame on the seat (getMouselookRotation): sent as the
                        // camera too, so neither steers by the head's animation (one turning its head in a bend).
                        if(seat_root)mouselook_frame=world::multiply(seat_root->rotation,state.body_rotation);
                    }
                    // Region axes (z up) to the camera's (y up).
                    Camera view;view.position={p.x,p.z,-p.y};view.draw_distance=window.camera.draw_distance;
                    view.yaw=std::atan2(f.x,-f.y);view.pitch=std::asin(std::clamp(f.z,-1.f,1.f));
                    if(seated) {
                        const auto level=camera_basis(view);const XMFLOAT3 tilted{u.x,u.z,-u.y};
                        view.roll=std::atan2(-(tilted.x*level.right.x+tilted.y*level.right.y+tilted.z*level.right.z),
                                             tilted.x*level.up.x+tilted.y*level.up.y+tilted.z*level.up.z);
                    }
                    window.camera=view;
                    return state;
                }
                const auto& c=state.camera;
                if(!window.free_camera.active() && !window.agent_camera) {
                    window.free_camera.follow(window.camera,local_camera({c.position[0],c.position[1],c.position[2],c.at[0],c.at[1],c.at[2]}),movement_delta);
                    camera_subject=DirectX::XMFLOAT3{physical.position[0],physical.position[2],-physical.position[1]};
                }
                return state;
            };
            bool photo_roll=false; // the camera's roll is photo mode's, to be levelled when the mode is left
            float photo_focus=0;   // metres along the view to where photo mode's lens is focused now; 0 outside the mode
            Camera drawn_camera;   // what update_view gave last
            std::optional<DirectX::XMFLOAT3> rlv_stand_in; // --rlv-script's "avatar": where its middle is, there being none
            // What scripts asked of the camera since the last frame, and what they no longer let it do (rlv_view.h).
            const auto obey_rlv=[&](rlv::View& rlv) {
                if(window.mouselook && !rlv.mouselook_allowed())set_mouselook(window,false);
                if(window.agent_camera && !rlv.pictures_allowed())return_to_avatar(window);
                if(rlv.take_return()) {end_free_drag(window,false);return_to_avatar(window);}
                if(const auto mode=rlv.take_mode()) {
                    set_mouselook(window,*mode==rlv::View::Mode::mouselook);
                    if(*mode==rlv::View::Mode::reset) {end_free_drag(window,false);return_to_avatar(window);window.character.behind();}
                }
                if(const auto look=rlv.take_look()) {
                    set_mouselook(window,false);end_free_drag(window,false);window.agent_camera=false;
                    if(window.free_camera.look(window.camera,look->eye,look->point) && look->anchor.id)window.free_camera.track(look->anchor,look->origin);
                }
                // The avatar has walked away from a camera left behind.
                if(window.free_camera.active() && !rlv.within(window.free_camera.eye(),.25f)) {end_free_drag(window,false);return_to_avatar(window);}
            };
            const auto update_view=[&](float seconds) {
                auto& rlv=rlv_parts->view;
                if(rlv.camera_acts())obey_rlv(rlv);
                if(window.mouselook) {if(GetForegroundWindow()!=window.handle)set_mouselook(window,false);else hold_mouselook_cursor(window);}
                else if(ui) {
                    if(const auto reset=ui->take_camera_reset();reset!=Ui::CameraReset::none) {
                        end_free_drag(window,false);return_to_avatar(window);if(reset==Ui::CameraReset::all) {window.character.behind();rlv.release_camera();}
                    }
                    apply_camera_pads(window,ui->camera_pads(),seconds);
                }
                if(const auto anchor=window.free_camera.anchor();anchor.id)
                    window.free_camera.update_anchor(world_scene.camera_anchor(anchor));
                if(!window.agent_camera)window.free_camera.update(window.camera,seconds);
                auto state=update_character();
                if(rlv_stand_in) {const auto p=*rlv_stand_in;const auto rest=rlv.camera_rest();rlv.set_body(rlv::View::Body{{p.x,p.y+.75f,p.z},{p.x+rest[0],p.y+1+rest[2],p.z-rest[1]},p});rlv_parts->vision.set_places(rlv::Vision::Places{p,{p.x,p.y+.75f,p.z}});}
                // Photo mode's lens: its field of view, and its roll (mouselook keeps the head's own tilt).
                // camera.set's lens while it holds the camera, then --fov.
                window.camera.fov=window.agent_camera && window.agent_fov ? *window.agent_fov : fixed_fov ? *fixed_fov*std::numbers::pi_v<float>/180.f :
                                  ui && ui->photo_mode() ? ui->photo_fov() : view_fov ? *view_fov*std::numbers::pi_v<float>/180.f :
                                  ui ? ui->photo_fov() : default_camera_fov;
                if(rlv_engine.enabled())window.camera.fov=rlv.view_angle(window.camera.fov,!(window.agent_camera && window.agent_fov) && !(ui && ui->photo_mode()));
                if(rlv.camera_acts() && !window.mouselook)rlv.hold(window.camera,true);
                if(const bool photo=ui && ui->photo_mode();(photo || photo_roll) && !window.mouselook) {
                    window.camera.roll=photo ? ui->photo_roll() : 0.f;photo_roll=photo;
                }
                window.camera.near_clip=window.mouselook ? .03f : .1f;
                auto view=window.camera_smoothing.update(window.camera,seconds,window.mouselook ? 0.f : ui ? ui->camera_smoothing() : default_camera_smoothing,camera_subject);
                if(rlv.camera_acts() && !window.mouselook)rlv.hold(view,false); // easing lags behind the avatar
                if(state) {
                    const float sy=std::sin(view.yaw),cy=std::cos(view.yaw),sp=std::sin(view.pitch),cp=std::cos(view.pitch);
                    state->camera.position={view.position.x,-view.position.z,view.position.y};
                    state->camera.draw_distance=graphics.draw_distance;
                    state->camera.at={sy*cp,-cy*cp,sp};state->camera.left={cy,sy,0};state->camera.up={-sy*sp,cy*sp,cp};
                    if(mouselook_frame && window.mouselook) {
                        const auto& q=*mouselook_frame;
                        for(auto [axis,to]:{std::pair{world::Vec3{1,0,0},&state->camera.at},std::pair{world::Vec3{0,1,0},&state->camera.left},std::pair{world::Vec3{0,0,1},&state->camera.up}}) {
                            const auto v=world::rotate(q,axis);*to={v[0],v[1],v[2]};
                        }
                    }
                    if(window.mouselook && window.mouselook_button)state->controls|=session::control_ml_lbutton_down;
                    online->set_agent_input(*state);
                }
                // Photo mode's yaw and pitch: the picture is turned from where the camera looks, and the camera stays put.
                if(ui && ui->photo_mode() && !window.mouselook) {
                    view.yaw-=ui->photo_yaw();view.pitch=std::clamp(view.pitch+ui->photo_pitch(),-1.56f,1.56f);
                }
                drawn_camera=view;
                return view;
            };
            world_scene.adaptive_streaming(adaptive);
            std::unique_ptr<streaming::AssetStreamer> asset_streamer;
            streaming::AssetClient assets;
            const auto connect_assets=[&](streaming::Sources sources) {
                asset_streamer=std::make_unique<streaming::AssetStreamer>(std::move(sources));
                assets=asset_streamer->client();world_worker.configure_assets(assets);
            };
            // The own avatar's unbaked preview (layer_composites.h): what is worn, composited here and drawn in place of
            // each affected bake until the server's bake for the outfit arrives. Local only; made after the session is.
            std::unique_ptr<avatar::LayerComposites> layer_composites;
            std::chrono::steady_clock::time_point worn_checked{};std::uint64_t bake_previews_seen=0,compare_previews_seen=0;
            // Clothing asked for but not in the Current Outfit folder yet (wear, true; take off, false), by item, and since when.
            std::map<std::string,std::pair<bool,std::chrono::steady_clock::time_point>> wear_intents;
            const auto sync_bake_previews=[&] {
                if(!layer_composites || !online)return;
                const auto now=std::chrono::steady_clock::now();
                const auto inventory=online->inventory();
                if(!inventory || self_id==session::Uuid{})layer_composites->reset();
                else if(now-worn_checked>=std::chrono::milliseconds(250)) {
                    // Every layered wearable type (not the shape or physics, which draw nothing), innermost first.
                    worn_checked=now;bool known=true;
                    std::array<std::vector<session::InventoryItem>,17> by_type;
                    for(unsigned type=1;type<=16 && known;++type) {
                        if(type==15)continue;
                        const auto items=inventory->worn_wearables(type);
                        if(!items){known=false;break;}
                        by_type[type].assign(items->rbegin(),items->rend());
                    }
                    if(known) {
                        // What is being worn or taken off shows at once: the compositor draws it while its link goes in and
                        // the bake waits. An intent ends when the folder agrees, or after a while if it never does.
                        if(ui)for(const auto& [id,on]:ui->wearing().wearables())wear_intents[id]={on,now};
                        for(auto intent=wear_intents.begin();intent!=wear_intents.end();) {
                            const auto& [id,state]=*intent;
                            const auto item=inventory->clothing(id);
                            const unsigned type=item ? unsigned(item->flags&255) : 0u;
                            if(!item || type==0 || type==15 || type>16 || now-state.second>std::chrono::seconds(15)){intent=wear_intents.erase(intent);continue;}
                            auto& list=by_type[type];
                            const auto at=std::find_if(list.begin(),list.end(),[&](const auto& worn){return worn.id==item->id;});
                            if(state.first==(at!=list.end())){intent=wear_intents.erase(intent);continue;}
                            if(state.first){if(type<4)list.clear();list.push_back(*item);}else list.erase(at);
                            ++intent;
                        }
                        std::vector<avatar::LayerComposites::WornItem> worn;
                        for(unsigned type=1;type<=16;++type)for(const auto& item:by_type[type])if(const auto asset=session::parse_uuid(item.asset))worn.push_back({*asset,type});
                        layer_composites->set_worn(std::move(worn));
                    }
                }
                avatar::LayerComposites::Self state;state.avatar=self_id;
                if(const auto* self=controller_frame && !controller_frame->failed ? controller_frame->find(self_id) : nullptr;self && self->appearance) {
                    if(self->appearance->textures)for(unsigned slot=0;slot<11;++slot)
                        if(const auto source=avatar::baked_image(&*self->appearance->textures,avatar::BakeSlot(slot));source.kind==avatar::ImageKind::baked)state.bakes[slot]=source.image;
                    if(self->appearance->version)state.appearance_cof=self->appearance->version->cof;
                }
                if(inventory)if(const auto version=inventory->current_outfit_version())state.outfit_cof=*version;
                layer_composites->update(state,assets,now);
                // Items being compared (the Compare Items window) take the slots they show, ahead of the unbaked previews.
                const auto compare_revision=ui ? ui->compare_revision() : std::uint64_t{0};
                if(layer_composites->revision()==bake_previews_seen && compare_revision==compare_previews_seen)return;
                bake_previews_seen=layer_composites->revision();compare_previews_seen=compare_revision;
                std::vector<world::WorldScene::LocalImage> images;std::array<session::Uuid,11> shown{};
                for(unsigned slot=0;slot<11;++slot) {
                    // An ended preview gives its picture up.
                    const auto& preview=layer_composites->previews()[slot];
                    const auto compared=ui ? ui->compare_previews()[slot] : Ui::ComparePreview{};
                    if(compared.image) {
                        // A revision from the interface's own counter, kept apart from the previews' by a high bit.
                        images.push_back({avatar::LayerComposites::preview_id(avatar::BakeSlot(slot)),compared.image,compared.revision|(std::uint64_t(1)<<62)});
                        shown[slot]=avatar::LayerComposites::preview_id(avatar::BakeSlot(slot));
                        continue;
                    }
                    images.push_back({avatar::LayerComposites::preview_id(avatar::BakeSlot(slot)),preview.image,preview.revision});shown[slot]=preview.id;
                }
                world_scene.set_local_textures(images);world_scene.set_bake_previews(self_id,shown);
            };
            const auto submit_world=[&](const session::Event& event) {
                if (event.teleport_error) return true;
                if (event.world) if (const auto* movement=std::get_if<session::Movement>(&*event.world)) {
                    self_id=movement->agent;
                    if (origin_generation!=event.generation) {
                        origin_generation=event.generation;
                        scene_origin=movement->region_handle;
                    }
                    avatar_region=movement->region_handle;
                    crossing_controller=movement->crossing;
                    if (!movement->crossing) {
                        end_free_drag(window,false);window.free_camera.reset();window.camera_smoothing.reset();
                    }
                }
                if (ui && event.primary_region) ui->observe_location(event);
                if(asset_streamer) asset_streamer->on_session_event(event);
                return world_worker.submit(event);
            };
            if (!asset_bundle.empty() && !world_replay.empty()) {
                auto sources=streaming::replay_sources(asset_bundle);
                if(avatar_copies)sources.baked_source=[lookup=std::move(sources.baked_source)](const auto& id,const auto& image,auto slot) {
                    return lookup(avatar::benchmark::original(id),image,slot);
                };
                connect_assets(std::move(sources));
            }
            // A test scene's terrain is coloured by textures it names by colour.
            if (test_scene && asset_bundle.empty()) connect_assets(test_scenes::sources());
            std::ofstream mesh_log;
            if (!mesh_evidence.empty()) {
                auto path = mesh_evidence; path += L".jsonl";
                mesh_log.open(path,std::ios::out|std::ios::trunc); check(bool(mesh_log),"mesh evidence could not be created");
                mesh_log.imbue(std::locale::classic()); mesh_log << std::setprecision(9);
            }
            bool mesh_online = false, mesh_image_saved = false, mesh_capture_requested = false;
            std::uint64_t mesh_generation = 0;
            auto mesh_started = Clock::now(), mesh_changed = mesh_started, mesh_sample = mesh_started;
            std::tuple<std::size_t,std::size_t,std::size_t,std::size_t,std::size_t,std::uint64_t,std::size_t,std::uint64_t,
                       std::size_t,std::size_t,std::size_t,std::uint64_t,std::uint64_t,
                       std::size_t,std::size_t,std::uint64_t,std::size_t,std::size_t,std::uint64_t,std::size_t,std::size_t> mesh_previous{};
            std::vector<session::Event> replay_events;
            std::size_t replay_position = 0;
            std::optional<world::ReplayPlayback> replay_playback;
            if (!world_replay.empty()) {
                auto replay = test_scene ? test_scenes::load(*test_scene,1,test_scene->view(test_view)) : world::load_replay(world_replay);
                if (test_scene) {
                    scene_held=held_settings(test_scene->settings);
                    if (const auto* view=test_scene->view(test_view)) {view_fov=view->fov;view_held=held_settings(view->settings);}
                }
                check(bool(replay),"invalid typed world replay");
                replay_events = std::move(*replay);
                replay_playback.emplace(replay_events);
            }
            const auto feed_replay = [&](double elapsed) {
                if (!replay_playback) return;
                replay_target=replay_time.value_or(std::min(86400.,elapsed));
                const auto time=(timed_replay || replay_time) ? std::uint64_t(replay_target*1e6) : 86400000000ull;
                const auto budget=world_worker.stats().input_queued<1536 ? 64u : 0u;
                for (const auto& event:replay_playback->take(time,budget)) check(submit_world(event),"world replay queue limit reached");
                replay_position=replay_playback->position();
            };
            // Another test scene in place of this one, as the replay's next generation (the world clears for it), opened at
            // `view` or at its own first view; and a view of the open scene, the camera left free for the person.
            std::uint64_t scene_generation=1;
            const auto show_test_view=[&](const test_scenes::View& view) {
                const auto offset=session::region_offset(avatar_region,scene_origin);
                const auto& p=view.position;const auto& at=view.look_at;
                const float dx=at[0]-p[0],dy=at[1]-p[1],dz=at[2]-p[2],length=std::hypot(dx,dy,dz);
                end_free_drag(window,false);window.free_camera.reset();window.agent_camera=false;window.camera_smoothing.reset();
                window.camera.position={p[0]+offset[0],p[2],-(p[1]+offset[1])};
                if(length>1e-4f) {window.camera.yaw=std::atan2(dx,-dy);window.camera.pitch=std::clamp(std::asin(std::clamp(dz/length,-1.f,1.f)),-1.5f,1.5f);}
                view_fov=view.fov;view_held=held_settings(view.settings);
            };
            const auto open_test_scene=[&](const test_scenes::Scene& scene,const test_scenes::View* view) {
                auto events=test_scenes::load(scene,scene_generation+1,view);
                if(!events)return false;
                ++scene_generation;replay_events=std::move(*events);replay_playback.emplace(replay_events);
                test_scene=scene;world_replay=scene.events;
                scene_held=held_settings(scene.settings);view_fov.reset();view_held.clear();
                if(view) {view_fov=view->fov;view_held=held_settings(view->settings);}
                end_free_drag(window,false);window.free_camera.reset();window.agent_camera=false;window.camera_smoothing.reset();
                std::cout << "Test scene: " << scene.name << (view ? ", view "+view->name : std::string()) << '\n';
                return true;
            };
            double interface_made=0;
            if (no_ui) renderer.start_pipelines();
            if (!no_ui) {
                UserPrefs::Load(frame_limit || default_settings ? std::filesystem::path{} : UserPrefs::DefaultPath());
                window.keymap.load();
                if (!ui_style_sample && world_replay.empty()) online = std::make_unique<session::Session>(frame_limit ? std::filesystem::path{} : prism::session_evidence_path());
                if (online && !frame_limit) online->set_mfa_tokens(load_mfa_token,save_mfa_token);
                if (online && !frame_limit) connect_assets(streaming::live_sources(*online,bundle));
                if (online && !frame_limit) layer_composites=std::make_unique<avatar::LayerComposites>(avatar_definition,PRISM_AVATAR_CONTENT,
                    [session=online.get()](const session::Uuid& asset,bool bodypart,std::stop_token stop){return session->wearable_get(asset,bodypart,stop);});
                // Live sessions keep simulator object data between visits (CRC-checked per object).
                std::shared_ptr<world::ObjectCache> object_cache;
                if (online && !frame_limit && !streaming::default_asset_cache_directory().empty()) {
                    object_cache=std::make_shared<world::ObjectCache>(streaming::default_asset_cache_directory().parent_path()/L"objects-secondlife-v1");
                    online->set_object_cache(object_cache);
                }
                if (online && !frame_limit) credentials = std::make_unique<WindowsCredentialStore>(L"Prism.SecondLife.Login.v1");
                ui = std::make_unique<Ui>(window.handle,renderer.device(),renderer.framebuffer_info(),window.width,window.height,PRISM_UI_DOCUMENT,online.get(),credentials.get());
                // The interface has made its own pipelines; the workers start on the renderer's (Renderer::start_pipelines).
                renderer.start_pipelines();interface_made=since_launch();
                ui->bind_keys(window.keymap);
                // Voice opens the microphone, so only in a live session someone is at, not in tests or timed runs.
                if(online && !frame_limit)voice_chat=std::make_unique<voice::Voice>();
                ui->set_asset_client(assets);
                ui->set_avatar_previews(&avatar_previews,avatar_definition);
                // Edit in the inventory menu of a worn attachment: selected as a click on it in the world would.
                ui->set_rebuild_shaders([&renderer]{renderer.rebuild_shaders();});
                ui->set_replay_rez([&renderer]{renderer.replay_texture_arrivals();});
                ui->set_edit_worn_handler([&](const session::Uuid& item) {
                    if(!online || !locomotion_online)return false;
                    const auto key=world_scene.worn_selection(item,self_id);
                    if(!key.root)return false;
                    renderer.highlight_object(key);return true;
                });
                ui->set_animation_preview([&](std::optional<session::Uuid> id){pending_preview=id;});
                ui->set_click_sound([&audio] { audio.play_click(); });
                ui->set_ui_sound([&audio](UiSound sound) { audio.play(sound); });
                ui->set_asset_sound_handler([&world_sounds](const session::Uuid& sound) { world_sounds.play_interface(sound); });
                ui->set_zoom_avatar_handler([&](const session::Uuid& avatar) {window.zoom_avatar=avatar;});
                ui->set_zoom_object_handler([&](const SelectionKey& key) {window.zoom_object=key;});
                ui->set_locate_object_handler([&](const session::Uuid& id) {return world_scene.object_selection(id);});
                ui->set_layer_composites(layer_composites.get()); // Compare Items previews through it
                ui->set_parcel_music(parcel_music);
                ui->set_gesture_chat({
                    [&](const std::string& line) -> std::optional<std::string> {
                        if(rlv_engine.held(rlv::Behaviour::sendgesture))return std::nullopt;
                        auto triggered=gesture::trigger_text(gesture_library.active(),line,gesture_random);
                        if(!triggered)return std::nullopt;
                        gesture_player.play(std::move(triggered->gesture),false,std::chrono::steady_clock::now());
                        return std::move(triggered->revised);
                    },
                    [&](const std::string& typed) {
                        std::vector<std::pair<std::string,std::string>> rows;
                        if(rlv_engine.held(rlv::Behaviour::sendgesture))return rows;
                        for(auto& row:gesture::suggest(gesture_library.active(),typed,8))rows.emplace_back(std::move(row.trigger),std::move(row.replace));
                        return rows;
                    },
                    [&](const std::string& typed) -> std::optional<std::string> {if(rlv_engine.held(rlv::Behaviour::sendgesture))return std::nullopt;return gesture::complete(gesture_library.active(),typed);},
                    [&](const std::string& item) {
                        const auto id=session::parse_uuid(item);return id && gesture_library.is_active(*id);
                    },
                    [&](const std::string& item,const std::string& asset,bool on) {
                        const auto id=session::parse_uuid(item),asset_id=session::parse_uuid(asset);
                        if(!online || !id)return false;
                        if(on) {
                            if(!asset_id || *asset_id==session::Uuid{} || !online->activate_gesture(*id,*asset_id))return false;
                            gesture_library.activate(*id,*asset_id);
                        } else {
                            if(!online->deactivate_gestures({*id}))return false;
                            gesture_library.deactivate(*id);
                        }
                        return true;
                    },
                    [&] {
                        std::vector<std::string> items;
                        for(const auto& active:gesture_library.active())items.push_back(session::inventory_uuid(active.item));
                        return items;
                    },
                    [&](const std::string& asset) {
                        const auto id=session::parse_uuid(asset);
                        if(!online || !id || *id==session::Uuid{} || rlv_engine.held(rlv::Behaviour::sendgesture))return false;
                        gesture_play_pending=*id;gesture_play_since=std::chrono::steady_clock::now();
                        return true;
                    }});
                ui->set_about_details([&] {
                    const auto adapter=renderer.adapter_summary();
                    char memory[32];std::snprintf(memory,sizeof(memory),"%.1f GB",double(adapter.memory)/double(1ull<<30));
                    const auto generator=renderer.frame_generator();
                    const float scale=graphics.resolution_scaling ? graphics.resolution_scale : 1.f;
                    return std::vector<AboutRow>{{"Graphics","Graphics card",adapter.name},{"Graphics","Driver",adapter.driver},
                        {"Graphics","Video memory",memory},
                        {"Graphics","Window",std::to_string(window.width)+" x "+std::to_string(window.height)+
                            (scale<1 ? ", drawn at "+std::to_string(int(std::lround(scale*100)))+"%" : std::string())},
                        {"Graphics","Antialiasing",renderer.dlss_active() ? "NVIDIA DLSS" : graphics.temporal_aa || graphics.resolution_scaling ? "Temporal" : "None"},
                        {"Graphics","Frame generation",generator.empty() ? "Off" : generator=="fsr" ? "AMD FSR" : "NVIDIA DLSS "+generator.substr(5)},
                        {"Graphics","HDR",renderer.hdr() ? "On" : "Off"}};
                });
                if(asset_streamer) ui->set_cache_clear([&,object_cache]{if(object_cache)object_cache->clear();return asset_streamer->clear_disk_cache();});
                ui->enable_blur(!no_blur);
                if (ui_style_sample) check(ui->show_style_sample(),"UI style sample could not be loaded");
                if (fps_hud) ui->show_frame_rate(true);
                // Test scenes (test_scenes.h), from the login screen and the Dev menu. Outside a test scene one starts a viewer
                // of its own in place of this one; inside, another opens here. Leaving starts a viewer at the login screen.
                ui->set_test_scenes(test_scenes::list(),test_scene ? test_scene->name : std::string(),
                    [&](const std::string& name,const std::string& view_name) {
                        if(!test_scene) {
                            std::vector<std::wstring> arguments{L"--test-scene",std::wstring(name.begin(),name.end())};
                            if(!view_name.empty()) {arguments.push_back(L"--test-view");arguments.emplace_back(view_name.begin(),view_name.end());}
                            if(test_scenes::relaunch(arguments))PostMessageW(window.handle,WM_CLOSE,0,0);
                            return;
                        }
                        const auto scene=test_scenes::find(name);if(!scene)return;
                        const auto* view=view_name.empty() ? nullptr : scene->view(view_name);
                        if(scene->name==test_scene->name) {if(view)show_test_view(*view);}
                        else if(open_test_scene(*scene,view))ui->set_test_scenes(test_scenes::list(),scene->name);
                    },
                    [&] {if(test_scenes::relaunch({}))PostMessageW(window.handle,WM_CLOSE,0,0);});
                if (shadow_mode==shadows::Mode::off) ui->set_sun_shadows(false);
                // Before the settings are read: what the GPU runs decides the resolution scaling nobody has chosen. A
                // bounded run is a comparison, not somebody's first run, and keeps the window's own size.
                ui->set_graphics_support(renderer.graphics_support(),!frame_limit);
                graphics=ui->graphics_settings();
                if(!vsync)graphics.vsync=false;
                if(!automatic_exposure)graphics.automatic_exposure=false;
                ui->set_graphics_settings(graphics);
                if (!frame_limit)
                    if (const auto crashed=crash::take_unseen()) ui->show_crash_notice(*crashed);
                // For the person at the login screen, not a test scene or a viewer an agent started.
                if (online && !frame_limit && !default_settings && !agent_control_on) ui->offer_graphics_reset();
                if (!frame_limit) ui->set_session_sink([&](const session::Event& event) {
                    submit_world(event);
                    if (!event.world && !event.counters && !event.capability_update && !event.teleport_error) {
                        if (event.state == session::State::online) {
                            locomotion_online=true;
                            mesh_online = true; mesh_generation = event.generation; mesh_started = mesh_changed = Clock::now();
                            mesh_image_saved = false; mesh_capture_requested=false; mesh_previous = {};
                        } else if (event.state == session::State::offline || event.state == session::State::failed ||
                                   event.state == session::State::logging_out) {
                            mesh_online = false;
                            locomotion_online=false;
                            if (bundle && mesh_generation) {
                                const auto stats=world_worker.stats(); bundle->finish(stats.capture_done && stats.capture_match && !stats.failed);
                            }
                        }
                    }
                },[&]{return world_worker.input_available();});
            }
            // Agent control (its handlers are below): the pipe, the settings it overrides for this run (never saved, and dropped
            // when the agent goes) and a picture it asked for.
            AgentControl agent;
            std::vector<std::pair<const AgentSetting*,nlohmann::json>> agent_overrides;std::optional<bool> agent_render_thread;
            // Switches for measuring a change against what it replaced in one session (settings_set keys debug.*): on
            // unless the agent turns one off, never saved, and on again when the agent goes.
            struct AgentSwitch {const char* key;std::function<void(bool)> apply;std::optional<bool> value;};
            std::vector<AgentSwitch> agent_switches;
            agent_switches.push_back({"debug.incremental_matching",[&](bool on) {renderer.set_incremental_matching(on);},{}});
            agent_switches.push_back({"debug.draw_fork_join",[&](bool on) {renderer.set_draw_fork_join(on);},{}});
            agent_switches.push_back({"debug.draw_balance",[&](bool on) {renderer.set_draw_balance(on);},{}});
            agent_switches.push_back({"debug.water_visibility",[&](bool on) {renderer.set_water_visibility(on);},{}});
            agent_switches.push_back({"debug.instance_pass_once",[&](bool on) {renderer.set_instance_pass_once(on);},{}});
            agent_switches.push_back({"debug.pose_bounds_check",[&](bool on) {renderer.set_pose_bounds_check(on);},{}});
            agent_switches.push_back({"debug.frustum_packed",[&](bool on) {ViewFrustum::packed=on;},{}});
            agent_switches.push_back({"debug.open_slot_places",[&](bool on) {renderer.set_open_slot_places(on);},{}});
            agent_switches.push_back({"debug.finite_inline",[&](bool on) {finite_inline=on;},{}});
            agent_switches.push_back({"debug.objects_gather",[&](bool on) {renderer.set_objects_gather(on);},{}});
            agent_switches.push_back({"debug.open_slots_pooled",[&](bool on) {renderer.set_open_slots_pooled(on);},{}});
            agent_switches.push_back({"debug.admit_pooled",[&](bool on) {renderer.set_admit_pooled(on);},{}});
            agent_switches.push_back({"debug.palette_gather",[&](bool on) {renderer.set_palette_gather(on);},{}});
            agent_switches.push_back({"debug.draw_priority",[&](bool on) {renderer.set_draw_priority(on);},{}});
            // Switches are on by default and reset to on: on shows the generated frames, off AMD's debug view.
            agent_switches.push_back({"debug.frame_generation_output",[&](bool on) {renderer.set_frame_generation_debug(!on);},{}});
            agent_switches.push_back({"debug.blended_once",[&](bool on) {renderer.set_blended_once(on);},{}});
            agent_switches.push_back({"debug.blend_cull",[&](bool on) {renderer.set_blend_cull(on);},{}});
            agent_switches.push_back({"debug.far_flags",[&](bool on) {renderer.set_far_flags(on);},{}});
            agent_switches.push_back({"debug.cloud_high_quarter",[&](bool on) {renderer.set_cloud_high_quarter(on);},{}});
            agent_switches.push_back({"debug.haze_table",[&](bool on) {renderer.set_haze_table(on);},{}});
            agent_switches.push_back({"debug.reject_early",[&](bool on) {renderer.set_reject_early(on);},{}});
            agent_switches.push_back({"debug.sun_skip",[&](bool on) {renderer.set_sun_skip(on);},{}});
            agent_switches.push_back({"debug.shadow_reach",[&](bool on) {renderer.set_shadow_reach(on);},{}});
            agent_switches.push_back({"debug.shadow_ring_parts",[&](bool on) {renderer.set_shadow_ring_parts(on);},{}});
            agent_switches.push_back({"debug.shadow_ring_idle",[&](bool on) {renderer.set_shadow_ring_idle(on);},{}});
            agent_switches.push_back({"debug.shadow_ring_avatars",[&](bool on) {renderer.set_shadow_ring_avatars(on);},{}});
            agent_switches.push_back({"debug.shadow_grid_hold",[&](bool on) {renderer.set_shadow_grid_hold(on);},{}});
            agent_switches.push_back({"debug.opaque_hidden",[&](bool on) {renderer.set_opaque_hidden(on);},{}});
            agent_switches.push_back({"debug.opaque_shading",[&](bool on) {renderer.set_opaque_shading(on);},{}});
            agent_switches.push_back({"debug.exact_transparency",[&](bool on) {renderer.set_exact_transparency(on && exact_transparency);},{}});
            agent_switches.push_back({"debug.blend_coarse",[&](bool on) {renderer.set_blend_coarse(on);},{}});
            agent_switches.push_back({"debug.impostor_capture_tail",[&](bool on) {renderer.set_impostor_capture_tail(on);},{}});
            agent_switches.push_back({"debug.impostor_groups",[&](bool on) {renderer.set_impostor_groups(on);},{}});
            agent_switches.push_back({"debug.impostor_keep_stale",[&](bool on) {renderer.set_impostor_keep_stale(on);},{}});
            agent_switches.push_back({"debug.impostor_steady",[&](bool on) {renderer.set_impostor_steady(on);},{}});
            agent_switches.push_back({"debug.impostor_away_hidden",[&](bool on) {renderer.set_impostor_away_hidden(on);},{}});
            agent_switches.push_back({"debug.impostor_defer",[&](bool on) {renderer.set_impostor_defer(on);},{}});
            agent_switches.push_back({"debug.impostor_settle",[&](bool on) {renderer.set_impostor_settle(on);},{}});
            agent_switches.push_back({"debug.mesh_event_matching",[&](bool on) {renderer.set_mesh_event_matching(on);},{}});
            agent_switches.push_back({"debug.avatar_lod_by_distance",[&](bool on) {avatar_lod_by_distance=on;},{}});
            agent_switches.push_back({"debug.avatar_lod_hold",[&](bool on) {avatar_lod_hold=on;},{}});
            agent_switches.push_back({"debug.prepared_reset_in_pass",[&](bool on) {renderer.set_prepared_reset_in_pass(on);},{}});
            agent_switches.push_back({"debug.projector_coverage",[&](bool on) {renderer.set_projector_coverage(on);},{}});
            const auto agent_switch=[&](std::string_view key)->AgentSwitch* {for(auto& s:agent_switches)if(key==s.key)return &s;return nullptr;};
            const auto agent_switched=[&] {return std::ranges::any_of(agent_switches,[](const auto& s){return s.value.has_value();});};
            const auto reset_agent_switch=[](AgentSwitch& s) {if(s.value) {s.value.reset();s.apply(true);}};
            struct AgentPicture {std::string path,error;unsigned width=0,height=0;};
            std::optional<bool> agent_picture; // with the interface (true) or the scene alone
            std::optional<AgentPicture> agent_picture_done;
            bool agent_monitor=false; // the agent turned the resource monitor on (metrics detail), and turns it off
            nlohmann::json agent_capture_requests=nlohmann::json::object(); // by method, while the current capture records
            auto& performance=renderer.performance_capture();
            bool performance_requested=false,performance_started=false;
            if (ui) ui->set_performance_capture(&performance,[&]{performance_requested=true;});
            if (ui) monitor::ResourceMonitor::instance().set_device_name(renderer.performance_device().value("gpu",std::string()));
            const auto start_performance=[&] {
              try {
                agent_capture_requests=nlohmann::json::object();
                auto metadata=renderer.performance_device();
                metadata["viewport"]={renderer.width(),renderer.height()};metadata["vsync"]=vsync;
                metadata["ui"]=!no_ui;metadata["blur"]=!no_blur;metadata["fixed_tick"]=fixed_tick;
                metadata["adaptive_streaming"]=adaptive;metadata["avatar_workers_requested"]=avatar_workers;
                metadata["avatar_copies"]=avatar_copies;metadata["draw_distance"]=graphics.draw_distance;
                metadata["max_full_avatars"]=graphics.max_full_avatars;
                metadata["object_detail"]=graphics.object_detail;metadata["avatar_detail"]=graphics.avatar_detail;
                metadata["reflection_probes"]=graphics.reflection_probes;
                metadata["probe_settings"]={{"distance_m",graphics.probes.distance},{"small_objects_texels",graphics.probes.small_objects},{"dynamic_interval_s",graphics.probes.dynamic_interval}};metadata["automatic_exposure"]=graphics.automatic_exposure;
                metadata["temporal_aa"]=graphics.temporal_aa;metadata["ambient_occlusion"]=graphics.ambient_occlusion.enabled;metadata["ambient_occlusion_strength"]=graphics.ambient_occlusion.strength;
                metadata["volumetric_fog"]=graphics.volumetric_fog.enabled;metadata["volumetric_fog_shadowing"]=graphics.volumetric_fog.shadowing;metadata["volumetric_fog_density"]=graphics.volumetric_fog.density;metadata["volumetric_fog_start"]=graphics.volumetric_fog.start;metadata["volumetric_fog_ambient"]=graphics.volumetric_fog.ambient;
                metadata["motion_blur"]=graphics.motion_blur.enabled;metadata["motion_blur_camera"]=graphics.motion_blur.camera;metadata["motion_blur_objects"]=graphics.motion_blur.objects;metadata["motion_blur_camera_strength"]=graphics.motion_blur.camera_strength;metadata["motion_blur_object_strength"]=graphics.motion_blur.object_strength;
                metadata["sun_flare"]=graphics.sun_flare.enabled;metadata["sun_flare_strength"]=graphics.sun_flare.strength;metadata["post_aberration"]=graphics.post.aberration;metadata["post_vignette"]=graphics.post.vignette;metadata["post_grain"]=graphics.post.grain;
                metadata["physical_sky"]=graphics.physical_sky;
                metadata["water_planar_reflections"]=graphics.water.planar_reflections;metadata["water_cloud_reflections"]=graphics.water.cloud_reflections;metadata["water_planar_resolution"]=graphics.water.planar_resolution;metadata["water_planar_minimum"]=graphics.water.planar_minimum;
                metadata["water_wakes"]=graphics.water.wakes;metadata["water_wake_speed"]=graphics.water.wake_speed;metadata["water_wake_life"]=graphics.water.wake_life;metadata["water_wake_foam"]=graphics.water.wake_foam;
                metadata["water_region"]=graphics.water.region;
                metadata["cloud_texture"]=renderer.cloud_texture_source();
                metadata["clouds"]=cloud_mode_names[unsigned(graphics.clouds.mode)];metadata["cloud_quality"]=cloud_quality_names[unsigned(graphics.clouds.quality)];
                metadata["rez_style"]=rez_style_names[unsigned(graphics.rez.style)];metadata["rez_duration"]=graphics.rez.duration;metadata["rez_strength"]=graphics.rez.strength;
                for(const auto& control:cloud_controls)metadata[std::string("cloud_")+(control.key+std::string_view("graphics.clouds.").size())]=graphics.clouds.*control.member;
                metadata["physical_sky_mode"]=!graphics.physical_sky ? "off" : physical_sky_override.value_or(false) || !graphics.physical_sky_look.matched ? "absolute" : "matched";
                for(const auto& control:physical_sky_controls)metadata[std::string("physical_sky_")+(control.key+std::string_view("graphics.physical_sky.").size())]=graphics.physical_sky_look.*control.member;
                metadata["skin"]=graphics.skin.enabled;metadata["skin_strength"]=graphics.skin.strength;metadata["skin_transmission"]=graphics.skin.transmission;
                metadata["skin_distance_mm"]=graphics.skin.distance;metadata["skin_range_m"]=graphics.skin.range;metadata["skin_samples"]=graphics.skin.samples;
                metadata["hair"]=graphics.hair.enabled;metadata["hair_styled"]=graphics.hair.styled;
                for(const auto& control:hair_controls)metadata[std::string("hair_")+(control.key+std::string_view("graphics.hair.").size())]=graphics.hair.*control.member;
                metadata["avatar_physics"]=graphics.avatar_physics.enabled;metadata["avatar_physics_others"]=graphics.avatar_physics.others;
                metadata["avatar_physics_strength"]=graphics.avatar_physics.strength;metadata["avatar_physics_reach"]=graphics.avatar_physics.reach;
                metadata["ssgi"]=graphics.screen_gi.enabled;metadata["ssr"]=graphics.screen_reflections.enabled;
                for(const auto& control:screen_gi_controls)metadata[std::string("ssgi_")+(control.key+std::string_view("graphics.ssgi.").size())]=graphics.screen_gi.*control.member;
                for(const auto& control:screen_reflection_controls)metadata[std::string("ssr_")+(control.key+std::string_view("graphics.ssr.").size())]=graphics.screen_reflections.*control.member;
                metadata["ambient_occlusion_radius"]=graphics.ambient_occlusion.radius;metadata["ambient_occlusion_falloff"]=graphics.ambient_occlusion.falloff;metadata["ambient_occlusion_contrast"]=graphics.ambient_occlusion.contrast;
                metadata["taa_sharpen"]=graphics.taa_sharpen;metadata["resolution_scale"]=graphics.resolution_scaling && !(graphics.variable_rate_shading && !graphics.dlss) && !(ui && ui->photo_full_resolution()) ? graphics.resolution_scale : 1.f;metadata["frame_generation"]=renderer.frame_generation();metadata["frame_generator"]=renderer.frame_generator();metadata["dlss"]=renderer.dlss_active();metadata["variable_rate_shading"]=graphics.variable_rate_shading;metadata["shading_rate_threshold"]=graphics.shading_rate_threshold;metadata["shadow_softness"]=graphics.shadows.softness;metadata["contact_shadows"]=graphics.shadows.contact;
                metadata["depth_of_field_samples"]=graphics.depth_of_field.samples;metadata["depth_of_field_reach"]=graphics.depth_of_field.reach;metadata["depth_of_field_crisp"]=graphics.depth_of_field.crisp;
                metadata["depth_of_field_aperture"]=ui ? ui->photo_aperture() : 0.f; // photo mode's f-number as the capture starts; 0 with the lens off
                metadata["bloom_glow"]=graphics.bloom.glow;metadata["bloom_spread"]=graphics.bloom.spread;metadata["bloom_automatic"]=graphics.bloom.automatic;
                metadata["bloom_threshold"]=graphics.bloom.threshold;metadata["bloom_strength"]=graphics.bloom.strength;
                metadata["hdr"]=renderer.hdr();metadata["hdr_paper_white"]=graphics.hdr.paper_white;metadata["hdr_peak"]=graphics.hdr.peak;
                metadata["time_of_day"]=graphics.time_of_day ? std::string(lighting::preset_name(*graphics.time_of_day)) : std::string("region");
                if (!graphics.time_of_day && online) if (const auto region=online->region_environment(); region.value) {
                    metadata["environment_source"]=region.source;metadata["environment_day"]=region.value->day.name;
                    metadata["day_length"]=region.value->day_length;metadata["day_offset"]=region.value->day_offset;
                }
                metadata["occlusion_culling"]=renderer.occlusion_enabled();metadata["occlusion_adaptive"]=!occlusion_always;
                metadata["light_culling"]=light_culling;metadata["probe_shadow_reuse"]=probe_shadow_reuse;metadata["probe_refresh_hold"]=probe_refresh_hold;
                metadata["scene_batch_ms"]=scene_batch_override ? *scene_batch_override : fixed_tick ? 0.f : graphics.scene_batch_ms;
                metadata["render_thread"]=render_overlap;metadata["scene_ahead"]=render_overlap && scene_ahead_option.value_or(true);
                metadata["source"]=!world_replay.empty() ? "replay" : online ? "live" : "offline";
                metadata["warmup_frames"]=performance_warmup;
                if (agent.connected() || !agent_overrides.empty() || agent_render_thread || agent_switched()) {
                    auto& note=metadata["agent"];note["connected"]=agent.connected();note["overrides"]=nlohmann::json::object();
                    for (const auto& [setting,value]:agent_overrides) note["overrides"][setting->key]=value;
                    if (agent_render_thread) note["overrides"]["graphics.render_thread"]=*agent_render_thread;
                    for (const auto& s:agent_switches) if (s.value) note["overrides"][s.key]=*s.value;
                }
                const auto camera=window.camera_smoothing.view(window.camera);
                metadata["camera_start"]={camera.position.x,camera.position.y,camera.position.z,camera.yaw,camera.pitch};
                // Scene-wide face counts by alpha treatment at the moment the capture starts.
                for (const auto& [reason,count]:world_scene.alpha_report()) {
                    if (reason.starts_with("instances.")) metadata["alpha_instances"][reason.substr(10)]=count;
                    else metadata["alpha_faces"][reason]=count;
                }
                for (const auto& [name,count]:world_scene.texture_report(renderer)) metadata["texture_detail"][name]=count;
                wchar_t executable[32768];const auto length=GetModuleFileNameW(nullptr,executable,32768);
                check(length>0 && length<32768,"executable path unavailable");
                metadata["build"]=performance_build_fingerprint({std::filesystem::path(executable),
                    PRISM_VS_PATH,PRISM_PS_PATH,PRISM_INDIRECT_VS_PATH,PRISM_INDIRECT_PS_PATH,PRISM_INDIRECT_CULL_PATH,
                    std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/"visibility_select.dxil",std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/"visibility_sort_global.dxil",
                    std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/"visibility_sort_local.dxil",std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/"visibility_compact.dxil",
                    std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/"visibility_prefix.dxil",std::filesystem::path(PRISM_VISIBILITY_SHADER_DIR)/"visibility_emit.dxil",
                    PRISM_SKIN_PALETTE_PATH,PRISM_LIGHT_GRID_PATH,
                    PRISM_PROBE_VS_PATH,PRISM_PROBE_PS_PATH,PRISM_PROBE_CS_PATH,PRISM_TONE_VS_PATH,PRISM_TONE_PS_PATH,
                    PRISM_UI_VS_PATH,PRISM_UI_PS_PATH,PRISM_GLASS_DOWN_PATH,PRISM_GLASS_H_PATH,PRISM_GLASS_V_PATH,
                    PRISM_GLASS_VS_PATH,PRISM_GLASS_PS_PATH,PRISM_CAMERA_PICK_PATH,
                    PRISM_HUD_PS_PATH,PRISM_HUD_INDIRECT_PS_PATH,PRISM_HUD_PICK_PATH,
                    PRISM_SHADOW_DIRECT_OPAQUE_VS_PATH,PRISM_SHADOW_DIRECT_MASK_VS_PATH,PRISM_SHADOW_DIRECT_MASK_PS_PATH,
                    PRISM_SHADOW_INDIRECT_OPAQUE_VS_PATH,PRISM_SHADOW_INDIRECT_MASK_VS_PATH,PRISM_SHADOW_INDIRECT_MASK_PS_PATH});
                if (!world_replay.empty()) metadata["replay"]=performance_build_fingerprint({world_replay});
                if (!asset_bundle.empty()) metadata["asset_bundle"]=performance_build_fingerprint({asset_bundle / "manifest.json"});
                const auto root=performance_root.empty() ? prism::performance_directory() : performance_root;
                const bool started=performance.start(root,std::move(metadata),performance_seconds);
                if (!performance_root.empty()) check(started,"performance capture could not start");
                performance_started|=started;
              } catch (const std::exception& error) {
                if (!performance_root.empty()) throw;
                performance.fail(error.what());
              }
            };
            window.ui = ui.get();
            if(ui)ui->set_pose_studio(&pose_studio);
            // ---- RLV: what the engine and each part may ask and do of the viewer. All of it is called on this thread, from
            // Ui::service_session (so inside tell_interface: the scene is read, never changed) or the agent pipe.
            const auto rlv_self=[&]() -> const avatar::AvatarInput* {
                const auto* self=controller_frame ? controller_frame->find(self_id) : nullptr;
                return self && self->root && !controller_frame->failed ? self : nullptr;
            };
            // The prim of the agent's attachments (HUDs and children too, drawn or not) with this id.
            const auto rlv_worn=[&](const session::Uuid& id) -> const world::Object* {
                if(const auto* self=rlv_self())for(const auto& object:self->attachments)if(object->description.global_id==id)return object.get();
                return nullptr;
            };
            if(ui)ui->set_chat_object_handler([&](const session::Uuid& id) {
                Ui::ChatObject found;
                if(rlv_worn(id)) {found.worn=true;return found;}
                found.key=world_scene.object_selection(id);
                if(found.key)if(const auto target=world_scene.edit_target(*found.key))found.group_owned=(target->flags&world::object_group_owned_flag)!=0;
                return found;
            },[&](const session::Uuid& id) -> std::optional<session::AttachmentItem> {
                // A child prim speaks for its linkset: the item is its root's.
                const auto* self=rlv_self();const auto* part=rlv_worn(id);
                if(!self || !part || !online || !locomotion_online)return {};
                for(const auto& object:self->attachments)if(!part->description.attachment_item && object->description.local_id==part->description.parent_id) {part=object.get();break;}
                session::AttachmentItem item;item.id=part->description.attachment_item.value_or(session::Uuid{});item.owner=self_id;
                return item;
            });
            rlv::Host rlv_host;
            rlv_host.reply=[&](std::int32_t channel,const std::string& text) {if(online)online->send_script_reply(channel,text);};
            rlv_host.presence=[&](std::span<const session::Uuid> ids) {
                std::vector<rlv::Presence> out(ids.size(),rlv::Presence::unknown);
                const auto* self=rlv_self();if(!self)return out;
                world_scene.index_prims();
                for(std::size_t i=0;i<ids.size();++i)out[i]=world_scene.has_prim(ids[i]) ? rlv::Presence::present : rlv::Presence::absent;
                // One pass over what is worn, however many are asked about.
                for(const auto& object:self->attachments)
                    if(const auto at=std::lower_bound(ids.begin(),ids.end(),object->description.global_id);at!=ids.end() && *at==object->description.global_id)out[std::size_t(at-ids.begin())]=rlv::Presence::worn;
                // A locked attachment that is being put back on is not gone.
                if(rlv_parts)for(std::size_t i=0;i<ids.size();++i)if(out[i]==rlv::Presence::absent && rlv_parts->wardrobe.returning(ids[i]))out[i]=rlv::Presence::unknown;
                return out;
            };
            rlv_host.root=[&](const session::Uuid& id) {
                if(const auto* object=rlv_worn(id)) {
                    const auto* self=rlv_self();
                    for(unsigned depth=0;depth<64 && object->description.parent_id!=self->root->description.local_id;++depth) {
                        const auto& all=self->attachments;
                        const auto parent=std::find_if(all.begin(),all.end(),[&](const auto& other){return other->description.local_id==object->description.parent_id;});
                        if(parent==all.end())return id;
                        object=parent->get();
                    }
                    return object->description.global_id;
                }
                const auto root=world_scene.linkset_root(id);
                return root!=session::Uuid{} ? root : id;
            };
            rlv_host.worn=[&](const session::Uuid& id) {return rlv_worn(id)!=nullptr;};
            rlv_host.distance=[&](const session::Uuid& id) {
                const auto* self=rlv_self();const auto* other=self ? controller_frame->find(id) : nullptr;
                if(!other || !other->pose || !self->pose)return std::numeric_limits<double>::infinity();
                double sum=0;for(unsigned i=0;i<3;++i) {const double d=double(other->pose->position[i])-self->pose->position[i];sum+=d*d;}
                return std::sqrt(sum);
            };
            rlv_host.viewer_version=[] {return std::string(version_text());};
            if(rlv_log)rlv_host.log=[](const std::string& line) {std::cout << "RLV " << line << std::endl;};
            rlv_engine.set_host(rlv_host);
            {
                rlv::Parts::Access access;
                const auto the_session=[&] {return online.get();};
                const auto the_agent=[&] {return self_id;};
                // rlv_wardrobe.h
                access.wardrobe.session=the_session;access.wardrobe.agent=the_agent;
                access.wardrobe.manager=[&]() -> InventoryManager* {return ui ? &ui->wearing() : nullptr;};
                access.wardrobe.attachments=[&]() -> std::optional<std::vector<rlv::Wardrobe::Attached>> {
                    const auto* self=rlv_self();if(!self || !online)return std::nullopt;
                    std::vector<rlv::Wardrobe::Attached> out;
                    for(const auto& object:self->attachments)if(const auto& d=object->description;d.parent_id==self->root->description.local_id) {
                        const auto item=d.attachment_item.value_or(session::Uuid{});
                        out.push_back({d.global_id,item==session::Uuid{} ? std::string() : session::inventory_uuid(item),std::uint8_t(avatar::attachment_selector(object->state))});
                    }
                    return out;
                };
                access.wardrobe.gesture=[&](const std::string& item,const std::string& asset,bool on) {
                    // As the Inventory window's Activate and Deactivate.
                    const auto id=session::parse_uuid(item),asset_id=session::parse_uuid(asset);
                    if(!online || !id || gesture_library.is_active(*id)==on)return;
                    if(!on) {if(online->deactivate_gestures({*id}))gesture_library.deactivate(*id);}
                    else if(asset_id && *asset_id!=session::Uuid{} && online->activate_gesture(*id,*asset_id))gesture_library.activate(*id,*asset_id);
                };
                access.wardrobe.stand_in=[&]() -> std::optional<rlv::Wardrobe::StandIn> {
                    if(online || !rlv_runner)return std::nullopt;
                    return rlv::Wardrobe::StandIn{rlv_runner->shared_tree(),&rlv_runner->outfit(),[&](std::string_view item,bool on,std::uint8_t place) {rlv_runner->change(item,on,place);},
                                                  [&](std::string_view item,bool on) {rlv_runner->gesture(item,on);}};
                };
                // rlv_world.h
                access.world.session=the_session;access.world.agent=the_agent;
                access.world.thing=[&](const session::Uuid& id) -> std::optional<rlv::WorldActions::Thing> {
                    rlv::WorldActions::Thing thing;
                    if(const auto drawn=world_scene.prim_place(id)) {
                        thing.root=drawn->root;thing.wearer=drawn->wearer;thing.hud=drawn->hud;thing.position=drawn->position;thing.part=drawn->part;
                        return thing;
                    }
                    // What the agent wears is known whether or not it is drawn.
                    const auto* worn=rlv_worn(id);if(!worn)return {};
                    thing.root=rlv_engine.host().root(id);thing.wearer=self_id;
                    const auto* root=rlv_worn(thing.root);const auto point=root ? avatar::attachment_selector(root->description.state) : 0u;
                    thing.hud=point>=31 && point<=38;thing.part={worn->description.region,worn->description.local_id,id};
                    return thing;
                };
                access.world.roots=[&](std::uint64_t region,std::span<const std::uint32_t> locals) {
                    std::vector<session::Uuid> out;
                    for(const auto& key:world_scene.local_selections(region,locals))if(const auto object=world_scene.prim_object(key.root);object.id!=session::Uuid{})out.push_back(object.id);
                    return out;
                };
                access.world.place=[&]() -> std::optional<rlv::WorldActions::Place> {
                    const auto* self=rlv_self();if(!self || !self->pose || !online || !locomotion_online || crossing_controller)return {};
                    const auto& root=self->root->description;
                    rlv::WorldActions::Place place;place.region=root.region;place.at={self->pose->position[0],self->pose->position[1],self->pose->position[2]};
                    const auto offset=session::region_offset(root.region,scene_origin);
                    for(unsigned i=0;i<3;++i)place.local[i]=place.at[i]-offset[i];
                    place.self={root.region,root.local_id,root.global_id};
                    if(root.parent_id) {place.seated=true;place.seat=world_scene.prim_object(self->root->parent).id;place.unknown_seat=place.seat==session::Uuid{};}
                    else place.seated=online->ground_sitting();
                    return place;
                };
                access.world.face=[&](float yaw) {window.character.face(yaw);};
                access.world.fly=[&](bool on) {window.character.set_flying(on);};
                access.world.pelvis_to_foot=[&] {return window.pelvis_to_foot;};
                access.world.idle=[&,moved=Clock::now()]() mutable {
                    // The person's last key or mouse move in the viewer. Asked each frame while it matters, and never before.
                    LASTINPUTINFO last{sizeof(LASTINPUTINFO)};
                    if(GetForegroundWindow()==window.handle && GetLastInputInfo(&last))moved=std::max(moved,Clock::now()-std::chrono::milliseconds(GetTickCount()-last.dwTime));
                    return std::chrono::duration<double>(Clock::now()-moved).count();
                };
                access.world.away=[&](bool on) {
                    static const auto pose=*session::parse_uuid("fd037134-85d4-f241-72c6-4f42164fedee"); // the stock "away" animation
                    if(online) {online->set_away(on);if(on)online->start_animation(pose);else online->finish_animation(pose);}
                };
                access.world.stop_building=[&] {if(ui)ui->set_build_mode(false);};
                // rlv_names.h
                access.names.session=the_session;access.names.agent=the_agent;
                // rlv_view.h
                access.view.session=the_session;access.view.agent=the_agent;
                access.view.camera=[&] {return drawn_camera;};
                access.view.aspect=[&] {return window.height ? float(window.width)/float(window.height) : 0.f;};
                access.view.place=[&](const session::Vec3& p) -> std::optional<rlv::View::Point> {
                    const auto offset=session::region_offset(avatar_region,scene_origin);
                    return rlv::View::Point{p[0]+offset[0],p[2],-(p[1]+offset[1])};
                };
                access.view.target=[&](const session::Uuid& id) -> std::optional<rlv::View::Target> {
                    if(id==self_id && window.self_eyes)return rlv::View::Target{*window.self_eyes,2};
                    if(const auto* other=controller_frame && !controller_frame->failed ? controller_frame->find(id) : nullptr;other && other->root && other->pose) {
                        const auto p=(other->motion.valid ? avatar::evaluate_root(other->motion,root_target,avatar_target) : *other->pose).position;
                        return rlv::View::Target{{p[0],p[2]+.75f,-p[1]},2};
                    }
                    if(const auto frame=world_scene.prim_frame(id))return rlv::View::Target{frame->center,frame->radius,frame->anchor,frame->origin};
                    return std::nullopt;
                };
                access.view.male=[&]() -> std::optional<bool> {
                    const auto* self=rlv_self();
                    if(!self || !self->appearance || !avatar_definition)return std::nullopt;
                    return avatar::shape_male(*avatar_definition,self->appearance->parameters);
                };
                access.view.sky=[&] {return ui ? &ui->environment() : rlv_sky.get();};
                access.view.day=[&]() -> std::shared_ptr<const environment::DayCycle> {
                    const auto land=environment_reply ? environment_reply : online ? online->region_environment().value : nullptr;
                    return land ? std::shared_ptr<const environment::DayCycle>(land,&land->day) : rlv_default_day;
                };
                // rlv_vision.h
                access.vision.now=rlv_now;
                access.vision.link=[&](const session::Uuid& id) -> unsigned {
                    if(const auto* object=rlv_worn(id)) {
                        // In the order they came, as link_order has it for the world.
                        unsigned place=1;
                        for(const auto& other:rlv_self()->attachments) {if(other.get()==object)break;place+=other->description.parent_id==object->description.parent_id;}
                        return place;
                    }
                    const auto key=world_scene.object_selection(id);const auto frame=key ? world_scene.prim_frame(id) : std::nullopt;if(!frame)return 1;
                    const auto order=world_scene.link_order(*key);
                    return unsigned(std::ranges::find(order,frame->anchor.id)-order.begin());
                };
                access.vision.squares=[&] {return rlv_parts->view.resolution_divisor();};
                rlv_parts=std::make_unique<rlv::Parts>(rlv_engine,std::move(access));
                window.covered=[&](int x,int y) {
                    return rlv_engine.any() && window.width && window.height && rlv_parts->vision.blocks_touch((float(x)+.5f)/float(window.width),(float(y)+.5f)/float(window.height));
                };
                window.rlv=&rlv_parts->view;
                window.prim_id=[&](SceneId id) {return world_scene.prim_object(id).id;};
                window.note_click=[&](SceneId part,int x,int y) {
                    const auto id=window.prim_id(part);const auto view=renderer.drawn_camera();
                    if(id==session::Uuid{} || !rlv_engine.any())return;
                    std::optional<session::Vec3> at;
                    if(view)if(const auto beyond=camera_surface(*view,x,y,.5f,renderer.width(),renderer.height())) {
                        using namespace DirectX;
                        XMFLOAT3 toward;XMStoreFloat3(&toward,XMVector3Normalize(XMLoadFloat3(&*beyond)-XMLoadFloat3(&view->position)));
                        at=world_scene.prim_hit(part,view->position,toward);
                    }
                    // A menu from a list was not opened by a click on the object: its own place counts.
                    if(!at)if(const auto prim=world_scene.prim_place(id))at=prim->position;
                    if(at)rlv_parts->world.clicked(id,*at);
                };
                window.limit_object_menu=[&](SceneId part) {if(ui)ui->allow_object_edit(rlv_parts->world.may_build() && rlv_parts->world.may_edit(window.prim_id(part)));};
                window.rlv_world=&rlv_parts->world;
            }
            if(ui)ui->set_rlv(&rlv_engine,rlv_parts.get(),{[&] {return rlv_self() && !crossing_controller;},rlv_now,[&](const session::Uuid& id) -> std::optional<bool> {
                if(rlv_worn(id))return false;
                if(!world_scene.has_prim(id))return std::nullopt;
                const auto key=world_scene.object_selection(id);if(!key)return false; // on another avatar
                const auto target=world_scene.edit_target(*key);if(!target)return std::nullopt; // its root is still to come
                return !target->attachment && (target->flags&world::object_you_owner_flag);
            }});
            // Commands without a login (--rlv-script, the pipe's rlv.command). Never made while there is a session: nothing can
            // pass for an object of a person who is logged in.
            const auto rlv_offline=[&]() -> rlv::ScriptRunner* {
                if(online)return nullptr;
                if(!rlv_runner) {
                    if(!ui) {rlv_sky=std::make_unique<environment::Control>();if(environment_local)rlv_sky->set_local(*environment_local,false);}
                    // Switched and reset as Ui::apply_rlv and Ui::reset_rlv do it, the parts with the engine.
                    const auto enable=[&](bool on) {
                        if(ui)ui->hold_rlv(on);
                        else {rlv_engine.set_enabled(on);if(!on)rlv_parts->reset();}
                    };
                    rlv_runner=std::make_unique<rlv::ScriptRunner>(rlv_engine,rlv_host,rlv::ScriptRunner::Viewer{[&](Clock::duration pass) {
                        rlv_ahead+=pass;const auto now=rlv_now();rlv_engine.update(now);rlv_parts->update(now);
                    },enable,[&] {rlv_engine.reset();rlv_parts->reset();},[&](std::string_view directive,std::string_view rest) -> std::optional<std::string> {
                        if(directive=="vision")return rlv_parts->vision.describe();
                        if(directive=="avatar") {
                            const auto at=rlv::vector(rest);if(!at)return std::nullopt;
                            rlv_stand_in=DirectX::XMFLOAT3{(*at)[0],(*at)[2],-(*at)[1]};return "";
                        }
                        if(auto told=rlv_parts->names.offline(directive,rest,[&](std::string_view name) {return rlv_runner->object(name);}))return told;
                        if(auto told=rlv_parts->wardrobe.offline(directive,rest,[&](std::string_view name) {return rlv_runner->object(name);}))return told;
                        return rlv_parts->world.offline(directive,rest,[&](std::string_view name) {return rlv_runner->object(name);});
                    }});
                    enable(true);
                    rlv_engine.set_ready(true);rlv_engine.set_presence_paused(false);
                }
                return rlv_runner.get();
            };
            if(!rlv_script.empty())check(rlv_offline()->load(rlv_script),"--rlv-script could not be read");
            if(ui && environment_local)ui->environment().set_local(*environment_local,false);
            if(ui && environment_edit && !ui->edit_environment_file(*environment_edit))std::cout << "--environment-edit: " << environment_edit->string() << " is not a sky, water or day cycle\n";
            if(ui && opened_url)window.opened_urls.push_back(*opened_url);
            if(ui) {
                ui->set_build_change_handler(send_property);ui->set_build_transform_handler(send_transform);ui->set_build_object_handler(send_object);
                ui->set_build_link_handler(link_selection);
                ui->set_build_part_handler([&](bool next) {
                    if(!ui->build_edit_parts() || !more_selected.empty())return;
                    const auto key=renderer.selected_object();
                    const auto order=world_scene.link_order(key);
                    if(order.size()<2)return;
                    const auto at=std::find(order.begin(),order.end(),renderer.selected_part() ? renderer.selected_part() : order.front());
                    if(at==order.end())return;
                    const auto i=std::size_t(at-order.begin());
                    renderer.highlight_part(key,order[next ? (i+1)%order.size() : (i+order.size()-1)%order.size()]);
                });
                ui->set_build_land_handlers([&]{
                    const auto settings=ui->build_land();const auto selection=online ? online->selected_parcel() : nullptr;
                    const auto ground=avatar_region ? world_worker.terrain(avatar_region) : nullptr;
                    return settings && selection && ground && build::change_selected_land(*online,*selection,*settings,*ground);
                },[&]{land_tool.undo();});
                ui->set_build_duplicate_handler([&]{if(!build_editor.dragging())duplicate_selection({.5f,.5f,0},true);});
                ui->set_reset_skeleton_handler([&](const session::Uuid& avatar){if(skeleton_resets.size()<16)skeleton_resets.push_back(avatar);});
                ui->set_world_drop_handler([&](const std::vector<std::string>& items,int x,int y) {
                    if(!online || !locomotion_online || window.free_pick_pending || window.create_pick_pending)return;
                    const bool control=(GetKeyState(VK_CONTROL)&0x8000)!=0;
                    const auto inventory=online->inventory();
                    const bool rez=!control && inventory && std::any_of(items.begin(),items.end(),[&](const std::string& id){const auto item=inventory->resolve_item(id);return item && (item->type=="object" || item->type=="6");});
                    renderer.queue_camera_focus(x,y);rez_pending=WorldDrop{items,{},{},rez,control};
                });
                ui->set_contents_rez_handler([&](const std::vector<session::Uuid>& items,int x,int y) {
                    if(!online || !locomotion_online || window.free_pick_pending || window.create_pick_pending)return;
                    auto [from,objects]=build_contents.rezzable(items);if(objects.empty())return;
                    renderer.queue_camera_focus(x,y);rez_pending=WorldDrop{{},std::move(objects),from};
                });
                // Every prim the Build window is editing: each selected linkset's, or the prims picked with Edit linked parts.
                build_contents.set_prims([&] {
                    build::ContentsController::Prims prims;
                    const auto add=[&](const std::optional<world::WorldScene::EditTarget>& target) {
                        if(target && editable_target(*target))for(const auto& member:target->members)prims.emplace_back(member.object,member.flags);
                    };
                    add(edit_target_now(renderer.selected_object()));
                    for(const auto& s:more_selected)add(world_scene.edit_target(s.key,s.part));
                    return prims;
                });
                ui->set_texture_picker_handler(texture_request);ui->set_texture_picker_scene(texture_scene);
            }
            // Agent control (agent_control.h, doc/mcp-server.md): the MCP bridge's requests, served at the top of each frame.
            // Positions are in region metres with z up, as Second Life gives them; window.camera is y up (region_point above).
            // The helpers live in this scope rather than a block of their own: the handlers keep references to them.
            using json=nlohmann::json;
            static constexpr const char* state_names[]{"authenticating","mfa","tos","critical","connecting","online","logging_out","offline","failed"};
            static constexpr const char* failure_names[]{"none","invalid_input","rejected","secure_connection","network","timeout","protocol","disconnected","capability","world_overflow"};
            static constexpr const char* capture_states[]{"idle","recording","draining","saving","saved","failed"};
            const auto agent_number=[](const json& params,const char* key,double fallback,double low,double high) {
                if(!params.contains(key))return fallback;
                const auto& value=params[key];
                if(!value.is_number() || !std::isfinite(value.get<double>()) || value.get<double>()<low || value.get<double>()>high)
                    throw AgentError("invalid",std::format("{} must be a number from {:g} to {:g}",key,low,high));
                return value.get<double>();
            };
            const auto agent_vector3=[](const json& value,const char* key) {
                if(!value.is_array() || value.size()!=3 || !std::all_of(value.begin(),value.end(),[](const json& v){return v.is_number() && std::isfinite(v.get<double>());}))
                    throw AgentError("invalid",std::string(key)+" must be [x, y, z]");
                return std::array<float,3>{value[0].get<float>(),value[1].get<float>(),value[2].get<float>()};
            };
            const auto agent_session=[&] {
                json out{{"state",ui ? state_names[unsigned(ui->session_state())] : "offline"},{"online",online && locomotion_online}};
                if(ui && ui->session_failure()!=session::Failure::none)out["failure"]=failure_names[unsigned(ui->session_failure())];
                if(ui && !ui->session_account().empty() && ui->session_state()!=session::State::offline)out["account"]=ui->session_account();
                // Hidden from the person (RLV), so from whoever drives the viewer for them.
                if(ui && ui->place_hidden())return out;
                if(ui && !ui->region_name().empty())out["region"]=ui->region_name();
                if(ui && locomotion_online)if(const auto p=ui->region_position())out["position"]={(*p)[0],(*p)[1],(*p)[2]};
                return out;
            };
            const auto agent_camera=[&] {
                const auto view=window.camera_smoothing.view(window.camera);
                const auto offset=session::region_offset(avatar_region,scene_origin);
                const float sy=std::sin(view.yaw),cy=std::cos(view.yaw),sp=std::sin(view.pitch),cp=std::cos(view.pitch);
                const float degrees=180.f/std::numbers::pi_v<float>;
                float heading=std::atan2(sy,-cy)*degrees;if(heading<0)heading+=360;
                return json{{"position",{view.position.x-offset[0],-view.position.z-offset[1],view.position.y}},
                    {"forward",{sy*cp,-cy*cp,sp}},{"heading_deg",heading},{"pitch_deg",view.pitch*degrees},{"draw_distance",view.draw_distance},
                    {"fov_deg",(window.agent_camera && window.agent_fov ? *window.agent_fov : view.fov)*degrees}, // camera.set's lens shows from the next frame
                    {"mode",window.mouselook ? "mouselook" : window.agent_camera ? "held" : window.free_camera.active() ? "free" : window.character.active() ? "avatar" : "fly"}};
            };
            const auto agent_overridden=[&](std::string_view key) {
                if(key=="graphics.render_thread")return agent_render_thread.has_value();
                if(const auto* s=agent_switch(key))return s->value.has_value();
                return std::ranges::any_of(agent_overrides,[&](const auto& o){return o.first->key==key;});
            };
            agent.handle("viewer.status",[&](const json&) {
                json out{{"pid",GetCurrentProcessId()},{"renderer",indexed_indirect || !direct_renderer ? "indirect" : "direct"},
                    {"view",{renderer.width(),renderer.height()}},{"vsync",vsync},{"render_thread",render_overlap},{"fps",agent.frames(2).fps},
                    {"session",agent_session()},{"capture",capture_states[unsigned(performance.state())]},{"requests",agent.requests()}};
                if(!performance.directory().empty())out["capture_directory"]=performance.directory().string();
                if(!agent_overrides.empty() || agent_render_thread || agent_switched()) {
                    auto& overrides=out["overrides"]=json::object();
                    for(const auto& [setting,value]:agent_overrides)overrides[setting->key]=value;
                    if(agent_render_thread)overrides["graphics.render_thread"]=*agent_render_thread;
                    for(const auto& s:agent_switches)if(s.value)overrides[s.key]=*s.value;
                }
                return AgentReply{out};
            });
            agent.handle("viewer.quit",[&](const json&) {PostMessageW(window.handle,WM_CLOSE,0,0);return AgentReply{{{"closing",true}}};});
            agent.handle("session.status",[&](const json&) {
                auto out=agent_session();
                if(ui)out["saved_accounts"]=ui->saved_accounts();
                return AgentReply{out};
            });
            agent.handle("session.login",[&](const json& params) {
                if(!ui)throw AgentError("refused","This run has no login screen");
                const auto account=params.value("account",std::string()),start=params.value("start",std::string("last"));
                if(start!="last" && start!="home")throw AgentError("invalid","start must be last or home");
                if(const auto refused=ui->start_saved_login(account,start=="home");!refused.empty())
                    throw AgentError(refused.starts_with("No saved") ? "not_found" : "refused",refused);
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::milliseconds(std::int64_t(agent_number(params,"timeout_s",120,5,300)*1000));
                reply.wait=[&]() -> std::optional<json> {
                    using State=session::State;
                    switch(ui->session_state()) {
                    case State::online: if(locomotion_online)return agent_session();return std::nullopt; // in the region, not just accepted
                    case State::mfa: case State::tos: case State::critical: return agent_session(); // the person answers these in the viewer
                    case State::failed: case State::offline:
                        throw AgentError("failed",std::string("The login ended: ")+failure_names[unsigned(ui->session_failure())]);
                    default: return std::nullopt;
                    }
                };
                reply.last=[&]{return agent_session();};
                return reply;
            });
            agent.handle("session.logout",[&](const json&) {
                if(!ui || !ui->request_logout())throw AgentError("offline","Not logged in");
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(60);
                reply.wait=[&]() -> std::optional<json> {
                    const auto state=ui->session_state();
                    if(state==session::State::offline || state==session::State::failed)return agent_session();
                    return std::nullopt;
                };
                reply.last=[&]{return agent_session();};
                return reply;
            });
            agent.handle("camera.get",[&](const json&) {return AgentReply{agent_camera()};});
            agent.handle("camera.set",[&](const json& params) {
                if(!rlv_parts->view.pictures_allowed())throw AgentError("refused",std::string(session::gate_refusal));
                if(!params.contains("position"))throw AgentError("invalid","position is required: [x, y, z] in region metres, z up");
                const auto position=agent_vector3(params["position"],"position");
                std::optional<std::array<float,3>> forward;
                if(params.contains("look_at")) {
                    const auto at=agent_vector3(params["look_at"],"look_at");
                    forward=std::array{at[0]-position[0],at[1]-position[1],at[2]-position[2]};
                }
                else if(params.contains("forward"))forward=agent_vector3(params["forward"],"forward");
                float yaw=window.camera.yaw,pitch=window.camera.pitch;
                const float radians=std::numbers::pi_v<float>/180.f;
                if(forward) {
                    const auto& f=*forward;const float length=std::hypot(f[0],f[1],f[2]);
                    if(!(length>1e-4f))throw AgentError("invalid","look_at must differ from position");
                    pitch=std::asin(std::clamp(f[2]/length,-1.f,1.f));
                    if(std::hypot(f[0],f[1])>1e-4f*length)yaw=std::atan2(f[0],-f[1]);
                }
                if(params.contains("heading_deg")) {const float h=float(agent_number(params,"heading_deg",0,-720,720))*radians;yaw=std::atan2(std::sin(h),-std::cos(h));}
                if(params.contains("pitch_deg"))pitch=float(agent_number(params,"pitch_deg",0,-89.9,89.9))*radians;
                const auto offset=session::region_offset(avatar_region,scene_origin);
                end_free_drag(window,false);window.free_camera.reset();
                window.camera.position={position[0]+offset[0],position[2],-(position[1]+offset[1])};
                window.camera.yaw=yaw;window.camera.pitch=std::clamp(pitch,-1.5f,1.5f);
                window.agent_camera=true;window.camera_smoothing.reset();
                window.agent_fov.reset();
                if(params.contains("fov_deg") && !params["fov_deg"].is_null())window.agent_fov=float(agent_number(params,"fov_deg",60,1,140))*radians;
                return AgentReply{agent_camera()};
            });
            agent.handle("camera.release",[&](const json&) {return_to_avatar(window);return AgentReply{agent_camera()};});
            // Test scenes (test_scenes.h, doc/test-scenes.md): which there are, and another opened in a viewer started in one.
            agent.handle("scene.list",[&](const json&) {
                json scenes=json::array();
                for(const auto& scene:test_scenes::list()) {
                    json views=json::array();
                    for(const auto& view:scene.views) {
                        json v{{"name",view.name},{"position",view.position},{"look_at",view.look_at}};
                        if(view.fov)v["fov_deg"]=*view.fov;
                        if(!view.settings.empty())v["settings"]=view.settings;
                        views.push_back(std::move(v));
                    }
                    scenes.push_back({{"name",scene.name},{"title",scene.title},{"views",views}});
                }
                json out{{"scenes",scenes},{"folder",test_scenes::folder().string()}};
                if(test_scene)out["open"]=test_scene->name;
                return AgentReply{out};
            });
            agent.handle("scene.open",[&](const json& params) {
                if(!test_scene)throw AgentError("refused","This viewer was not started in a test scene (--test-scene)");
                const auto name=params.value("name",test_scene->name),view_name=params.value("view",std::string());
                const auto scene=test_scenes::find(name);
                if(!scene)throw AgentError("not_found","No test scene "+name+"; scene.list names them");
                const auto* view=view_name.empty() ? nullptr : scene->view(view_name);
                if(!view_name.empty() && !view)throw AgentError("not_found","Scene "+name+" has no view "+view_name);
                if(scene->name!=test_scene->name || params.value("reload",false)) {
                    if(!open_test_scene(*scene,view))throw AgentError("failed","The scene's replay could not be read");
                    if(ui)ui->set_test_scenes(test_scenes::list(),scene->name);
                } else if(view)show_test_view(*view);
                return AgentReply{json{{"scene",scene->name},{"view",view_name},{"generation",scene_generation}}};
            });
            agent.handle("picture.take",[&](const json& params) {
                if(performance.recording())throw AgentError("busy","A capture is recording, and a picture would stall one of its frames");
                if(agent_picture)throw AgentError("busy","A picture is already being taken");
                agent_picture=params.value("ui",false);agent_picture_done.reset();
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(15);
                reply.wait=[&]() -> std::optional<json> {
                    if(!agent_picture_done)return std::nullopt;
                    const auto done=std::exchange(agent_picture_done,std::nullopt);
                    if(!done->error.empty())throw AgentError("failed",done->error);
                    return json{{"path",done->path},{"width",done->width},{"height",done->height}};
                };
                reply.last=[&] {agent_picture.reset();return json{{"minimized",window.minimized}};};
                return reply;
            });
            agent.handle("settings.list",[&](const json& params) {
                // A run with no Settings window (--world-replay) has the values it started with for the person's.
                const auto filter=params.value("filter",std::string());
                const auto yours=ui ? ui->graphics_settings() : unattended_graphics;
                json list=json::array();
                const auto add=[&](json entry) {
                    if(filter.empty() || entry["key"].get<std::string>().find(filter)!=std::string::npos)list.push_back(std::move(entry));
                };
                for(const auto& setting:agent_settings()) {
                    json entry{{"key",setting.key},{"kind",setting.kind},{"value",setting.get(graphics)},{"user_value",setting.get(yours)}};
                    if(!setting.minimum.is_null()) {entry["minimum"]=setting.minimum;entry["maximum"]=setting.maximum;}
                    if(!setting.choices.is_null())entry["choices"]=setting.choices;
                    if(setting.nullable)entry["nullable"]=true;
                    if(!setting.saved)entry["saved"]=false;
                    if(agent_overridden(setting.key))entry["overridden"]=true;
                    add(std::move(entry));
                }
                json thread{{"key","graphics.render_thread"},{"kind","bool"},{"value",render_overlap},{"user_value",ui ? ui->render_thread() : render_overlap}};
                if(agent_render_thread)thread["overridden"]=true;
                add(std::move(thread));
                for(const auto& s:agent_switches) {
                    json entry{{"key",s.key},{"kind","bool"},{"value",s.value.value_or(true)},{"user_value",true},{"saved",false}};
                    if(s.value)entry["overridden"]=true;
                    add(std::move(entry));
                }
                return AgentReply{list};
            });
            agent.handle("settings.set",[&](const json& params) {
                if(!params.contains("values") || !params["values"].is_object() || params["values"].empty())
                    throw AgentError("invalid","values must be an object of setting keys and values; settings_list names them");
                const bool persist=params.value("persist",false);
                if(!ui && persist)throw AgentError("refused","This run has no Settings window to keep a setting in; set it without persist");
                auto preview=persist ? ui->graphics_settings() : graphics;
                std::vector<std::pair<const AgentSetting*,json>> changes;std::optional<bool> thread;
                std::vector<std::pair<AgentSwitch*,bool>> switches;
                for(const auto& [key,value]:params["values"].items()) {
                    if(auto* s=agent_switch(key)) {
                        if(!value.is_boolean())throw AgentError("invalid",key+" must be true or false");
                        if(persist)throw AgentError("refused",key+" can only be overridden");
                        switches.emplace_back(s,value.get<bool>());continue;
                    }
                    if(key=="graphics.render_thread") {
                        if(!value.is_boolean())throw AgentError("invalid","graphics.render_thread must be true or false");
                        if(persist)throw AgentError("refused","graphics.render_thread can only be overridden; Settings > Performance > Frame keeps it");
                        thread=value.get<bool>();continue;
                    }
                    const auto* setting=agent_setting(key);
                    if(!setting)throw AgentError("not_found","No setting "+key+"; settings_list names them");
                    if(!rlv_parts->view.sky_allowed() && (key=="graphics.time_of_day" || key=="graphics.day_position" || key=="graphics.sun_heading" || key=="graphics.sun_elevation"))
                        throw AgentError("refused",std::string(session::gate_refusal));
                    if(persist && !setting->saved)throw AgentError("refused",key+" is not kept in the preferences; set it without persist");
                    try {setting->set(preview,value);} catch(const std::invalid_argument& e) {throw AgentError("invalid",e.what());}
                    changes.emplace_back(setting,value);
                }
                json out{{"persisted",persist},{"values",json::object()}};
                for(const auto& [setting,value]:changes)out["values"][setting->key]=setting->get(preview);
                if(thread)out["values"]["graphics.render_thread"]=*thread;
                for(const auto& [s,on]:switches) {out["values"][s->key]=on;s->value=on;s->apply(on);}
                for(const auto& [setting,value]:changes)std::erase_if(agent_overrides,[&](const auto& o){return o.first==setting;});
                if(persist) {
                    ui->set_graphics_settings(preview);
                    for(const auto& [setting,value]:changes)UserPrefs::Save(setting->key,setting->get(preview));
                } else {
                    for(const auto& [setting,value]:changes)agent_overrides.emplace_back(setting,setting->get(preview));
                    if(thread)agent_render_thread=thread;
                }
                return AgentReply{out};
            });
            agent.handle("settings.reset",[&](const json& params) {
                json removed=json::array();
                if(!params.contains("keys")) {
                    for(const auto& [setting,value]:agent_overrides)removed.push_back(setting->key);
                    if(agent_render_thread)removed.push_back("graphics.render_thread");
                    for(auto& s:agent_switches)if(s.value) {removed.push_back(s.key);reset_agent_switch(s);}
                    agent_overrides.clear();agent_render_thread.reset();
                    return AgentReply{json{{"reset",removed}}};
                }
                if(!params["keys"].is_array())throw AgentError("invalid","keys must be a list of setting keys");
                for(const auto& key:params["keys"]) {
                    if(!key.is_string())throw AgentError("invalid","keys must be a list of setting keys");
                    const auto name=key.get<std::string>();
                    if(name=="graphics.render_thread") {if(agent_render_thread) {agent_render_thread.reset();removed.push_back(name);}continue;}
                    if(auto* s=agent_switch(name)) {if(s->value) {reset_agent_switch(*s);removed.push_back(name);}continue;}
                    if(std::erase_if(agent_overrides,[&](const auto& o){return o.first->key==name;}))removed.push_back(name);
                }
                return AgentReply{json{{"reset",removed}}};
            });
            agent.handle("capture.start",[&](const json& params) {
                if(performance.busy())throw AgentError("busy",performance.recording() ? "A capture is already recording" : "The last capture is still saving");
                const double seconds=agent_number(params,"seconds",15,1,600),previous=performance_seconds;
                // The capture starts in this frame's loop (performance_requested); F4 keeps its own length.
                performance_seconds=seconds;performance_requested=true;
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(10);
                reply.wait=[&,previous,seconds]() -> std::optional<json> {
                    if(performance_requested)return std::nullopt;
                    performance_seconds=previous;
                    if(performance.recording())return json{{"directory",performance.directory().string()},{"seconds",seconds}};
                    throw AgentError("failed",performance.status());
                };
                reply.last=[&,previous] {performance_seconds=previous;return json{{"state",capture_states[unsigned(performance.state())]}};};
                return reply;
            });
            agent.handle("capture.stop",[&](const json&) {
                using State=PerformanceCapture::State;
                if(!performance.busy()) {
                    if(performance.state()==State::saved)return AgentReply{{{"directory",performance.directory().string()},{"state","saved"}}};
                    throw AgentError("not_found","No capture is recording");
                }
                if(performance.recording())performance.stop("agent");
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(120);
                reply.wait=[&]() -> std::optional<json> {
                    if(performance.busy())return std::nullopt;
                    if(performance.state()!=State::saved)throw AgentError("failed",performance.status());
                    return json{{"directory",performance.directory().string()},{"state","saved"}};
                };
                return reply;
            });
            // The resource monitor's latest half-second sample (resource_monitor.h): the frame split by part, what limits it,
            // processor, memory and video memory against budget, network, disk, the busiest threads.
            const auto agent_monitor_detail=[]() -> std::optional<json> {
                using namespace monitor;
                std::deque<Sample> samples;std::vector<ThreadGroup> threads;
                ResourceMonitor::instance().copy(samples,threads);
                if(samples.empty())return std::nullopt;
                const auto& s=samples.back();const auto a=analyse(samples);
                static constexpr const char* limits[]{"none","gpu","application thread","draw (render thread)","vsync cap","unmeasured"};
                json cpu=json::object(),gpu=json::object(),video=json::object();
                for(unsigned i=0;i<cpu_part_count;++i)if(s.cpu[i]>=.005f)cpu[cpu_part_names[i]]=s.cpu[i];
                if(s.gpu_valid)for(unsigned i=0;i<gpu_part_count;++i)if(s.gpu[i]>=.005f)gpu[gpu_part_names[i]]=s.gpu[i];
                for(unsigned i=0;i<video_part_count;++i)video[video_part_names[i]]=s.video[i];
                std::sort(threads.begin(),threads.end(),[](const auto& x,const auto& y){return x.cores>y.cores;});
                json busiest=json::array();
                for(std::size_t i=0;i<threads.size() && i<6;++i)busiest.push_back({{"name",threads[i].name},{"count",threads[i].count},{"cores",threads[i].cores}});
                return json{{"fps",s.fps},{"frame_ms",s.frame_ms},{"frame_p99_ms",s.frame_low_ms},{"frame_max_ms",s.frame_max_ms},{"stutters",s.stutters},
                    {"work_ms",s.work_ms},{"gpu_ms",s.gpu_valid ? json(s.gpu_ms) : json()},{"gpu_wait_ms",s.gpu_wait_ms},{"present_ms",s.present_ms},
                    {"cpu_parts_ms",cpu},{"gpu_parts_ms",gpu},{"limit",limits[unsigned(a.limit)]},
                    {"processor",{{"cores",s.cores},{"process_percent",s.process_percent},{"machine_percent",s.machine_percent}}},
                    {"memory",{{"private_bytes",s.private_bytes},{"working_set_bytes",s.working_set},{"ram_available_bytes",s.ram_available},{"ram_total_bytes",s.ram_total},
                        {"vram_bytes",s.vram},{"vram_budget_bytes",s.vram_budget},{"vram_shared_bytes",s.vram_shared},{"video_bytes",video}}},
                    {"network",{{"udp_in_kbps",s.udp_in_kbps},{"udp_out_kbps",s.udp_out_kbps},{"http_in_kbps",s.http_in_kbps},{"http_out_kbps",s.http_out_kbps},
                        {"packets_in",s.packets_in},{"packets_out",s.packets_out},{"resent",s.resent},{"ping_ms",s.ping_ms},{"loss_percent",s.loss_percent}}},
                    {"disk",{{"read_kBps",s.disk_read_kBps},{"write_kBps",s.disk_write_kBps},{"cache_bytes",s.cache_bytes},{"cache_limit_bytes",s.cache_limit}}},
                    {"scene",{{"avatars",s.avatars},{"instances",s.instances},{"visible_instances",s.visible_instances},{"occluded",s.occluded},
                        {"draws",s.draws},{"triangles",s.triangles},{"shadow_draws",s.shadow_draws},{"lights",s.lights},{"particles",s.particles},{"probes",s.probes}}},
                    {"busiest_threads",busiest},{"sample_s",std::chrono::duration<double>(ResourceMonitor::period).count()}};
            };
            agent.handle("metrics",[&](const json& params) {
                // detail turns the resource monitor on (it costs frame time: the renderer measures in detail while it runs) and
                // off again; the person's own Resource Monitor window keeps it on.
                if(params.contains("detail")) {
                    auto& resource=monitor::ResourceMonitor::instance();
                    const bool on=params["detail"].is_boolean() && params["detail"].get<bool>();
                    if(on && !resource.active()) {resource.set_active(true);agent_monitor=true;}
                    else if(!on && agent_monitor) {if(!(ui && ui->resource_monitor_open()))resource.set_active(false);agent_monitor=false;}
                }
                const auto f=agent.frames(agent_number(params,"seconds",5,.5,30));
                json out{{"frames",{{"count",f.count},{"seconds",f.seconds},{"fps",f.fps},{"median_ms",f.median_ms},{"p99_ms",f.p99_ms},{"max_ms",f.max_ms}}}};
                const auto world=world_worker.stats();
                out["scene"]={{"prims",world.prims},{"meshes",world.meshes},{"sculpts",world.sculpts},{"avatars",world.avatars},{"attachments",world.attachments}};
                {const auto reuse=Ui::layout_reuse();out["ui"]={{"layout_reuse",reuse.on},{"layouts_formatted",reuse.formatted},{"layouts_reused",reuse.reused}};}
                {
                    // Avatars not drawn, and why (the Asset streaming window's list).
                    const auto& a=avatars.stats();json held=json::array();
                    for(const auto& h:avatars.held())held.push_back({{"name",h.name},{"reason",h.reason}});
                    out["avatars"]={{"failed",a.failed},{"rejected",a.rejected},{"error",a.error},{"held",held}};
                }
                out["streaming"]={{"world_input_queued",world.input_queued},{"world_output_queued",world.output_queued},
                    {"mesh_ready",world.mesh_ready},{"mesh_pending",world.mesh_pending},{"mesh_failed",world.mesh_failed}};
                if(assets) {
                    const auto pipeline=assets.stats();const auto report=assets.report();
                    auto& s=out["streaming"];
                    s["fetch_queued"]=pipeline.fetch_queued;s["fetching"]=pipeline.fetching;s["decode_queued"]=pipeline.decode_queued;s["decoding"]=pipeline.decoding;
                    for(const auto& [name,summary]:{std::pair{"textures",&report.textures},std::pair{"meshes",&report.meshes},std::pair{"materials",&report.materials},
                                                    std::pair{"legacy_materials",&report.legacy},std::pair{"animations",&report.animations}})
                        s[name]={{"pending",summary->pending},{"ready",summary->ready},{"failed",summary->failed}};
                }
                // The scene's own textures (the rows above are the decoded cache's, which keeps only what fits in RAM):
                // records it keeps, those with nothing shown yet, and the objects refused a record, which draw without.
                {
                    const auto t=world_scene.texture_counts(renderer);
                    out["scene_textures"]={{"records",t.representations},{"ready",t.representation_ready},{"pending",t.representation_pending},
                        {"failed",t.representation_failed},{"visible_pending",t.visible_pending},{"evicted",t.evicted},{"work_queued",t.queued},
                        {"downloading",t.downloading},{"uploading",t.uploading},{"refused_objects",t.deferred_objects},
                        {"refused_material_objects",world_scene.material_counts(false).deferred_objects},
                        {"refused_legacy_objects",world_scene.legacy_counts(false).deferred_objects},
                        {"evictions",t.evictions},{"step_downs",t.step_downs},{"in_view",world_scene.texture_report(renderer)}};
                }
                if(ui)if(const auto r=ui->render_stats();r.valid)
                    out["render"]={{"draws",r.draws},{"triangles",r.triangles},{"occluded_draws",r.occluded_draws},{"occluded_objects",r.occluded_objects}};
                PROCESS_MEMORY_COUNTERS_EX memory{};
                if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)))
                    out["memory"]={{"private_bytes",memory.PrivateUsage},{"working_set_bytes",memory.WorkingSetSize}};
                // The interface's textures (font atlases and pictures) against what pictures may use.
                if(ui){out["memory"]["ui_texture_bytes"]=ui->texture_bytes();out["memory"]["ui_texture_budget_bytes"]=ui->texture_budget();}
                if(!monitor::ResourceMonitor::instance().active())return AgentReply{out};
                // Just turned on, the monitor has its first sample half a second later.
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(3);
                reply.wait=[out,agent_monitor_detail]() mutable -> std::optional<json> {
                    auto detail=agent_monitor_detail();
                    if(!detail)return std::nullopt;
                    out["detail"]=std::move(*detail);return out;
                };
                reply.last=[out] {return out;};
                return reply;
            });
            agent.handle("teleport",[&](const json& params) {
                if(!ui || !online || !locomotion_online)throw AgentError("offline","Not in the world");
                auto to=params.value("to",std::string());
                if(to.empty())throw AgentError("invalid","to is required: a SLURL, Region/x/y/z, or home");
                const bool home=to=="home";
                if(!home && to.find("://")==std::string::npos)to="secondlife://"+to;
                const auto errors=ui->teleport_errors();
                if(const auto refused=home ? online->teleport_home() : online->teleport(to);!refused.empty())throw AgentError("refused",refused);
                // Done when the session has the new region's circuit, the avatar is placed, and a second has gone by in which
                // the simulator could still say it failed.
                auto cleared=std::make_shared<Clock::time_point>();
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::milliseconds(std::int64_t(agent_number(params,"timeout_s",90,5,300)*1000));
                reply.wait=[&,errors,cleared]() -> std::optional<json> {
                    if(ui->teleport_errors()!=errors)throw AgentError("refused",ui->last_teleport_error());
                    if(!online || online->teleporting() || !locomotion_online) {*cleared={};return std::nullopt;}
                    if(*cleared==Clock::time_point{})*cleared=Clock::now();
                    if(Clock::now()-*cleared<std::chrono::seconds(1))return std::nullopt;
                    return agent_session();
                };
                reply.last=[&] {auto out=agent_session();out["teleporting"]=online && online->teleporting();return out;};
                return reply;
            });
            agent.handle("wait.for",[&](const json& params) {
                const auto condition=params.value("condition",std::string());
                const double quiet=agent_number(params,"quiet_s",3,0,60);
                const auto began=Clock::now();
                const auto waited=[began] {return std::chrono::duration<double>(Clock::now()-began).count();};
                AgentReply reply;reply.deadline=began+std::chrono::milliseconds(std::int64_t(agent_number(params,"timeout_s",60,1,300)*1000));
                if(condition=="online") {
                    reply.wait=[&,waited]() -> std::optional<json> {
                        if(!online || !locomotion_online)return std::nullopt;
                        auto out=agent_session();out["waited_s"]=waited();return out;
                    };
                    reply.last=[&] {return agent_session();};
                    return reply;
                }
                if(condition.starts_with("frames:")) {
                    std::uint64_t count=0;const auto text=std::string_view(condition).substr(7);
                    if(std::from_chars(text.data(),text.data()+text.size(),count).ec!=std::errc{} || !count || count>100000)
                        throw AgentError("invalid","frames:N needs N from 1 to 100000");
                    const auto target=agent.frame()+count;
                    reply.wait=[&,target,count,waited]() -> std::optional<json> {
                        if(agent.frame()<target)return std::nullopt;
                        return json{{"frames",count},{"waited_s",waited()}};
                    };
                    return reply;
                }
                if(condition!="settled")throw AgentError("invalid","condition must be settled, online or frames:N");
                // Settled (doc/performance/captures.md): no fetch, decode or world worker queue, and the ready counts unchanged
                // for quiet_s. Some assets stay pending for good, so pending counts are reported, not waited out.
                struct Settle {Clock::time_point next{},quiet_since{};std::uint64_t ready=UINT64_MAX;json last;};
                auto state=std::make_shared<Settle>();
                reply.wait=[&,state,quiet,waited]() -> std::optional<json> {
                    const auto now=Clock::now();
                    if(now<state->next)return std::nullopt;
                    state->next=now+std::chrono::milliseconds(250);
                    const auto world=world_worker.stats();
                    json busy=json::object(),pending=json::object();std::uint64_t ready=world.mesh_ready;
                    const auto note=[&](const char* name,std::size_t value) {if(value)busy[name]=value;};
                    note("world_input_queued",world.input_queued);note("world_output_queued",world.output_queued);
                    if(assets) {
                        const auto pipeline=assets.stats();const auto report=assets.report();
                        note("fetch_queued",pipeline.fetch_queued);note("fetching",pipeline.fetching);
                        note("decode_queued",pipeline.decode_queued);note("decoding",pipeline.decoding);
                        for(const auto& [name,summary]:{std::pair{"textures",&report.textures},std::pair{"meshes",&report.meshes},std::pair{"materials",&report.materials},
                                                        std::pair{"legacy_materials",&report.legacy},std::pair{"animations",&report.animations}}) {
                            ready+=summary->ready;if(summary->pending)pending[name]=summary->pending;
                        }
                    }
                    if(!busy.empty() || ready!=state->ready) {state->quiet_since=now;state->ready=ready;}
                    const double still=std::chrono::duration<double>(now-state->quiet_since).count();
                    state->last={{"busy",busy},{"pending",pending},{"ready",ready},{"quiet_s",still}};
                    if(!busy.empty() || still<quiet)return std::nullopt;
                    return json{{"waited_s",waited()},{"ready",ready},{"pending",pending},{"online",online && locomotion_online}};
                };
                reply.last=[state] {return state->last;};
                return reply;
            });
            agent.handle("window.set",[&](const json& params) {
                if(!params.contains("width") || !params.contains("height"))throw AgentError("invalid","width and height are required, in pixels");
                const auto width=unsigned(agent_number(params,"width",0,64,8192)),height=unsigned(agent_number(params,"height",0,64,8192));
                if(window.borderless)toggle_borderless(window);
                if(IsZoomed(window.handle) || IsIconic(window.handle))ShowWindow(window.handle,SW_RESTORE);
                RECT rect{0,0,LONG(width),LONG(height)};
                AdjustWindowRectExForDpi(&rect,DWORD(GetWindowLongPtrW(window.handle,GWL_STYLE)),FALSE,DWORD(GetWindowLongPtrW(window.handle,GWL_EXSTYLE)),GetDpiForWindow(window.handle));
                SetWindowPos(window.handle,nullptr,0,0,rect.right-rect.left,rect.bottom-rect.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                window.remember_placement=false; // a size an agent chose is not kept for the person's next launch
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(5);
                reply.wait=[&,width,height]() -> std::optional<json> {
                    if(renderer.width()!=width || renderer.height()!=height)return std::nullopt;
                    return json{{"view",{width,height}}};
                };
                reply.last=[&] {return json{{"view",{renderer.width(),renderer.height()}}};};
                return reply;
            });
            agent.handle("object.at",[&](const json& params) {
                if(!params.contains("x") || !params.contains("y"))throw AgentError("invalid","x and y are required: window pixels from the top left");
                const int x=int(agent_number(params,"x",0,0,16383)),y=int(agent_number(params,"y",0,0,16383));
                if(unsigned(x)>=window.width || unsigned(y)>=window.height)
                    throw AgentError("invalid","x and y must lie inside the window, "+std::to_string(window.width)+" by "+std::to_string(window.height));
                if(window.free_pick_pending || renderer.camera_focus_pending())throw AgentError("busy","A pick is already under way");
                // The camera's own pick (as Alt+click uses): read back from the GPU with a later frame.
                renderer.queue_camera_focus(x,y);
                AgentReply reply;reply.deadline=Clock::now()+std::chrono::seconds(5);
                reply.wait=[&]() -> std::optional<json> {
                    if(renderer.camera_focus_pending())return std::nullopt;
                    const auto hit=renderer.take_camera_focus();
                    if(!hit)return json{{"hit",false}};
                    const auto offset=session::region_offset(avatar_region,scene_origin);
                    const auto& p=hit->point;const auto view=window.camera_smoothing.view(window.camera);
                    json out{{"hit",true},{"point",{p.x-offset[0],-p.z-offset[1],p.y}},
                        {"distance",std::hypot(p.x-view.position.x,p.y-view.position.y,p.z-view.position.z)}};
                    if(!hit->anchor.id)out["kind"]="terrain";
                    else if(const auto part=world_scene.world_part(SceneId(hit->anchor.id),hit->anchor.lifetime)) {
                        out["kind"]="object";
                        out["object"]={{"id",session::inventory_uuid(part->id)},{"local_id",part->local},{"region_handle",part->region}};
                    }
                    else out["kind"]="avatar or attachment";
                    return out;
                };
                return reply;
            });
            agent.handle("world.freeze",[&](const json& params) {
                if(!ui)throw AgentError("refused","This run has no interface");
                if(!params.contains("on") || !params["on"].is_boolean())throw AgentError("invalid","on must be true or false");
                ui->set_world_frozen(params["on"].get<bool>());
                return AgentReply{json{{"frozen",ui->world_frozen()}}};
            });
            agent.handle("dev.actions",[&](const json&) {auto actions=Ui::dev_actions();actions.push_back("vscode_link_listen");actions.push_back("posebox_link_offline");actions.push_back("posebox_link_accept");return AgentReply{json{{"actions",actions}}};});
            agent.handle("dev.run",[&](const json& params) {
                const auto name=params.value("name",std::string());
                // The VS Code link without a script open, to check its protocol (script_link.h).
                if(name=="vscode_link_listen") {
                    if(!script_link.listen())throw AgentError("refused",script_link.error());
                    return AgentReply{json{{"ran",name}}};
                }
                // The poseBOX link without a login: the first avatar of the offline world passes for the player's.
                if(name=="posebox_link_offline") {
                    if(online || !controller_frame || controller_frame->avatars.empty())throw AgentError("refused","Only in an offline world with an avatar");
                    if(self_id==session::Uuid{})self_id=controller_frame->avatars.front()->id;
                    posebox_offline=true;return AgentReply{json{{"ran",name}}};
                }
                if(name=="posebox_link_accept") {
                    if(online || !ui || !posebox_link.accept_offline(*ui))throw AgentError("refused","Only in an offline world, while poseBOX is asked about");
                    return AgentReply{json{{"ran",name}}};
                }
                if(!ui || !ui->run_dev_action(name))throw AgentError("not_found","No Dev menu action "+name+"; dev_actions names them");
                return AgentReply{json{{"ran",name}}};
            });
            // RLV without a login (rlv_script.h): a line of its script language, and what is held. Refused with a session.
            agent.handle("rlv.command",[&](const json& params) {
                auto* runner=rlv_offline();
                if(!runner)throw AgentError("refused","Only in a viewer without a session (scene_open or --test-scene): commands here pass for an object's");
                auto line=params.value("line",std::string());
                if(line.empty()) {
                    const auto object=params.value("object",std::string("object")),text=params.value("text",std::string());
                    if(text.empty() || object.find(' ')!=std::string::npos)throw AgentError("invalid","text is required: \"@detach=n\"");
                    line=object+" "+text;
                }
                if(line.size()>8192 || line.find('\n')!=std::string::npos)throw AgentError("invalid","One line of up to 8192 bytes");
                runner->line(line);
                json out=json::array();std::istringstream lines(runner->take_output());
                for(std::string text;std::getline(lines,text);)out.push_back(text);
                return AgentReply{json{{"output",out}}};
            });
            agent.handle("rlv.state",[&](const json&) {
                if(online)throw AgentError("refused","Only in a viewer without a session: what a person's objects hold is theirs to see");
                json objects=json::array();
                for(const auto& id:rlv_engine.objects()) {
                    json entries=json::array();
                    for(const auto& entry:rlv_engine.entries())if(entry.object==id)entries.push_back(entry.text());
                    objects.push_back({{"id",session::inventory_uuid(id)},{"name",rlv_engine.object_name(id)},{"holds",std::move(entries)}});
                }
                return AgentReply{json{{"enabled",rlv_engine.enabled()},{"ready",rlv_engine.ready()},{"revision",rlv_engine.revision()},{"objects",std::move(objects)}}};
            });
            agent.handle("ui.windows",[&](const json&) {
                if(!ui)throw AgentError("refused","This run has no interface");
                return AgentReply{json{{"windows",ui->agent_windows()}}};
            });
            agent.handle("ui.elements",[&](const json& params) {
                if(!ui)throw AgentError("refused","This run has no interface");
                const auto window=params.value("window",std::string());
                if(window.empty())throw AgentError("invalid","window is required: an id from ui_windows");
                auto out=ui->agent_elements(window,std::size_t(agent_number(params,"limit",200,1,1000)));
                if(out.is_null())throw AgentError("not_found","No element "+window);
                return AgentReply{out};
            });
            agent.handle("ui.click",[&](const json& params) {
                if(!ui)throw AgentError("refused","This run has no interface");
                const auto window=params.value("window",std::string()),id=params.value("id",std::string()),text=params.value("text",std::string());
                if(id.empty() && text.empty())throw AgentError("invalid","id or text is required");
                if(const auto why=ui->agent_click(window,id,text);!why.empty())
                    throw AgentError(why.starts_with("refused") ? "refused" : why.starts_with("No ") ? "not_found" : "invalid",why.starts_with("refused: ") ? why.substr(9) : why);
                return AgentReply{json{{"clicked",id.empty() ? text : id}}};
            });
            agent.handle("ui.type",[&](const json& params) {
                if(!ui)throw AgentError("refused","This run has no interface");
                const auto id=params.value("id",std::string()),text=params.value("text",std::string());
                if(id.empty())throw AgentError("invalid","id is required");
                if(const auto why=ui->agent_type(id,text,params.value("submit",false));!why.empty())
                    throw AgentError(why.starts_with("refused") ? "refused" : why.starts_with("No ") ? "not_found" : "invalid",why.starts_with("refused: ") ? why.substr(9) : why);
                return AgentReply{json{{"typed",id}}};
            });
            agent.handle("chat.read",[&](const json& params) {
                if(!ui)throw AgentError("refused","This run has no interface");
                return AgentReply{ui->agent_chat(std::uint64_t(agent_number(params,"since",0,0,1e15)),std::size_t(agent_number(params,"limit",50,1,500)))};
            });
            // Requests served while a capture records go in its manifest (agent_requests), so an agent's capture says what it did.
            agent.observe=[&](std::string_view method) {
                if(!performance.recording() || method=="capture.stop")return;
                const std::string name(method);
                agent_capture_requests[name]=agent_capture_requests.value(name,0)+1;
                performance.annotate("agent_requests",agent_capture_requests);
            };
            if(ui)ui->set_agent_control(&agent);
            agent.set_enabled(agent_control_on);
            const auto start = Clock::now();
            const double loop_started=since_launch();
            auto previous = start, last_camera_snapshot = start, last_asset_diagnostics = start;
            unsigned frame = 0;
            // An avatar frame was begun ahead of the draw and is waiting for its finish.
            const bool overlap_avatars=overlap_avatars_option.value_or(!frame_limit) && !avatar_alternate;
            // Bounded runs count on a mesh being usable in the frame it arrives.
            avatars.set_async_mesh_preparation(overlap_avatars);
            // While a frame is drawn from scene_snapshot, avatar_thread begins, finishes and
            // publishes the poses of the next one. It touches the avatar coordinator, the asset
            // client and the world scene; the main thread touches none of them until it has
            // waited for it, which it does as soon as the draw returns.
            SceneSnapshot scene_snapshot;
            // Refreshing the snapshot is per-instance work; spread it over a few threads.
            avatar::Pool snapshot_pool(std::clamp(std::thread::hardware_concurrency()/4,1u,4u),"Snapshot workers");
            const unsigned snapshot_workers=std::clamp(std::thread::hardware_concurrency()/4,1u,4u);
            const SceneSnapshot::Ranges snapshot_ranges=[&](std::size_t count,const std::function<void(std::size_t,std::size_t)>& work) {
                if(count<2048) {work(0,count);return;}
                struct Range {
                    const std::function<void(std::size_t,std::size_t)>* work;std::size_t first,last;
                    static void run(void* p,std::stop_token) {const auto& r=*static_cast<Range*>(p);(*r.work)(r.first,r.last);}
                };
                std::array<Range,4> ranges{};std::array<avatar::PoseJob,4> jobs{};
                for(unsigned i=0;i<snapshot_workers;++i) {
                    ranges[i]={&work,count*i/snapshot_workers,count*(i+1)/snapshot_workers};jobs[i]={&ranges[i],Range::run};
                }
                check(snapshot_pool.begin(std::span<const avatar::PoseJob>(jobs).first(snapshot_workers)),"scene snapshot pool busy");
                snapshot_pool.wait(true);
            };
            const avatar::AvatarRenderFrame* overlapped_frame=nullptr; // finished ahead of this frame; null: do it here
            const avatar::AvatarRenderFrame* overlapped_next=nullptr;
            bool overlapped_complete=false,avatar_thread_running=false;
            struct OverlapTimes {double begin=0,finish=0,publish=0;} overlapped_ms;
            FrameWorker avatar_thread("Avatar frame");
            // The frame itself is drawn on render_thread while this thread simulates the particles of
            // the next one and takes the window's messages. Off for bounded runs unless asked for, as
            // the avatar thread is, so that they stay one thread's sequence of steps.
            render_overlap=render_thread_option.value_or(!frame_limit);
            FrameWorker render_thread("Render");
            // Takes the renderer's copy of the scene beside the interface's update (see the frame loop).
            FrameWorker gather_thread("Scene copy");
            // The window's messages are taken once beside each draw, this long before the draw is expected
            // to end (by the length of the last ones), on a timer fine enough for that.
            double draw_expected_ms=0;constexpr double take_margin_ms=2.5;
            struct LateTimer {
                HANDLE handle=CreateWaitableTimerExW(nullptr,nullptr,0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,TIMER_ALL_ACCESS);
                ~LateTimer() {if(handle)CloseHandle(handle);}
            } late_timer;
            // Particle images the renderer can draw, asked of it before the draw that the simulation runs beside.
            std::map<session::Uuid,std::uint64_t> particle_ready;
            struct LoopOverlap {double total=0,layout=0,particles=0,avatar_wait=0,scene=0,world=0,publish=0,peek=0,collect=0;unsigned messages=0,syncs=0;} loop_overlap;
            // What a performance capture counts for each frame, apart from what is read off the frame itself:
            // the asset pipeline, the world worker and walks of the scene's textures, materials and sculpts.
            // It took 0.6 to 0.9 ms a frame before the draw, of a frame the capture was there to measure, so
            // it is counted beside the draw once the next frame's scene is in place, and that frame reports
            // it; a frame with no such count (the first of a capture, or no render thread) counts as before.
            const auto count_for_capture=[&] {
                return std::tuple{assets.stats(),world_worker.stats(false),world_scene.texture_counts(renderer),world_scene.material_counts(false),
                    world_scene.legacy_counts(false),world_scene.sculpt_counts(renderer,false),assets.http_stats(),texture::codec_stats()};
            };
            std::optional<decltype(count_for_capture())> counted_ahead;
            // The next frame's world update and avatar content were done beside the last draw; whether the
            // scene was live before that update, for what the frame does when it comes alive or goes.
            bool scene_ahead=false,ahead_was_live=false;
            bool frame_interval_valid = false;
            const auto& instances = scene.instances;
            // The light each frame: a World menu preset (a moment of the default day), or the region's day cycle at the current
            // time with its sky's own light, ambient and haze (doc/environment-settings.md, phases 4
            // and 6), or midday until it arrives.
            std::uint64_t environment_revision=0;
            // A new region or parcel environment blends in from the sky on screen over 5 s (section 11); one that arrives
            // mid-blend starts again from what is showing.
            std::optional<environment::Sky> shown_sky,blend_from_sky;Clock::time_point blend_start{};
            // Its water the same way (phase 7): what the renderer gets this frame, Prism's own water when none.
            std::optional<environment::Water> shown_water,blend_from_water;std::optional<RegionWater> region_water;
            // The person's own layers (environment_control.h) draw over all of that. layer_key is the revision of the layer
            // drawn last (0 for none): a change blends from what is on screen over the new layer's transition, or over the
            // release transition when the layers go. blend_seconds is how long the blend under way takes.
            std::uint64_t layer_key=0;float blend_seconds=5;bool blend_scripted=false; // it began from a script's sky (RLV)
            // What frame_environment drew, for the Environment window (kept, so reporting it each frame reuses its storage).
            environment::Shown shown_report;
            // The sun, moon and star textures the sky drawn this frame names (frame_environment sets them).
            std::array<session::Uuid,SkyTextures::count> sky_images{};SkyTextures sky_textures;
            // The sky's clouds this frame (src/cloud_field.cpp): the sky drawn, the viewer's scroll offset (it
            // carries across skies, section 11) and the renderer's handles for the sky's two cloud textures.
            std::optional<environment::Sky> cloud_sky;clouds::Scroll cloud_scroll;double cloud_seconds=-1;
            std::array<std::uint64_t,2> cloud_handles{no_texture,no_texture};
            const auto sky_handles=[&](const std::array<std::uint64_t,SkyTextures::count>& all) {
                cloud_handles={all[SkyTextures::cloud],all[SkyTextures::cloud_next]};
                return std::array<std::uint64_t,3>{all[SkyTextures::sun],all[SkyTextures::moon],all[SkyTextures::star]};
            };
            const auto frame_clouds=[&](double seconds) {
                if(!cloud_sky)return CloudFrame{};
                if(cloud_seconds>=0 && !world_frozen && !(ui && ui->environment().clouds_paused()))cloud_scroll.advance(std::clamp(seconds-cloud_seconds,0.,1.),cloud_sky->cloud_scroll_rate,graphics.clouds.drift);
                cloud_seconds=seconds;
                // The render-space origin's corner of the grid: region handles hold global x and y in metres.
                const std::array<double,2> origin{double(scene_origin>>32),-double(scene_origin&0xffffffffu)};
                auto result=clouds::frame(*cloud_sky,graphics.clouds,cloud_scroll,origin,world_scene.water_height().value_or(20.f));
                result.texture=cloud_handles[0];result.next=cloud_handles[1];
                return result;
            };
            const auto default_day=lighting::load_default_day(PRISM_DEFAULT_DAY);
            if (!default_day) std::cout << "Default day did not load; time of day presets move only the light\n";
            rlv_default_day=default_day;
            const auto shared_environment=[&] {
                return environment_reply ? session::Session::RegionEnvironment{1,environment_reply,"captured reply"} :
                    online ? online->region_environment() : session::Session::RegionEnvironment{};
            };
            // The World menu's time slider with no region sky: Second Life's default day. A test scene's own sky is a moment of
            // it with the sun turned where the scene wants it, and a pinned sun with no sky at all turns that day's midday.
            const auto default_sky_position=[&]() -> std::optional<float> {
                const bool scene=test_scene && (test_scene->day_position || test_scene->sun),pinned=graphics.sun_heading && graphics.sun_elevation;
                if(!default_day || !(graphics.day_position || scene || pinned))return std::nullopt;
                return graphics.day_position ? *graphics.day_position : scene ? test_scene->day_position.value_or(.5f) : .5f;
            };
            const auto default_day_sky=[&](float position) {
                auto sky=environment::sample_sky(*default_day,position,1);
                if(sky && !graphics.day_position && test_scene && test_scene->sun)sky->sun_rotation=compass_sun((*test_scene->sun)[0],(*test_scene->sun)[1]);
                return sky;
            };
            // What frame_environment would draw had no script set a sky (RLV): the person's `own` layer, or what is below it.
            if(ui)ui->environment().set_beneath([&](const environment::Layer* own) {
                environment::Control::Picture out;
                if(own && own->fixed()) {if(own->sky)out.sky=*own->sky;if(own->water)out.water=*own->water;return out;}
                if(const auto preset=graphics.time_of_day;preset && !own) {
                    if(default_day)out.sky=environment::sample_sky(*default_day,graphics.day_position.value_or(lighting::default_day_position(*preset)),1);
                    return out;
                }
                const auto shared=own ? session::Session::RegionEnvironment{} : shared_environment();
                if(!own && !shared.value) {if(const auto at=default_sky_position())out.sky=default_day_sky(*at);return out;}
                const auto& day=own ? *own->day : shared.value->day;
                const double now=world_frozen ? frozen_day : std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
                const float at=own && own->position ? *own->position : graphics.day_position ? *graphics.day_position : day_position_override ? *day_position_override :
                    environment::day_position(now,own ? own->day_length : shared.value->day_length,own ? own->day_offset : shared.value->day_offset);
                out.sky=environment::sample_sky(day,at,1);out.water=environment::sample_water(day,at);
                return out;
            });
            const auto frame_environment=[&](std::optional<lighting::Preset> preset) {
                sky_images={};cloud_sky.reset();region_water.reset();
                bool scripted=false; // the sky is a script's (RLV): the person's own time and sun do not turn it
                const auto drawn=[&](const environment::Sky& given) {
                    // graphics.sun_heading and sun_elevation hold the sun where a test wants it, whatever the sky.
                    auto sky=given;
                    if(graphics.sun_heading && graphics.sun_elevation && !scripted)sky.sun_rotation=compass_sun(*graphics.sun_heading,*graphics.sun_elevation);
                    // Cloud textures only while clouds are drawn, so turning them off fetches nothing more.
                    const bool cloudy=graphics.clouds.mode!=CloudMode::off;
                    sky_images={sky.textures.sun,sky.textures.moon,sky.textures.bloom,cloudy ? sky.textures.cloud : session::Uuid{},cloudy ? sky.next.cloud : session::Uuid{}};cloud_sky=sky;
                    // The physical sky's light depends on the camera's height above the water.
                    const float altitude=std::clamp(window.camera.position.y-world_scene.water_height().value_or(20.f),1.f,50000.f);
                    return lighting::sky_environment(sky,{graphics.physical_sky,physical_sky_override.value_or(false) || !graphics.physical_sky_look.matched,altitude,graphics.physical_sky_look});
                };
                // Blends this frame's sky and water from what was on screen when the blend began, keeps them as what is
                // shown, and gives the water to the renderer.
                const auto settle=[&](std::optional<environment::Sky>& sky,std::optional<environment::Water>& water) {
                    const float t=std::chrono::duration<float>(Clock::now()-blend_start).count()/blend_seconds;
                    if (sky && blend_from_sky) {if (t<1) sky=environment::blend(*blend_from_sky,*sky,t); else blend_from_sky.reset();}
                    if (water && blend_from_water) {if (t<1) water=environment::blend(*blend_from_water,*water,t); else blend_from_water.reset();}
                    shown_sky=sky;shown_water=water;
                    if (water) region_water=RegionWater{water->fog_color,water->fog_density,water->underwater_fog_mod,water->fresnel_scale,water->fresnel_offset,
                        water->scale_above,water->scale_below,water->blur_multiplier,water->normal_scale,water->wave1_direction,water->wave2_direction};
                };
                using Source=environment::Shown::Source;
                auto* const control=ui ? &ui->environment() : rlv_sky.get();
                const auto report=[&](Source source,std::string_view name,std::optional<float> position,std::int32_t length,std::int32_t offset) {
                    if (!control) return;
                    shown_report.source=source;shown_report.name.assign(name);shown_report.sky=shown_sky;shown_report.water=shown_water;
                    shown_report.day_position=position;shown_report.day_length=length;shown_report.day_offset=offset;shown_report.layer=layer_key;
                    shown_report.scripted=scripted || (blend_scripted && (blend_from_sky || blend_from_water));
                    control->set_shown(shown_report);
                };
                // The edit layer, else the local one (with no interface, --environment-local's).
                const environment::Layer* const layer=control ? control->active() : environment_local ? &*environment_local : nullptr;
                scripted=control && layer && control->scripted() && layer==&*control->scripted();
                // The layers going this frame: a region or parcel change made under them blends in over their release
                // transition, not its own 5 s.
                bool released=false;
                if (const std::uint64_t key=layer ? layer->revision : 0;key!=layer_key) {
                    layer_key=key;released=!layer;
                    const float seconds=layer ? layer->transition : control ? control->release_transition() : 0.f;
                    if (seconds>0 && shown_sky) {blend_from_sky=shown_sky;blend_from_water=shown_water;blend_start=Clock::now();blend_seconds=seconds;blend_scripted=shown_report.scripted;}
                    else {blend_from_sky.reset();blend_from_water.reset();}
                }
                if (layer) {
                    // A day runs at its own length and offset (or shows the editor's scrubber, or a time chosen on a
                    // slider); a fixed sky and water hold still and have no time to follow.
                    std::optional<environment::Sky> sky;std::optional<environment::Water> water;std::optional<float> position;
                    if (layer->day) {
                        const double now=world_frozen ? frozen_day : std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
                        position=layer->position ? *layer->position : graphics.day_position && !scripted ? *graphics.day_position :
                            day_position_override && !scripted ? *day_position_override : environment::day_position(now,layer->day_length,layer->day_offset);
                        if(ui && !scripted)ui->follow_day_position(*position);
                        sky=environment::sample_sky(*layer->day,*position,1);water=environment::sample_water(*layer->day,*position);
                    } else {
                        if (layer->sky) sky=*layer->sky;
                        if (layer->water) water=*layer->water;
                    }
                    settle(sky,water);
                    report(scripted ? Source::script : control && control->edit() && layer==&*control->edit() ? Source::edit : Source::local,layer->name,position,
                        layer->day ? layer->day_length : 0,layer->day ? layer->day_offset : 0);
                    return sky ? drawn(*sky) : lighting::midday_environment();
                }
                if (preset) {
                    // A preset shows its keyframe of Second Life's default day, sky and all; a time chosen on a slider
                    // (Time of Day, photo mode) shows that time of the default day instead.
                    const float at=graphics.day_position.value_or(lighting::default_day_position(*preset));
                    if(ui)ui->follow_day_position(at);
                    const auto sky=default_day ? environment::sample_sky(*default_day,at,1) : std::nullopt;
                    // A region's environment arriving after it blends from what is drawn here.
                    shown_sky=sky;shown_water.reset();blend_from_sky.reset();blend_from_water.reset();
                    constexpr std::array<std::string_view,4> preset_names{"Sunrise","Midday","Sunset","Midnight"};
                    report(Source::preset,preset_names[std::size_t(*preset)%preset_names.size()],at,0,0);
                    return sky ? drawn(*sky) : lighting::preset_environment(*preset);
                }
                const auto region=shared_environment();
                if (const auto at=region.value ? std::nullopt : default_sky_position())
                    if (const auto sky=default_day_sky(*at)) {
                        shown_sky=sky;shown_water.reset();blend_from_sky.reset();blend_from_water.reset();
                        report(Source::default_day,default_day->name,*at,
                            environment::default_day_length,environment::default_day_offset);
                        return drawn(*sky);
                    }
                if (!region.value && ui) ui->follow_day_position(.5f);
                // Plain midday is no sky to blend from: the next region's environment shows at once.
                if (!region.value) {
                    shown_sky.reset();shown_water.reset();blend_from_sky.reset();blend_from_water.reset();
                    report(Source::midday,{},std::nullopt,0,0);
                    return lighting::midday_environment();
                }
                const auto& value=*region.value;
                const double now=world_frozen ? frozen_day : std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
                const float position=graphics.day_position ? *graphics.day_position : day_position_override ? *day_position_override : environment::day_position(now,value.day_length,value.day_offset);
                if(ui)ui->follow_day_position(position);
                auto sky=environment::sample_sky(value.day,position,1);
                auto water=environment::sample_water(value.day,position);
                const auto now_steady=Clock::now();
                if (region.revision!=environment_revision) {
                    environment_revision=region.revision;
                    std::cout << "Region environment: " << region.source << " '" << value.day.name << "', day " << value.day_length
                              << " s, offset " << value.day_offset << " s, position " << position << '\n';
                    if (water) std::cout << "Region water: fog colour " << water->fog_color[0] << ' ' << water->fog_color[1] << ' ' << water->fog_color[2]
                                         << ", density " << water->fog_density << '\n';
                    if (!released) {blend_from_sky=shown_sky;blend_from_water=shown_water;blend_start=now_steady;blend_seconds=5;blend_scripted=shown_report.scripted;}
                }
                settle(sky,water);
                report(region.source=="parcel" ? Source::parcel : region.source=="default day" ? Source::default_day : Source::region,value.day.name,position,
                    value.day_length,value.day_offset);
                if (!sky) return lighting::midday_environment();
                return drawn(*sky);
            };
            // The parts of the loop that lie outside a frame's own timers, for performance captures
            // (captures.md, "Timing boundaries"): the message pump and what follows it up to the frame's
            // start, and after the draw, the wait for the avatar thread and the rest of the loop body.
            // The last two belong to the frame before the one they are reported with.
            double loop_pump_ms=0,loop_avatar_wait_ms=0,loop_tail_ms=0;
            Clock::time_point loop_head_start{};
            const auto pump=[&] {
                const bool timed=performance.recording();pump_timed=timed;
                const auto begin=timed ? Clock::now() : Clock::time_point{};
                const bool running=pump_messages();
                loop_head_start=timed ? Clock::now() : Clock::time_point{};
                loop_pump_ms=timed ? std::chrono::duration<double,std::milli>(loop_head_start-begin).count() : 0.;
                return running;
            };
            // Settings > Performance > Frame: frames are held back to the limit for the window in front or behind others,
            // waited out before the messages are taken so input is fresh. Minimized windows and bounded runs keep their own pace.
            const HANDLE pace_timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
            Clock::time_point pace_next{};
            const auto pace=[&] {
                const float fps=GetForegroundWindow()==window.handle ? graphics.foreground_fps : graphics.background_fps;
                if(frame_limit || fixed_tick || window.minimized || !pace_timer || !(fps>0)) {pace_next={};return;}
                const auto interval=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1./fps));
                const auto now=Clock::now();
                if(pace_next==Clock::time_point{} || now-pace_next>interval)pace_next=now; // behind by a frame: start over
                if(pace_next>now) {
                    LARGE_INTEGER due;due.QuadPart=-std::max<long long>(1,std::chrono::duration_cast<std::chrono::nanoseconds>(pace_next-now).count()/100);
                    if(SetWaitableTimer(pace_timer,&due,0,nullptr,nullptr,FALSE))WaitForSingleObject(pace_timer,1000);
                }
                pace_next+=interval;
            };
            while ((pace(),renderer.begin_latency_frame(),pump()) && (!frame_limit || frame < frame_limit)) {
                agent.serve();
                if(ui) {
                    script_link.update(online.get(),*ui);
                    const bool in_world=controller_frame && !controller_frame->failed && controller_frame->find(self_id);
                    posebox_link.update(pose_studio,*ui,in_world && (online ? !online->teleporting() : posebox_offline));
                }
                if(!rlv_script.empty() && !rlv_offline()->step()) {
                    // In one piece, between two lines nothing else prints, and the run is over.
                    std::cout << "==== rlv script\n" << rlv_runner->take_output() << "==== end of rlv script" << std::endl;
                    rlv_script.clear();PostQuitMessage(0);
                }
                if(!ui) {const auto now=rlv_now();rlv_engine.update(now);rlv_parts->update(now);} // with one, Ui::service_session does
                graphics=ui ? ui->graphics_settings() : unattended_graphics;
                render_overlap=agent_render_thread ? *agent_render_thread : render_thread_option.value_or(!frame_limit && (!ui || ui->render_thread()));
                // Bounded runs ask for a pick and read its answer after the same frame.
                renderer.set_pointer_wait(!render_overlap);
                if(max_full_avatars_override)graphics.max_full_avatars=float(*max_full_avatars_override);
                if(temporal_aa_override)graphics.temporal_aa=*temporal_aa_override;
                if(frame_generation_override)graphics.frame_generation=true;
                if(frame_generator_override) {graphics.frame_generation=true;graphics.frame_generator=*frame_generator_override;}
                if(dlss_override)graphics.dlss=true;
                if(no_hdr_override)graphics.hdr.enabled=false;
                if(resolution_scale_override) {graphics.resolution_scaling=*resolution_scale_override<1;graphics.resolution_scale=*resolution_scale_override;}
                if(time_of_day_override)graphics.time_of_day=*time_of_day_override;
                if(ambient_occlusion_override)graphics.ambient_occlusion.enabled=*ambient_occlusion_override;
                if(screen_gi_override)graphics.screen_gi.enabled=*screen_gi_override;
                if(screen_reflections_override)graphics.screen_reflections.enabled=*screen_reflections_override;
                if(projector_shadows_override)graphics.shadows.projectors=*projector_shadows_override;
                if(fog_density_override) {graphics.volumetric_fog.enabled=true;graphics.volumetric_fog.density=*fog_density_override;}
                if(fog_start_override)graphics.volumetric_fog.start=*fog_start_override;
                if(physical_sky_override)graphics.physical_sky=true;
                if(planar_reflections_override)graphics.water.planar_reflections=*planar_reflections_override;
                if(clouds_override)graphics.clouds.mode=*clouds_override;
                if(rez_override)graphics.rez.style=*rez_override;
                if(cloud_quality_override)graphics.clouds.quality=*cloud_quality_override;
                for(const auto& [member,value]:cloud_value_overrides)graphics.clouds.*member=value;
                hold_settings(scene_held,graphics);hold_settings(view_held,graphics);
                for(const auto& [setting,value]:command_settings)setting->set(graphics,value);
                // The agent's settings, last: they are what it asked for. They go with it.
                if(!agent.connected() && (!agent_overrides.empty() || agent_render_thread || agent_switched())) {
                    agent_overrides.clear();agent_render_thread.reset();for(auto& s:agent_switches)reset_agent_switch(s);
                }
                if(!agent.connected() && agent_monitor) {
                    if(!(ui && ui->resource_monitor_open()))monitor::ResourceMonitor::instance().set_active(false);
                    agent_monitor=false;
                }
                for(const auto& [setting,value]:agent_overrides)setting->set(graphics,value);
                renderer.set_max_full_avatars(unsigned(graphics.max_full_avatars));renderer.set_shadow_settings(graphics.shadows);renderer.set_probe_settings(graphics.probes);renderer.set_transparency_settings(graphics.transparency);
                window.camera.draw_distance=graphics.draw_distance;world_scene.object_detail(graphics.object_detail);vsync=graphics.vsync;
                // Fixed-tick runs are compared frame for frame, so they batch only when asked to.
                world_scene.membership_cadence(std::chrono::milliseconds(int(scene_batch_override ? *scene_batch_override : fixed_tick ? 0.f : graphics.scene_batch_ms)));
                streaming::set_asset_cache_limit(std::uint64_t(graphics.asset_cache_gib)<<30);
                if (performance.busy()) performance.tick();
                if (performance_requested || (!performance_root.empty() && !performance_started && frame>=performance_warmup)) {
                    performance_requested=false;
                    if (!performance.busy()) start_performance();
                }
                Metrics app_metrics;
                renderer.set_app_metrics(app_metrics);
                const bool profile=performance.recording() || monitor::ResourceMonitor::instance().active();
                const bool diagnostics=renderer.diagnostics_enabled();
                const auto stamp=[&] {return profile ? Clock::now() : Clock::time_point{};};
                const auto elapsed_ms=[&](Clock::time_point begin) {return profile ? std::chrono::duration<double,std::milli>(Clock::now()-begin).count() : 0.;};
                if (window.minimized) {
                    frame_interval_valid = false;
                    if (ui) ui->reset_frame_stats();
                    check(!frame_limit,"bounded capture was minimized");
                    if (ui) ui->service_session();
                    // What scripts put on and take off goes on while nobody looks.
                    if (ui && online && rlv_engine.enabled()) {
                        const auto* self=controller_frame ? controller_frame->find(self_id) : nullptr;
                        std::set<std::string> worn;std::map<std::string,unsigned> points;
                        if (self && self->root) for (const auto& attachment:self->attachments)
                            if (attachment && attachment->description.parent_id==self->root->description.local_id && attachment->description.attachment_item)
                                {const auto id=session::inventory_uuid(*attachment->description.attachment_item);worn.insert(id);points[id]=avatar::attachment_selector(attachment->state);}
                        ui->set_attached_items(std::move(worn),self && self->root && !controller_frame->failed,std::move(points));
                        ui->update_wearing();
                    }
                    if (ui && ui->take_close()) { save_window_state(window); PostQuitMessage(0); }
                    feed_replay(fixed_tick ? double(frame)/60. : std::chrono::duration<double>(Clock::now()-start).count());
                    const bool was_live = world_scene.active();
                    const auto asset_update_started=diagnostics ? Clock::now() : Clock::time_point{};
                    if(!overlapped_frame)begin_avatars(assets);
                    sync_bake_previews();sync_local_textures();world_scene.update(world_worker,renderer,window.camera,assets);scene_ahead=false;
                    const auto& avatar_frame=overlapped_frame ? *overlapped_frame : avatars.finish(observe_avatars,true);
                    const auto head=avatar_frame.head_drops.find(self_id);window.self_head=avatar_frame.self_head;window.pelvis_to_foot=avatar_frame.self_pelvis_to_foot;
                    pose_studio.update(avatar_frame.self_skeleton);window.posing=pose_studio.active() && !pose_studio.linked();if(ui)ui->update_pose_studio();
                    if(const auto& p=avatar_frame.preview_progress;ui)ui->set_animation_progress(p ? std::optional{p->phase} : std::nullopt,p ? p->duration : 0.f,p ? p->keys : nullptr);
                    window.character.settings.head_drop=head==avatar_frame.head_drops.end() ? 0.f : head->second;
                    if(online && world_replay.empty()) for(const auto& [avatar,animation]:avatar_frame.finished_animations)
                        if(avatar==self_id) {online->finish_animation(animation.id);++self_motion.self_finished;}
                    if(!overlapped_frame || !overlapped_complete)world_scene.publish_avatars(avatar_frame,renderer,assets);
                    renderer.capture_avatar_pictures(avatar_previews.captures(avatar_frame));avatar_previews.complete(renderer.take_avatar_pictures());
                    // Moving and turning world prims, on the clock the avatars were just posed against.
                    world_scene.predict_motion(avatar_target,root_target,frame_linksets);
                    world_scene.step_flexible(renderer.impostor_avatars(),world_frozen);
                    overlapped_frame=nullptr;
                    renderer.set_scene_update_ms(diagnostics ? std::chrono::duration<double,std::milli>(Clock::now()-asset_update_started).count() : 0.);
                    renderer.poll_completed();
                    record_avatar_metrics(frame,assets,avatar_frame);
                if (!was_live && world_scene.active() && requested_camera) {window.camera=*requested_camera;window.camera.draw_distance=graphics.draw_distance;}
                    const auto camera=update_view(0);
                    update_audio(camera);
                    if (was_live && !world_scene.active()) SetWindowTextW(window.handle,L"Prism");
                    const auto counts = world_worker.stats();
                    if (world_scene.active() || world_scene.needs_frame() || counts.input_queued || counts.output_queued) {
                        const auto current = world_scene.instance_refs();
                        renderer.draw(current,camera,0,100.,false,false,nullptr);
                    }
                    MsgWaitForMultipleObjectsEx(0,nullptr,100,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
                    previous = Clock::now(); continue;
                }
                if (window.resized && renderer.resize(window.width,window.height)) window.resized = false;
                // Frame generation reads what temporal antialiasing leaves; it remakes the swap chain when it changes.
                renderer.set_frame_generation(graphics.frame_generation && (graphics.temporal_aa || graphics.resolution_scaling || graphics.dlss),
                    graphics.frame_generator>=2 ? unsigned(graphics.frame_generator)-1 : 0);
                renderer.set_dlss(graphics.dlss);
                renderer.set_variable_rate_shading(graphics.variable_rate_shading,graphics.shading_rate_threshold);
                renderer.set_hdr(graphics.hdr.enabled,graphics.hdr.paper_white,graphics.hdr.peak);
                const auto now = Clock::now();
                if(profile) {
                    app_metrics.loop_pump_ms=loop_pump_ms;app_metrics.loop_messages=pumped_messages;
                    app_metrics.loop_slowest_message_ms=pump_slowest_ms;app_metrics.loop_slowest_message=pump_slowest_message;
                    app_metrics.loop_peek_ms=pump_peek_ms;app_metrics.loop_dispatch_ms=pump_dispatch_ms;app_metrics.loop_sent_ms=pump_sent_ms;
                    app_metrics.loop_moves=pump_moves;app_metrics.loop_inputs=pump_inputs;
                    app_metrics.loop_head_ms=loop_head_start==Clock::time_point{} ? 0. : std::chrono::duration<double,std::milli>(now-loop_head_start).count();
                    app_metrics.loop_avatar_wait_ms=loop_avatar_wait_ms;app_metrics.loop_tail_ms=loop_tail_ms;
                    app_metrics.overlap_ms=loop_overlap.total;app_metrics.overlap_particles_ms=loop_overlap.particles;
                    app_metrics.overlap_peek_ms=loop_overlap.peek;app_metrics.overlap_messages=loop_overlap.messages;
                    app_metrics.overlap_syncs=loop_overlap.syncs;app_metrics.overlap_scene_ms=loop_overlap.scene;
                    app_metrics.overlap_collect_ms=loop_overlap.collect;
                    app_metrics.overlap_layout_ms=loop_overlap.layout;app_metrics.overlap_avatar_wait_ms=loop_overlap.avatar_wait;
                    app_metrics.overlap_world_ms=loop_overlap.world;app_metrics.overlap_publish_ms=loop_overlap.publish;
                }
                const double elapsed = fixed_tick ? double(frame)/60. : std::chrono::duration<double>(now-start).count();
                feed_replay(elapsed);
                const double delta = std::chrono::duration<double>(now-previous).count();
                previous = now;
                if (ui && frame_interval_valid) ui->record_frame(delta*1000.);
                move_camera(window,float(std::min(delta,.05)));
                if(camera_turn_rate!=0)window.camera.yaw+=camera_turn_rate*std::numbers::pi_v<float>/180*(fixed_tick ? 1.f/60 : float(std::min(delta,.05)));
                const bool was_live = scene_ahead ? ahead_was_live : world_scene.active();
                const auto asset_update_started=diagnostics ? Clock::now() : Clock::time_point{};
                    if(avatar_alternate)avatars.set_workers((frame/128)%2 ? avatar_workers : 0);
                    auto phase_start=stamp();
                    if(!overlapped_frame)begin_avatars(assets);
                    // Work done ahead on the avatar thread is reported with the frame that uses it;
                    // it was not main-thread time.
                    const OverlapTimes ahead=overlapped_frame ? overlapped_ms : OverlapTimes{};
                    app_metrics.avatar_begin_ms=overlapped_frame ? ahead.begin : elapsed_ms(phase_start);phase_start=stamp();
                    // Done beside the last draw (below): what is left is handing back what the renderer
                    // would not take while a frame was in flight.
                    app_metrics.scene_ahead=scene_ahead;
                    if(scene_ahead)world_scene.retire(renderer);
                    else {sync_bake_previews();sync_local_textures();world_scene.update(world_worker,renderer,window.camera,assets);}
                    app_metrics.world_update_ms=elapsed_ms(phase_start);phase_start=stamp();
                    app_metrics.scene_changes_held=world_scene.membership_held();
                    const auto& avatar_frame=overlapped_frame ? *overlapped_frame : avatars.finish(observe_avatars,true);
                    const auto head=avatar_frame.head_drops.find(self_id);window.self_head=avatar_frame.self_head;window.pelvis_to_foot=avatar_frame.self_pelvis_to_foot;
                    pose_studio.update(avatar_frame.self_skeleton);window.posing=pose_studio.active() && !pose_studio.linked();if(ui)ui->update_pose_studio();
                    if(const auto& p=avatar_frame.preview_progress;ui)ui->set_animation_progress(p ? std::optional{p->phase} : std::nullopt,p ? p->duration : 0.f,p ? p->keys : nullptr);
                    window.character.settings.head_drop=head==avatar_frame.head_drops.end() ? 0.f : head->second;
                    if(online && world_replay.empty()) for(const auto& [avatar,animation]:avatar_frame.finished_animations)
                        if(avatar==self_id) {online->finish_animation(animation.id);++self_motion.self_finished;}
                    const auto scene_publish_start=stamp();
                    // Poses were published ahead; only arrivals, departures and content changes remain.
                    if(!scene_ahead && (!overlapped_frame || !overlapped_complete))world_scene.publish_avatars(avatar_frame,renderer,assets);
                    scene_ahead=false;
                    // Pictures of hidden avatars that are ready now, and the ones the renderer has finished.
                    renderer.capture_avatar_pictures(avatar_previews.captures(avatar_frame));avatar_previews.complete(renderer.take_avatar_pictures());
                    // Moving and turning world prims, on the clock the avatars were just posed against; then flexible
                    // prims, world and worn, bent from where those left them.
                    world_scene.predict_motion(avatar_target,root_target,frame_linksets);
                    world_scene.step_flexible(renderer.impostor_avatars(),world_frozen);
                    app_metrics.avatar_scene_ms=elapsed_ms(scene_publish_start)+ahead.publish;
                    app_metrics.avatar_finish_ms=elapsed_ms(phase_start)+ahead.finish+ahead.publish;
                    app_metrics.app_avatar_ms=elapsed_ms(phase_start)+(overlapped_frame ? 0. : app_metrics.avatar_begin_ms);
                    overlapped_frame=nullptr;
                    renderer.set_scene_update_ms(diagnostics ? std::chrono::duration<double,std::milli>(Clock::now()-asset_update_started).count() : 0.);
                record_avatar_metrics(frame,assets,avatar_frame);
                if (!was_live && world_scene.active() && requested_camera) {window.camera=*requested_camera;window.camera.draw_distance=graphics.draw_distance;}
                if(was_live!=world_scene.active())window.camera_smoothing.reset();
                const auto view_start=stamp();
                const auto camera=update_view(float(delta));
                update_audio(camera);
                const double view_ms=elapsed_ms(view_start);
                // What the interface is told about this frame, and its update. It runs further down, beside the
                // copy of the scene being taken for the renderer; it reads the scene and changes none of it.
                const auto tell_interface=[&] {
                    if(!ui)return;
                    const auto feed_start=stamp();
                    std::set<std::string> worn;std::map<std::string,unsigned> points;
                    const auto* self=controller_frame ? controller_frame->find(self_id) : nullptr;
                    std::optional<session::CommerceObject> stand_target;
                    if(online && locomotion_online && !crossing_controller && self && self->root && !controller_frame->failed) {
                        const auto& root=self->root->description;
                        if(root.parent_id && root.region==avatar_region)
                            stand_target=session::CommerceObject{root.region,root.local_id,root.global_id};
                    }
                    ui->set_stand_target(stand_target);
                    if (self && self->root) for (const auto& attachment:self->attachments)
                        if (attachment && attachment->description.parent_id==self->root->description.local_id && attachment->description.attachment_item)
                            {const auto id=session::inventory_uuid(*attachment->description.attachment_item);worn.insert(id);points[id]=avatar::attachment_selector(attachment->state);}
                    ui->set_attached_items(std::move(worn),online && self && self->root && !controller_frame->failed,std::move(points));
                    if(voice_chat) {
                        voice_chat->apply(ui->voice_settings());
                        // The key's state is read again in case its release went to another window.
                        if(window.voice_talk && !window.keymap.down(window.push_to_talk_key))window.voice_talk=false;
                        voice_chat->set_talking(window.voice_talk && !ui->voice_muted());
                        // Where you are and where you listen from, in Second Life's global frame (doc/voice-protocol.md 5).
                        voice::World world;
                        world.online=online && locomotion_online;world.agent=self_id;world.region=avatar_region;
                        world.teleporting=online && online->teleporting();
                        const double origin_x=double(scene_origin>>32),origin_y=double(std::uint32_t(scene_origin));
                        if(self && self->pose) {
                            const auto& p=self->pose->position;const auto& q=self->pose->rotation;
                            world.avatar=voice::Pose{{origin_x+p[0],origin_y+p[1],double(p[2])},{q[0],q[1],q[2],q[3]}};
                        }
                        // The interface camera looks along (sin yaw cos pitch, sin pitch, cos yaw cos pitch) with y up;
                        // Second Life's camera looks along its +X with z up, turned by heading about z and pitch about y.
                        world.camera.position={origin_x+camera.position.x,origin_y-camera.position.z,double(camera.position.y)};
                        {
                            const float heading=std::atan2(-std::cos(camera.yaw),std::sin(camera.yaw));
                            const float sh=std::sin(heading*.5f),ch=std::cos(heading*.5f),sp=std::sin(-camera.pitch*.5f),cp=std::cos(-camera.pitch*.5f);
                            world.camera.rotation={-sh*sp,ch*sp,sh*cp,ch*cp};
                        }
                        if(online)for(auto& region:online->voice_regions().second)world.regions.push_back({region.handle,std::move(region.caps)});
                        const auto volumes=ui->audio_volumes();world.volume=volumes.master*volumes.voice;
                        if(online)world.blocked=online->blocked_voices();
                        world.gains=ui->voice_gains();
                        if(online && world.online) {
                            const auto permission=online->voice_permission(avatar_region);
                            if(!permission.region)world.not_allowed="Voice is turned off in this region.";
                            else if(!permission.parcel)world.not_allowed="Voice is turned off on this parcel.";
                            world.parcel_channel=permission.parcel_channel;
                        }
                        ui->set_voice(voice_chat->update(std::chrono::steady_clock::now(),world),self_id);
                    }
                    const auto nameplates_start=stamp();
                    ui->set_look_targets(avatar_frame.look_targets,camera,self_id);
                    ui->set_crosshair(window.mouselook);
                    // Mouselook looks from under the player's own nameplate: it is left out.
                    // So are those RLV's @camdraw... hides, and hover text below.
                    const bool dark=rlv_parts->vision.limits_sight();
                    if(window.mouselook || dark) {
                        std::vector<avatar::NameplateAnchor> others;
                        for(const auto& anchor:avatar_frame.nameplates)if(!(window.mouselook && anchor.id==self_id) &&
                            !(dark && anchor.id!=self_id && rlv_parts->vision.beyond_sight({anchor.position.x,anchor.position.z,-anchor.position.y})))others.push_back(anchor);
                        ui->set_nameplates(others,camera,window.width,window.height,self_id);
                    } else ui->set_nameplates(avatar_frame.nameplates,camera,window.width,window.height,self_id);
                    ui->set_radar(avatar_frame.nameplates,camera,self_id,typing_avatars);
                    // Area Search: the roots within its radius of the avatar (the camera until it has a nameplate), once a second.
                    if(ui->area_search_scan_due()) {
                        DirectX::XMFLOAT3 center=camera.position;
                        for(const auto& anchor:avatar_frame.nameplates)if(anchor.id==self_id){center={anchor.position.x,anchor.position.z,-anchor.position.y};break;}
                        ui->set_area_objects(world_scene.area_objects(center,ui->area_search_radius()),online ? avatar_region : 0,
                                             ui->build_mode() ? renderer.selected_object() : SelectionKey{});
                    }
                    // Zoom In: the camera eases over to 2.5 m from the avatar, looking at the head (just under the
                    // nameplate's anchor; the anchors are region axes, z up, the camera's y up).
                    if(window.zoom_avatar) {
                        const auto wanted=*std::exchange(window.zoom_avatar,std::nullopt);
                        for(const auto& anchor:avatar_frame.nameplates)if(anchor.id==wanted && rlv_parts->view.focus_allowed()) {
                            const DirectX::XMFLOAT3 head{anchor.position.x,anchor.position.z-.5f,-anchor.position.y};
                            bool near_it=false;
                            if(move_free_camera(window,[&](FreeCamera& free) {near_it=free.approach(window.camera,head,2.5f);}) && near_it)window.agent_camera=false;
                            break;
                        }
                    }
                    // Zoom In on an Area Search object: the camera eases in until the whole linkset fills most of the view,
                    // and follows its root if it moves.
                    if(window.zoom_object) {
                        const auto key=*std::exchange(window.zoom_object,std::nullopt);
                        const auto frame=rlv_parts->view.focus_allowed() ? world_scene.object_frame(key) : std::nullopt;
                        bool near_it=false;
                        if(frame && move_free_camera(window,[&](FreeCamera& free) {near_it=free.approach(window.camera,frame->center,std::max(frame->radius*2.5f,1.5f));}) && near_it) {
                            window.agent_camera=false;
                            if(frame->anchor.id)window.free_camera.track(frame->anchor,frame->origin);
                        }
                    }
                    app_metrics.app_nameplates_ms=elapsed_ms(nameplates_start);
                    {
                        const auto hover_start=stamp();
                        const auto hover_texts=world_worker.hover_texts();
                        world_scene.place_hover_texts(*hover_texts,hover_text_placements);
                        if(rlv_parts->vision.limits_sight())std::erase_if(hover_text_placements,[&](const world::HoverTextPlacement& text) {
                            return !text.hud && rlv_parts->vision.beyond_sight({text.position[0],text.position[1],text.position[2]});
                        });
                        ui->set_hover_texts(hover_text_placements,camera,renderer.hud_view(),window.width,window.height);
                        app_metrics.app_hover_ms=elapsed_ms(hover_start);
                    }
                    app_metrics.app_view_ms=view_ms+elapsed_ms(feed_start);
                    ui->set_graphics_support(renderer.graphics_support(),!frame_limit); // DLSS can turn out unavailable once it is first tried
                    // With the render thread the layout part runs beside the draw (below).
                    for(const auto& url:std::exchange(window.opened_urls,{}))ui->open_url(url);
                    // A resize the renderer has put off (Renderer::resize): the interface keeps the size it is drawn at.
                    ui->update(window.resized ? renderer.width() : window.width,window.resized ? renderer.height() : window.height,diagnostics,profile,!render_overlap);
                    renderer.set_shadow_mode(graphics.sun_shadows ?
                        (shadow_mode==shadows::Mode::depth_only ? shadows::Mode::depth_only : shadows::Mode::on) : shadows::Mode::off);
                };
                const auto status_start=stamp();
                const auto touch_epoch=online && locomotion_online && world_scene.active() ? world_scene.epoch() : 0;
                if(window.world_touch_epoch!=touch_epoch) {
                    renderer.cancel_world_touch();
                    window.left_pending=false;window.world_press.reset();
                    window.world_touch_epoch=touch_epoch;
                }
                update_camera_cursor(window);
                if (was_live && !world_scene.active()) SetWindowTextW(window.handle,L"Prism");
                if (world_scene.active() && online && now-last_camera_snapshot >= std::chrono::milliseconds(100)) {
                    const auto& c = camera; const float sy = std::sin(c.yaw), cy = std::cos(c.yaw);
                    const float sp = std::sin(c.pitch), cp = std::cos(c.pitch);
                    session::CameraView view;
                    view.position = {c.position.x,-c.position.z,c.position.y};
                    view.draw_distance=graphics.draw_distance;
                    view.at = {sy*cp,-cy*cp,sp}; view.left = {cy,sy,0}; view.up = {-sy*sp,cy*sp,cp};
                    online->set_camera(view); last_camera_snapshot = now;
                }
                if(!asset_diagnostics.empty() && world_scene.active() && now-last_asset_diagnostics>=std::chrono::seconds(10)) {
                    // Explicit local diagnostics contain asset IDs, never capability URLs or account credentials.
                    std::ofstream report(asset_diagnostics,std::ios::trunc);
                    check(bool(report),"asset diagnostics could not be opened");
                    report << "{\"elapsed_ms\":" << std::chrono::duration_cast<std::chrono::milliseconds>(now-start).count()
                           << ",\"textures\":";
                    world_scene.write_texture_issues(report,renderer);
                    const auto summary=assets.report();
                    const std::pair<const char*,const streaming::AssetSummary*> groups[]{
                        {"textures",&summary.textures},{"meshes",&summary.meshes},{"materials",&summary.materials},
                        {"legacy",&summary.legacy},{"animations",&summary.animations}};
                    report << ",\"failures\":["; bool first=true;
                    for(const auto& [kind,group]:groups)for(const auto& failure:group->failures) {
                        if(!first)report << ',';first=false;
                        report << "{\"kind\":\"" << kind << "\",\"id\":\"" << session::inventory_uuid(failure.id)
                               << "\",\"reason\":" << unsigned(failure.reason) << ",\"retryable\":" << unsigned(failure.retryable)
                               << ",\"diagnostic\":" << nlohmann::json(failure.diagnostic).dump() << '}';
                    }
                    report << "]}\n";report.close();check(bool(report),"asset diagnostics could not be written");
                    last_asset_diagnostics=now;
                }
                // Build mode: the edit shown on the selected linkset, and the handles to draw over it.
                app_metrics.app_status_ms=elapsed_ms(status_start);const auto build_start=stamp();
                world_scene.apply_edit();
                {
                    build::Editor::Frame edit_frame;
                    edit_frame.scene=&world_scene;
                    edit_frame.session=online && locomotion_online && world_scene.active() ? online.get() : nullptr;
                    // Shift+click: an object not yet selected joins the selection (and takes the handles); one already
                    // selected leaves it; nothing under the pointer changes nothing. A plain click starts again.
                    {
                        const bool parts=ui && ui->build_edit_parts();
                        const auto same=[&](const Renderer::Selected& a,const Renderer::Selected& b){return a.key==b.key && (!parts || a.part==b.part);};
                        if(renderer.take_selection_pick()) {
                            const Renderer::Selected now{renderer.selected_object(),parts ? renderer.selected_part() : 0};
                            if(window.select_add && last_selected.key.root) {
                                if(!now.key.root)renderer.highlight_part(last_selected.key,last_selected.part);
                                else if(same(now,last_selected)) {
                                    if(more_selected.empty())renderer.clear_selection();
                                    else {const auto next=more_selected.back();more_selected.pop_back();renderer.highlight_part(next.key,next.part);}
                                } else if(const auto found=std::find_if(more_selected.begin(),more_selected.end(),[&](const auto& s){return same(s,now);});found!=more_selected.end()) {
                                    more_selected.erase(found);renderer.highlight_part(last_selected.key,last_selected.part);
                                } else if(more_selected.size()<255)more_selected.push_back(last_selected);
                            } else more_selected.clear();
                            window.select_add=false;
                            if(const auto click=std::exchange(window.build_click,std::nullopt);click && now.key.root && window.note_click)
                                window.note_click(renderer.selected_part() ? renderer.selected_part() : now.key.root,click->x,click->y);
                        }
                        // What may not be edited (RLV) does not stay selected in build mode, from the frame that is so.
                        if(window.rlv_world && window.rlv_world->any() && ui && ui->build_mode()) {
                            const auto barred=[&](const SelectionKey& key,SceneId part) {return !window.rlv_world->may_edit(window.prim_id(part ? part : key.root));};
                            if(const auto key=renderer.selected_object();key.root && barred(key,renderer.selected_part()))renderer.clear_selection();
                            std::erase_if(more_selected,[&](const Renderer::Selected& s){return barred(s.key,s.part);});
                        }
                        last_selected={renderer.selected_object(),parts ? renderer.selected_part() : 0};
                        if(!ui || !ui->build_mode() || !last_selected.key.root)more_selected.clear();
                        std::erase_if(more_selected,[&](const Renderer::Selected& s){return same(s,last_selected) || !world_scene.edit_target(s.key,s.part);});
                        if(!online || !world_scene.active()){parcel_outline.clear();parcel_outline_revision=0;}
                        else if(now-parcel_outline_polled>=std::chrono::milliseconds(250)) {
                            parcel_outline_polled=now;
                            const auto highlight=online->parcel_highlight();
                            if(highlight.objects.empty())parcel_outline.clear();
                            else if(highlight.revision!=parcel_outline_revision || now-parcel_outline_resolved>=std::chrono::seconds(2)) {
                                parcel_outline.clear();parcel_outline_resolved=now;
                                for(const auto& key:world_scene.local_selections(avatar_region,highlight.objects))parcel_outline.push_back({key,0});
                            }
                            parcel_outline_revision=highlight.revision;
                        }
                        // Building and buying own the outline.
                        const bool parcel_shown=ui && !ui->build_mode() && !ui->object_commerce_open() && !parcel_outline.empty();
                        auto outlined=parcel_shown ? parcel_outline : more_selected;
                        if(drop_outlined && drop_outlined->key!=renderer.selected_object())outlined.push_back(*drop_outlined);
                        renderer.set_more_selected(std::move(outlined));
                        if(ui)ui->set_build_selected(last_selected.key.root ? more_selected.size()+1 : 0);
                        // The linked part counter: with Edit linked parts and one object selected, the prim's link number.
                        if(ui) {
                            std::optional<int> number;std::size_t count=0;bool cycle=false;
                            if(ui->build_mode() && parts && last_selected.key.root && more_selected.empty()) {
                                if(!(part_order.key==last_selected.key) || Clock::now()-part_order.at>std::chrono::seconds(1))
                                    part_order={last_selected.key,world_scene.link_order(last_selected.key),Clock::now()};
                                const auto& order=part_order.order;
                                const SceneId part=last_selected.part ? last_selected.part : order.empty() ? 0 : order.front();
                                if(const auto at=std::find(order.begin(),order.end(),part);at!=order.end()) {
                                    number=order.size()==1 ? 0 : int(at-order.begin())+1;count=order.size();cycle=count>1;
                                }
                            }
                            ui->set_build_part(number,count,cycle);
                        }
                        if(ui) {
                            std::vector<SelectionKey> keys;
                            if(ui->build_mode() && online && last_selected.key.root) {
                                keys.push_back(last_selected.key);
                                for(const auto& s:more_selected)if(std::find(keys.begin(),keys.end(),s.key)==keys.end())keys.push_back(s.key);
                            }
                            if(keys!=land_impact.keys){land_impact={};land_impact.keys=std::move(keys);land_impact.due=!land_impact.keys.empty();}
                            if(!land_impact.keys.empty() && now-land_impact.polled>=std::chrono::milliseconds(500)) {
                                const bool first=land_impact.polled==Clock::time_point{};land_impact.polled=now;
                                auto cost=world_scene.cost_roots(land_impact.keys,avatar_region);
                                if(cost.signature!=land_impact.signature) {
                                    land_impact.signature=cost.signature;land_impact.due=true;
                                    if(!first)land_impact.ask_at=now+std::chrono::seconds(1);
                                }
                                if(cost.roots.empty())land_impact.value.reset();
                                else if(land_impact.due && now>=land_impact.ask_at)
                                    if(const auto query=online->request_land_impact(std::move(cost.roots))){land_impact.query=query;land_impact.due=false;}
                            }
                            if(land_impact.query)if(const auto reply=online->land_impact();reply.query==land_impact.query) {
                                land_impact.query=0;land_impact.value=reply.total ? std::optional(int(*reply.total)) : std::nullopt;
                            }
                            ui->set_build_land_impact(land_impact.value);
                        }
                    }
                    edit_frame.selected=renderer.selected_object();edit_frame.agent_region=avatar_region;
                    edit_frame.part=renderer.selected_part();edit_frame.edit_parts=ui && ui->build_edit_parts();
                    for(const auto& s:more_selected)edit_frame.others.push_back({s.key,s.part});
                    // Select face: the picked faces belong to the selection they were picked in.
                    if(picked_key!=edit_frame.selected || !ui || !ui->build_face_mode()){picked_faces.clear();picked_key={};}
                    renderer.set_selection_filter(edit_frame.edit_parts ? edit_frame.part : 0,picked_faces);
                    if(build_editor.dragging())renderer.hide_selection_outline();
                    if(ui && ui->build_mode() && world_scene.active()) {
                        edit_frame.selecting=true;
                        edit_frame.tool=ui->build_tool();
                        // As in the reference viewer, Ctrl rotates and Ctrl+Shift stretches while held.
                        if(edit_frame.tool && !build_editor.dragging() && GetForegroundWindow()==window.handle && !key_down(VK_MENU) &&
                           !ui->keyboard_captured() && key_down(VK_CONTROL))
                            edit_frame.tool=key_down(VK_SHIFT) ? build::Tool::stretch : build::Tool::rotate;
                        edit_frame.settings=ui->build_settings();
                    }
                    // Vertex snap held (V): the move tool snaps vertices (not while typing).
                    edit_frame.vertex_key=ui && ui->build_mode() && GetForegroundWindow()==window.handle && !key_down(VK_MENU) &&
                        !ui->keyboard_captured() && window.keymap.down(window.vertex_snap_key);
                    // Aim at cursor: Ctrl+Shift once the free rotation sphere is being dragged (before that they choose Stretch).
                    edit_frame.aim_key=build_editor.dragging() && GetForegroundWindow()==window.handle && key_down(VK_CONTROL) && key_down(VK_SHIFT);
                    edit_frame.view={camera,window.width,window.height,float(GetDpiForWindow(window.handle))/96.f};
                    {
                        const auto hud=renderer.hud_view();
                        edit_frame.hud_view=edit_frame.view;edit_frame.hud_view.hud=true;
                        edit_frame.hud_view.zoom=hud.zoom;edit_frame.hud_view.near_depth=hud.near_depth;
                    }
                    auto overlay=build_editor.update(edit_frame);
                    // Pose studio's handles, never in a photo.
                    if(ui) {
                        pose::Gizmo::Frame pose_frame;pose_frame.view=edit_frame.view;pose_frame.local=ui->pose_local();
                        pose_frame.shown=ui->pose_handles() && !ui->photo_wanted() && !pose_studio.linked();
                        auto handles=pose_gizmo.update(pose_studio,pose_frame);
                        overlay.insert(overlay.end(),handles.begin(),handles.end());
                    }
                    // Stretch textures: a stretch just let go waits for each prim's new size, from its size as the drag began.
                    if(build_editor.take_stretched())for(const auto& start:world_scene.edit_starts())wait_for_stretch(start.key,start.id,start.scale);
                    follow_stretches();
                    // Shift+drag: the copy stays where the selection stood (the simulator still has it there).
                    if(build_editor.take_copy())duplicate_selection({0,0,0},false);
                    // Surface snap: one pick at a time, through the object being moved.
                    if(!surface_picking && !renderer.camera_focus_pending() && !rez_pending && !window.free_pick_pending && !window.create_pick_pending)
                        if(const auto pixel=build_editor.take_surface_pick()) {
                            renderer.queue_surface_pick((*pixel)[0],(*pixel)[1],build_editor.surface_skip());surface_picking=true;
                        }
                    // Build > Show Lights and Show Probes, under the handles, the farthest first. A probe that is a light too shows as a probe.
                    std::vector<build::OverlayVertex> source_icons;window.source_icons.clear();
                    if(ui && (ui->show_lights() || ui->show_probes()) && !ui->photo_wanted() && world_scene.active() && !rlv_parts->vision.forbids_transparent()) {
                        struct Source {float distance;DirectX::XMFLOAT3 position;build::SourceIcon icon;SceneId id;};
                        std::vector<Source> sources;std::set<SceneId> probes;
                        const auto add=[&](const DirectX::XMFLOAT3& p,build::SourceIcon icon,SceneId id) {
                            const float distance=std::hypot(p.x-camera.position.x,p.y-camera.position.y,p.z-camera.position.z);
                            if(distance<=build::source_icon_range)sources.push_back({distance,p,icon,id});
                        };
                        if(ui->show_probes())for(const auto& probe:world_scene.probes()) {probes.insert(probe.id);add(probe.position,build::SourceIcon::probe,probe.id);}
                        if(ui->show_lights())for(const auto& light:world_scene.lights())if(!probes.contains(light.id))add(light.position,build::SourceIcon::light,light.id);
                        std::ranges::sort(sources,std::greater{},&Source::distance);
                        for(const auto& source:sources) {
                            build::draw_source_icon(source_icons,edit_frame.view,source.position,source.icon);
                            if(const auto at=build::screen_point(edit_frame.view,{source.position.x,-source.position.z,source.position.y}))
                                window.source_icons.push_back({(*at)[0],(*at)[1],build::source_icon_size*.5f*edit_frame.view.dpi,source.id});
                        }
                    }
                    // A HUD object's handles are drawn over the HUD, in its space.
                    if(build_editor.on_hud()){renderer.set_hud_overlay(std::move(overlay));overlay.clear();}
                    else renderer.set_hud_overlay({});
                    overlay.insert(overlay.begin(),source_icons.begin(),source_icons.end());
                    // The HUD's zoom eases toward the wheel's, half way every 30 ms; a selection off the HUD puts it back at once.
                    if(!build_editor.on_hud())window.hud_zoom_target=window.hud_zoom=1;
                    else window.hud_zoom+=(window.hud_zoom_target-window.hud_zoom)*float(1-std::exp2(-std::min(delta,.1)/.03));
                    renderer.set_hud_zoom(window.hud_zoom);
                    {
                        const bool live=ui && online && locomotion_online;
                        const auto drag=live ? ui->world_drag() : std::nullopt;
                        auto marker_at=drag ? std::optional(drag->at) : std::nullopt;
                        if(!drag || drag->rez){drop_outlined.reset();if(drag)ui->set_world_drag_accepted(std::nullopt);}
                        // The Create tool: the pointer over the world (not a window), while nothing else uses the mouse.
                        bool ghost=false;
                        if(!marker_at && live && ui->build_mode() && GetForegroundWindow()==window.handle && !window.left_dragging && !window.right_dragging &&
                           !build_editor.dragging() && !key_down(VK_MENU) && !ui->keyboard_captured())
                            if(const auto shape=ui->build_create_shape()) {
                                POINT cursor{};
                                if(GetCursorPos(&cursor) && ScreenToClient(window.handle,&cursor) && cursor.x>=0 && cursor.y>=0 &&
                                   cursor.x<int(window.width) && cursor.y<int(window.height) && ui->scene_at(cursor.x,cursor.y)) {
                                    marker_at=std::array{int(cursor.x),int(cursor.y)};ghost=true;
                                    const auto ghost_shape=ui->build_create_copy() ? std::string("copy") : *shape;
                                    if(rez_marker.shape!=ghost_shape) {
                                        rez_marker.shape=ghost_shape;
                                        rez_marker.prim=ghost_shape=="copy" ? session::ObjectCreate{.pcode=0} : build::new_prim(*shape).value_or(session::ObjectCreate{});
                                        rez_marker.triangles=build::ghost_triangles(rez_marker.prim);
                                    }
                                }
                            }
                        if(ghost!=rez_marker.ghost){rez_marker.ghost=ghost;rez_marker.point.reset();}
                        const auto since=Clock::now()-rez_marker.asked;
                        if(!marker_at)rez_marker.point.reset();
                        // A camera pick waits for the GPU: taken again when the pointer moves (at most ~30 a second) or now and then.
                        else if(!rez_pending && !window.free_pick_pending && !window.create_pick_pending &&
                                ((*marker_at!=rez_marker.pixel && since>std::chrono::milliseconds(33)) || since>std::chrono::milliseconds(250))) {
                            renderer.queue_camera_focus((*marker_at)[0],(*marker_at)[1]);
                            rez_marker.picking=true;rez_marker.pixel=*marker_at;rez_marker.asked=Clock::now();
                        }
                        if(rez_marker.point) {
                            // Eased with a time constant of about 15 ms (just enough to hide the picks landing every few frames); it appears where it first lands, and jumps across
                            // anything over 30 m (a pick past an edge onto distant ground) rather than gliding there.
                            const auto now=Clock::now();
                            const auto& to=*rez_marker.point;
                            if(rez_marker.shown) {
                                auto& at=*rez_marker.shown;
                                const float dx=to.x-at.x,dy=to.y-at.y,dz=to.z-at.z;
                                const float step=std::min(std::chrono::duration<float>(now-rez_marker.drawn).count(),.1f);
                                const float follow=dx*dx+dy*dy+dz*dz>30.f*30.f ? 1.f : 1.f-std::exp(-step*65.f);
                                at={at.x+dx*follow,at.y+dy*follow,at.z+dz*follow};
                            } else rez_marker.shown=to;
                            rez_marker.drawn=now;
                            build::draw_rez_marker(overlay,*rez_marker.shown,camera.position,rez_marker.allowed,
                                                   std::chrono::duration<float>(now.time_since_epoch()%std::chrono::seconds(60)).count());
                            if(rez_marker.ghost)build::draw_ghost(overlay,rez_marker.triangles,rez_marker.prim,*rez_marker.shown,rez_marker.allowed);
                        } else rez_marker.shown.reset();
                    }
                    // The Land tool: its brush, or the rectangle being dragged.
                    if(ui)ui->update_build_land();
                    {
                        build::LandTool::Frame land_frame;
                        if(ui && !ui->photo_wanted() && world_scene.active())land_frame.settings=ui->build_land();
                        if(land_frame.settings) {
                            land_frame.ground=world_worker.terrain(avatar_region);land_frame.offset=session::region_offset(avatar_region,scene_origin);
                            land_frame.view=edit_frame.view;
                        }
                        land_tool.update(land_frame,edit_frame.session,overlay);
                        if(const auto at=land_tool.take_stroke())ui->land_stroke(*at);
                        if(const auto area=land_tool.area();area && land_frame.ground)
                            draw_parcel_outline(overlay,{.bitmap=session::area_bitmap(*area)},*land_frame.ground,land_frame.offset);
                    }
                    if(online && locomotion_online && avatar_region && !land_tool.brushing()) {
                        const auto selection=online->selected_parcel();
                        const auto ground=selection ? world_worker.terrain(avatar_region) : nullptr;
                        const auto offset=session::region_offset(avatar_region,scene_origin);
                        if(!selection || !ground)parcel_lines={};
                        else if(parcel_lines.revision!=selection->revision || parcel_lines.ground!=ground || parcel_lines.offset!=offset) {
                            parcel_lines={selection->revision,ground,offset,{}};
                            draw_parcel_outline(parcel_lines.vertices,*selection,*ground,offset);
                        }
                        overlay.insert(overlay.end(),parcel_lines.vertices.begin(),parcel_lines.vertices.end());
                    } else if(!land_tool.brushing())parcel_lines={};
                    // Property lines and parcel walls (World menu) and ban lines (Settings > General), under everything
                    // else the overlay draws. Region axes (z up) from here; the renderer's are x, z, -y.
                    {
                        std::vector<build::OverlayVertex> land;
                        const bool lines=ui && (ui->property_lines() || land_tool.active()),owners=land_tool.active() && ui->build_land_owners(),walls=ui && ui->parcel_walls();
                        if(online && locomotion_online && avatar_region && (lines || walls)) {
                            const float cx=camera.position.x,cy=-camera.position.z,cz=camera.position.y;
                            // Walls reach 10 m over the eye or the camera, whichever is higher, in 2 m steps.
                            std::optional<float> top;
                            if(walls)top=std::ceil((std::max(cz,window.self_eyes ? window.self_eyes->y : cz)+10.f)*.5f)*2.f;
                            const auto water=world_scene.water_height();
                            std::set<std::uint64_t> shown;
                            for(const auto& overlay_grid:online->parcel_overlays()) {
                                const auto offset=session::region_offset(overlay_grid->region,scene_origin);
                                const float extent=overlay_grid->grids*4.f;
                                const float dx=std::max({offset[0]-cx,0.f,cx-offset[0]-extent}),dy=std::max({offset[1]-cy,0.f,cy-offset[1]-extent});
                                if(dx*dx+dy*dy>256.f*256.f)continue;
                                const auto ground=world_worker.terrain(overlay_grid->region);
                                if(!ground)continue;
                                const auto local_top=top ? std::optional(*top-offset[2]) : std::nullopt;
                                const auto local_water=water && cz>=*water ? std::optional(*water-offset[2]) : std::nullopt;
                                auto& cached=property_lines[overlay_grid->region];shown.insert(overlay_grid->region);
                                if(cached.revision!=overlay_grid->revision || cached.ground!=ground || cached.offset!=offset || cached.lines!=lines || cached.owners!=owners ||
                                   cached.top!=local_top || cached.water!=local_water) {
                                    cached={overlay_grid->revision,ground,offset,lines,owners,local_top,local_water,{}};
                                    if(owners)draw_land_owners(cached.vertices,*overlay_grid,*ground,offset);
                                    draw_property_lines(cached.vertices,*overlay_grid,*ground,offset,local_water,lines,local_top);
                                }
                                land.insert(land.end(),cached.vertices.begin(),cached.vertices.end());
                            }
                            std::erase_if(property_lines,[&](const auto& item){return !shown.contains(item.first);});
                        } else property_lines.clear();
                        if(const int mode=ui ? ui->ban_lines() : 0;mode && online && locomotion_online && avatar_region && window.self_eyes)
                            if(const auto ban=online->ban_lines(avatar_region)) {
                                // On collision: for 10 s after entering was refused; nearby: for 1 s after each the simulator sends.
                                const auto now=std::chrono::steady_clock::now();
                                if(mode==2 ? now-ban->seen<std::chrono::seconds(1) : now-ban->blocked<std::chrono::seconds(10))
                                    if(const auto ground=world_worker.terrain(avatar_region)) {
                                        const auto offset=session::region_offset(avatar_region,scene_origin);
                                        const auto& eyes=*window.self_eyes;
                                        draw_ban_lines(land,*ban,*ground,offset,{eyes.x-offset[0],-eyes.z-offset[1],eyes.y-offset[2]});
                                    }
                            }
                        if(!land.empty())overlay.insert(overlay.begin(),land.begin(),land.end());
                    }
                    renderer.set_overlay(std::move(overlay));
                    if(ui){ui->set_build_faces(picked_faces.size());ui->set_build_selection(build_editor.selection());}
                    // The General tab.
                    if(online)for(auto& item:online->poll_properties()) {
                        if(ui)ui->note_object_properties(item);
                        // Area Search's own replies are not the Build window's.
                        if(ui && ui->area_search_only(item.id,ui->build_mode() ? renderer.selected_object() : SelectionKey{}))continue;
                        if(object_properties.size()>=128 && !object_properties.contains(item.id))object_properties.clear();
                        object_properties[item.id]=std::move(item);
                    }
                    if(online)for(const auto& item:online->poll_physics()) {
                        land_impact.due=true;land_impact.ask_at=std::max(land_impact.ask_at,now+std::chrono::seconds(1)); // its physics shape counts
                        if(object_physics.size()>=512 && !object_physics.contains(item.local))object_physics.clear();
                        object_physics[item.local]=item.params;
                    }
                    if(!edit_frame.session){object_properties.clear();object_physics.clear();}
                    // Outline the attachment under the pointer in the worn attachments window, or the object under it in Area Search
                    // (not while building, which owns the outline).
                    {
                        const auto hovered=ui && !ui->build_mode() ? ui->hovered_attachment() : std::nullopt;
                        auto key=hovered ? world_scene.attachment_selection(hovered->first,hovered->second) : SelectionKey{};
                        if(!key.root && ui && !ui->build_mode())if(const auto area=ui->hovered_area_object())key=*area;
                        if(key.root){renderer.highlight_object(key);attachment_outlined=true;}
                        else if(attachment_outlined){renderer.clear_selection();attachment_outlined=false;}
                    }
                    // A right click on an Area Search row, or a click on an object's name in chat: the object menu for it, as a right
                    // click on the object opens it.
                    if(const auto menu=ui ? ui->take_object_menu_request() : std::nullopt) {
                        attachment_outlined=false;
                        renderer.highlight_part(menu->key,menu->key.root);
                        ui->forget_linked_part();
                        window.object_menu_press=POINT{menu->x,menu->y};window.object_menu_right_held=menu->held && key_down(VK_RBUTTON);window.object_menu_zoom=menu->key;
                    }
                    if(ui) {
                        std::optional<world::WorldScene::EditTarget> shown;
                        if(ui->build_mode() && edit_frame.session && edit_frame.selected.root)shown=edit_target_now(edit_frame.selected);
                        if(shown && !editable_target(*shown))shown.reset();
                        editing_worn=shown && shown->self_attachment && !shown->hud;
                        const bool refresh=general_refresh && Clock::now()>=*general_refresh;
                        if(refresh)general_refresh.reset();
                        if(general_reselect && Clock::now()>=*general_reselect) {
                            general_reselect.reset();
                            if(shown && online) {
                                session::ObjectEdit select;select.kind=session::ObjectEdit::Kind::select;select.object=shown->root;
                                online->edit_object(select);
                            }
                        }
                        const auto general=shown ? build::describe_general(general_input(*shown)) : build::GeneralModel{};
                        ui->set_build_general(general,refresh);
                        ui->set_build_object_model(shown ? build::describe_object(object_state(*shown,general.self_owned)) : build::ObjectModel{},refresh);
                        build_contents.update(edit_frame.session,shown ? std::optional(build::ContentsController::Target{shown->root,shown->flags,shown->attachment}) : std::nullopt,self_id,*ui);
                    }
                }
                app_metrics.app_build_ms=elapsed_ms(build_start);
                // The renderer's copy of the scene (with the avatar thread it needs its own: the scene changes under
                // it) is taken on a worker while this thread tells the interface about the frame, updates it and
                // places the particles. Nothing from here to the wait below changes the scene: the edit shown on a
                // selection was applied above, and what follows only reads it.
                InstanceView render_instances=InstanceView(instances);double gather_ms=0;
                const bool gather_beside=world_scene.active() && overlap_avatars;
                // Declared after what the worker writes, so an error on this thread waits for it before they go.
                struct GatherJoin {FrameWorker& worker;bool armed=false;~GatherJoin() {if(armed)try {worker.wait();} catch(...) {}}} gather_join{gather_thread};
                if(gather_beside) {
                    const auto refs=world_scene.instance_refs();
                    gather_thread.start([&,refs] {
                        const auto begin=stamp();
                        render_instances=scene_snapshot.update(refs,snapshot_ranges);
                        gather_ms=elapsed_ms(begin);
                    });
                    gather_join.armed=true;
                } else if(world_scene.active())render_instances=InstanceView(world_scene.instance_refs());
                tell_interface();
                // Script particles: their sources stand where their prims are drawn now; the frame's quads go to the renderer.
                // With the render thread the simulation runs beside the draw (simulate_particles, below), so the quads
                // drawn now were built during the last frame, from the sources and the view as they stood then.
                const auto particles_start=stamp();
                const bool particles_live=world_scene.active() && window.height;
                decltype(world_worker.particle_sources()) particle_sources{};float particle_pixels_per_metre=0;
                if(particles_live) {
                    particle_sources=world_worker.particle_sources();
                    world_scene.place_particle_sources(*particle_sources,&avatar_frame,particle_placements,&particle_counts);
                    const auto projection=camera_projection(camera,window.width,window.height);
                    particle_pixels_per_metre=.5f*float(window.height)*DirectX::XMVectorGetY(projection.r[1]);
                    if(!render_overlap) {
                        particle_simulation.update(world_frozen ? 0.f : float(delta),*particle_sources,particle_placements,camera.position,particle_pixels_per_metre);
                        particle_simulation.textures(particle_images);
                    }
                    particle_textures.update(particle_images,renderer,assets);
                    if(render_overlap) {
                        // Which images can be drawn is asked of the renderer here, not beside its draw.
                        particle_ready.clear();particle_ready.emplace(session::Uuid{},particle_textures.handle(session::Uuid{}));
                        for(const auto& id:particle_images)particle_ready.emplace(id,particle_textures.handle(id));
                    } else particle_simulation.build(camera.position,[&](const session::Uuid& id){return particle_textures.handle(id);},particle_frame);
                } else {particle_simulation.clear();particle_frame.clear();}
                if(ui) {
                    // The readout in the asset streaming window: the sources as placed now, the simulation and the
                    // quads as they last ran.
                    ParticleReadout readout;readout.live=particles_live;
                    if(particles_live) {
                        const auto stats=particle_simulation.stats();const auto& c=particle_counts;
                        readout.sources=particle_sources->items.size();readout.unreadable=particle_sources->unreadable;
                        readout.worn=c.worn;readout.ribbons=c.ribbons;readout.placed=c.placed;readout.undrawn=c.undrawn;
                        readout.lost_worn=c.lost_worn;readout.lost_world=c.lost_world;readout.hud=c.hud;
                        readout.emitting=stats.emitting;readout.particles=stats.particles;readout.burst_rate=stats.burst_rate;
                        readout.drawn=particle_frame.vertices.size()/6;readout.waiting=particle_frame.waiting;
                    }
                    ui->set_particle_readout(readout);
                    ui->set_held_avatars(avatars.held());
                }
                renderer.set_particles(particle_frame);
                app_metrics.particles_ms=elapsed_ms(particles_start);
                const auto instance_gather_start=stamp();
                if(gather_beside) {gather_join.armed=false;gather_thread.wait();}
                app_metrics.instance_gather_ms=gather_ms;app_metrics.instance_gather_wait_ms=elapsed_ms(instance_gather_start);
                bool mesh_capture = false, settled = false, capture_forced = false;
                world::WorldStats mesh_counts;
                world::WorldScene::TextureCounts texture_counts;
                world::WorldScene::MaterialCounts material_counts;
                world::WorldScene::SculptCounts sculpt_counts;
                world::WorldScene::LegacyCounts legacy_counts;
                texture::Stats texture_stats;
                material::Stats material_stats;
                legacy::Stats legacy_stats;
                std::size_t rendered_meshes = 0;
                if (mesh_log.is_open()) {
                    mesh_counts = world_worker.stats();
                    texture_counts=world_scene.texture_counts(renderer);
                    material_counts=world_scene.material_counts();
                    sculpt_counts=world_scene.sculpt_counts(renderer);
                    legacy_counts=world_scene.legacy_counts();
                    texture_stats=assets.texture_stats();
                    material_stats=assets.material_stats();
                    legacy_stats=assets.legacy_stats();
                    rendered_meshes = world_scene.ready_mesh_instances(renderer);
                    const auto light_state=world_scene.light_counts(); const auto& light_render=renderer.lighting_counts();
                    const auto snapshot = std::tuple{mesh_counts.meshes,rendered_meshes,mesh_counts.mesh_pending,mesh_counts.mesh_failed,
                        mesh_counts.assets.queued,mesh_counts.assets.received_bytes,
                        world_scene.resource_count(),renderer.uploaded_bytes(),texture_counts.total,texture_counts.ready,texture_counts.failed,
                        texture_stats.received_bytes,renderer.texture_uploaded_bytes(),material_counts.ready,material_counts.failed,material_stats.received_bytes,
                        legacy_counts.ready,legacy_counts.failed,legacy_stats.received_bytes,sculpt_counts.ready,sculpt_counts.failed};
                    if (snapshot != mesh_previous) { mesh_previous = snapshot; mesh_changed = now; }
                    settled = mesh_online && world_scene.active() && mesh_counts.mesh_pending == 0 &&
                        mesh_counts.input_queued == 0 && mesh_counts.output_queued == 0 && !mesh_counts.avatar_content.needs_poll && !mesh_counts.avatar_content.limit &&
                        !world_scene.needs_frame() && renderer.pending_upload_bytes() == 0 &&
                        rendered_meshes == mesh_counts.mesh_ready && texture_counts.pending==0 && !texture_counts.limit &&
                        material_counts.pending==0 && !material_counts.limit && legacy_counts.pending==0 && !legacy_counts.limit && sculpt_counts.pending==0 &&
                        !light_state.deferred && !light_state.overflow && light_render.inputs==light_state.total &&
                        !light_render.invalid && !light_render.missing_maps && !light_render.dropped &&
                        renderer.queued_texture_bytes()==0 && !renderer.dropped_draws() &&
                        now-mesh_changed >= std::chrono::seconds(3);
                    capture_forced=mesh_online && !mesh_image_saved && !settled && now-mesh_started>=std::chrono::seconds(300);
                    const bool capture_due=mesh_online && !mesh_image_saved && now-mesh_started>=std::chrono::seconds(30) && (settled || capture_forced);
                    if (capture_due && bundle && !mesh_capture_requested) mesh_capture_requested=world_worker.finish_capture();
                    mesh_capture = evidence_images && mesh_online && !mesh_image_saved && (bundle ? mesh_capture_requested && mesh_counts.capture_done : capture_due);
                }
                // The last frame of a visit, kept for the account's card on the login screen (Ui::parting_frame).
                const bool parting = ui && ui->parting_wanted() && !agent_picture;
                // Photo mode's shutter: this frame, without the interface, is the picture (Ui::photo_frame).
                const bool photo_shot = ui && ui->photo_wanted() && !agent_picture && !parting && !mesh_capture;
                const bool take_capture = (!capture.empty() && frame_limit && frame+1 == frame_limit) || mesh_capture || agent_picture || parting || photo_shot;
                const auto lighting_start=stamp();
                const auto scene_lights=world_scene.active() ? world_scene.lights() : std::vector<SceneLight>{};
                const auto scene_probes=world_scene.active() ? world_scene.probes() : std::vector<SceneProbe>{};
                // What stands in the water's surface, for the wakes it raises (shaders/water_wake.hlsl).
                world_scene.water_wakes(camera.position,water_wakes);
                const auto water_level=world_scene.water_height() ? world_scene.water_height() : water_height_override;
                if(wake_test && water_level) {
                    // --wake-test: a boat's outline circling a spot ahead of the first view at 5 m/s, and an avatar's
                    // wading to and fro beside it at a walk, for looking at wakes with nobody there.
                    if(!wake_test_centre)wake_test_centre=std::array{camera.position.x+std::sin(camera.yaw)*14,camera.position.z+std::cos(camera.yaw)*14};
                    const float t=animation_clock(),cx=(*wake_test_centre)[0],cz=(*wake_test_centre)[1],walk=3*std::sin(t*1.07f);
                    const std::array<WaterOutline,2> now{WaterOutline{cx+5*std::cos(t),cz+5*std::sin(t),-std::sin(t),std::cos(t),2.2f,.8f},
                                                         WaterOutline{cx-10+walk,cz+1,1,0,.28f,.28f}};
                    for(std::size_t i=0;i<now.size();++i) {
                        if(wake_test_before[i].length>0 && now[i]!=wake_test_before[i])water_wakes.push_back({now[i],wake_test_before[i],.5f});
                        wake_test_before[i]=now[i];
                    }
                }
                const FrameLighting scene_lighting{frame_environment(graphics.time_of_day),scene_lights,scene_probes,world_scene.epoch(),world_scene.active(),world_scene.static_scene_revision(),graphics.automatic_exposure,graphics.reflection_probes,water_level,graphics.water,graphics.temporal_aa || graphics.resolution_scaling || graphics.dlss,graphics.taa_sharpen,graphics.bloom,graphics.ambient_occlusion,graphics.shadows.contact,
                    graphics.skin,graphics.volumetric_fog,sky_handles(sky_textures.update(sky_images,renderer,assets)),
                    probe_refresh_hold,frame_clouds(elapsed),
                    graphics.resolution_scaling && !(graphics.variable_rate_shading && !graphics.dlss) && !(ui && ui->photo_full_resolution()) ? graphics.resolution_scale : 1.f,graphics.screen_gi,graphics.screen_reflections,graphics.rez,water_wakes,graphics.depth_of_field,region_water,graphics.hair,graphics.motion_blur,rlv_parts->vision.frame(camera.position,renderer,assets),graphics.sun_flare};
                app_metrics.app_lighting_ms=elapsed_ms(lighting_start);
                if (profile) {
                    const auto collect_start=stamp();
                    app_metrics.texture_visibility_ms=world_scene.texture_visibility_ms();app_metrics.world_apply_ms=world_scene.apply_ms();
                    app_metrics.texture_visibility_objects=world_scene.texture_visibility_objects();
                    app_metrics.texture_visibility_textures=world_scene.texture_visibility_textures();
                    app_metrics.texture_visibility_lights=world_scene.texture_visibility_lights();
                    const auto& a=avatars.stats();
                    const auto counted=counted_ahead ? std::move(*counted_ahead) : count_for_capture();counted_ahead.reset();
                    const auto& [pipeline,w,textures,materials,legacy,sculpts,http,codec]=counted;
                    app_metrics.avatars=a.avatars;app_metrics.avatar_jobs=a.work.jobs;app_metrics.avatar_workers=a.work.workers;
                    app_metrics.avatar_poses_reused=a.poses_reused;
                    app_metrics.avatar_async_jobs=a.async_jobs;app_metrics.avatar_async_pending=a.async_pending;
                    app_metrics.avatar_async_published=a.async_published;app_metrics.avatar_async_discarded=a.async_discarded;
                    app_metrics.avatar_async_worker_ms=a.async_worker_ms;
                    app_metrics.avatar_worker_ms=a.work.worker_ms;app_metrics.avatar_join_ms=a.work.wait_ms;
                    app_metrics.avatar_gather_ms=a.gather_ms;app_metrics.avatar_publication_ms=a.publication_ms;
                    app_metrics.avatar_pose_palette_ms=a.pose.palette_ms;app_metrics.avatar_pose_bounds_ms=a.pose.bounds_ms;
                    app_metrics.avatar_render_records_ms=a.render_records_ms;app_metrics.avatar_preparation_ms=a.preparation_ms;
                    app_metrics.asset_http=http;
                    app_metrics.codec_wait_total_us=codec.wait_us;app_metrics.codec_work_total_us=codec.work_us;app_metrics.codec_completed=codec.completed;
                    app_metrics.fetch_completed=pipeline.fetch_completed;app_metrics.decode_completed=pipeline.decode_completed;
                    app_metrics.fetch_workers=pipeline.fetch_workers;app_metrics.decode_workers=pipeline.decode_workers;
                    app_metrics.asset_reservation_limit_bytes=pipeline.reservation_limit;
                    app_metrics.fetch_queued=pipeline.fetch_queued;app_metrics.decode_queued=pipeline.decode_queued;
                    app_metrics.fetching=pipeline.fetching;app_metrics.decoding=pipeline.decoding;app_metrics.asset_reserved_bytes=pipeline.reserved_bytes;
                    app_metrics.fetch_total_us=pipeline.fetch_us;app_metrics.decode_total_us=pipeline.decode_us;
                    app_metrics.fetch_queue_total_us=pipeline.fetch_queue_us;app_metrics.decode_queue_total_us=pipeline.decode_queue_us;
                    app_metrics.self_x=self_motion.self_x;app_metrics.self_y=self_motion.self_y;app_metrics.self_z=self_motion.self_z;
                    app_metrics.self_yaw=self_motion.self_yaw;app_metrics.self_heading=self_motion.self_heading;app_metrics.self_speed=self_motion.self_speed;
                    app_metrics.self_sample_time=self_motion.self_sample_time;app_metrics.self_root_target=self_motion.self_root_target;
                    app_metrics.self_sample_z=self_motion.self_sample_z;app_metrics.self_velocity_z=self_motion.self_velocity_z;
                    app_metrics.self_acceleration_z=self_motion.self_acceleration_z;app_metrics.self_ground=self_motion.self_ground;app_metrics.self_seated=self_motion.self_seated;
                    app_metrics.self_sample_x=self_motion.self_sample_x;app_metrics.self_sample_y=self_motion.self_sample_y;
                    app_metrics.self_velocity_x=self_motion.self_velocity_x;app_metrics.self_velocity_y=self_motion.self_velocity_y;
                    app_metrics.self_acceleration_x=self_motion.self_acceleration_x;app_metrics.self_acceleration_y=self_motion.self_acceleration_y;
                    app_metrics.self_controls=self_motion.self_controls;app_metrics.self_animation_states=self_motion.self_animation_states;
                    app_metrics.self_animation_count=self_motion.self_animation_count;app_metrics.self_animation_sequence=self_motion.self_animation_sequence;
                    app_metrics.self_finished=self_motion.self_finished;app_metrics.self_in_air=self_motion.self_in_air;app_metrics.self_grounded=self_motion.self_grounded;
                    app_metrics.self_observed=self_motion.self_observed;app_metrics.self_travel_x=self_motion.self_travel_x;app_metrics.self_travel_y=self_motion.self_travel_y;
                    app_metrics.world_input_queued=w.input_queued;app_metrics.world_output_queued=w.output_queued;app_metrics.world_epoch=world_scene.epoch();
                    app_metrics.world_iteration_ms=w.iteration_ms;app_metrics.world_dirty=w.dirty;
                    app_metrics.pending_resources=w.mesh_pending+textures.pending+materials.pending+legacy.pending+sculpts.pending+a.pending;
                    app_metrics.failed_resources=w.mesh_failed+textures.failed+materials.failed+legacy.failed+sculpts.failed+a.failed;
                    app_metrics.capture_collect_ms=elapsed_ms(collect_start);
                } else counted_ahead.reset();
                renderer.set_app_metrics(app_metrics);
                if(overlap_avatars && world_scene.active()) {
                    // Every reader of this frame's avatar results and of the scene has run, and
                    // the renderer draws from the snapshot. From here until the wait below the
                    // main thread must not touch the coordinator, the scene or deferred_begin.
                    const double frame_time=std::clamp(delta,0.,.1);avatar_lead=avatar_lead>0 ? avatar_lead+(frame_time-avatar_lead)*.1 : frame_time;
                    begin_avatars(assets,avatar_lead,true);
                    avatar_thread.start([&] {
                        const auto milliseconds=[](Clock::time_point a,Clock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();};
                        const auto started=Clock::now();
                        deferred_begin();deferred_begin=nullptr;
                        const auto begun=Clock::now();
                        overlapped_next=&avatars.finish(observe_avatars,true);
                        const auto finished=Clock::now();
                        overlapped_complete=world_scene.publish_avatar_poses(*overlapped_next);
                        overlapped_ms={milliseconds(started,begun),milliseconds(begun,finished),milliseconds(finished,Clock::now())};
                    });
                    avatar_thread_running=true;
                }
                renderer.set_huds_hidden(ui && ui->huds_hidden());
                renderer.set_cutout(ui && ui->photo_cutout());
                if(ui && ui->photo_mode()) {
                    // Photo mode's lens: how far along the view its focus lies. By itself it is on what the camera
                    // looks at (its own focus, else the avatar's eyes); a click in the picture puts it on a point of
                    // the world, which it stays on; the focus control sets a distance.
                    const auto basis=camera_basis(camera);
                    const auto along=[&](const DirectX::XMFLOAT3& p) {
                        return (p.x-camera.position.x)*basis.forward.x+(p.y-camera.position.y)*basis.forward.y+(p.z-camera.position.z)*basis.forward.z;
                    };
                    const auto mode=ui->photo_focus();
                    if(mode!=Ui::PhotoFocus::point)window.photo_focus_point.reset();
                    if(window.photo_focus_point && window.photo_focus_anchor.id)
                        if(const auto origin=world_scene.camera_anchor(window.photo_focus_anchor)) {
                            auto& p=*window.photo_focus_point;const auto was=window.photo_focus_origin;
                            p={p.x+origin->x-was.x,p.y+origin->y-was.y,p.z+origin->z-was.z};window.photo_focus_origin=*origin;
                        }
                    float target=5.f;
                    if(mode==Ui::PhotoFocus::manual)target=ui->photo_focus_distance();
                    else if(window.photo_focus_point)target=along(*window.photo_focus_point);
                    else if(const auto& looked=window.free_camera.target();looked && along(*looked)>.3f)target=along(*looked);
                    else if(window.self_eyes && along(*window.self_eyes)>.3f)target=along(*window.self_eyes);
                    target=std::clamp(target,.2f,250.f);
                    // The focus is pulled across, not jumped: evenly by how near things are, in about a fifth of a second.
                    photo_focus=photo_focus>0 ? 1.f/std::lerp(1.f/target,1.f/photo_focus,std::exp(-float(std::clamp(delta,0.,.1))/.06f)) : target;
                    ui->show_photo_focus(target);
                    renderer.set_depth_of_field(ui->photo_aperture(),photo_focus);
                    renderer.set_photo_grade(ui->photo_grade());
                } else {
                    photo_focus=0;window.photo_focus_point.reset();
                    renderer.set_depth_of_field(0,0);
                    renderer.set_photo_grade(post_grade({},bounded_post_settings(graphics.post)));
                }
                const bool see_through=!rlv_parts->vision.forbids_transparent();
                if(!see_through && ui)ui->hide_transparent();
                renderer.set_show_transparent(see_through && (show_transparent || (ui && ui->show_transparent())));
                if(ui)ui->set_preparing(renderer.pipeline_progress());
                std::vector<std::uint8_t> pixels;
                const auto draw_frame=[&] {
                    pixels=renderer.draw(render_instances,
                                         camera,elapsed,delta*1000.,take_capture,vsync,ui.get(),mesh_capture || (agent_picture && !*agent_picture) || parting || photo_shot,
                                         world_scene.active() ? &scene_lighting : nullptr,now);
                    // Where a slow start went: the window, the renderer, everything up to the loop, and the first frame.
                    if(!frame && !frame_limit) {
                        const auto progress=renderer.pipeline_progress();
                        std::cout << std::format("Startup: first frame {:.2f} s after launch (window {:.2f}, renderer {:.2f}, interface {:.2f}, loop {:.2f})",since_launch(),window_shown,renderer_made,interface_made,loop_started)
                                  << (progress ? std::format(", pipelines {} of {} built",progress->first,progress->second) : std::string()) << std::endl;
                    }
                };
                // The simulation step for the particles the next frame draws (see where they are placed, above).
                const auto simulate_particles=[&] {
                    if(!render_overlap || !particles_live)return;
                    particle_simulation.update(world_frozen ? 0.f : float(delta),*particle_sources,particle_placements,camera.position,particle_pixels_per_metre);
                    particle_simulation.textures(particle_images);
                    particle_simulation.build(camera.position,[&](const session::Uuid& id) {
                        const auto found=particle_ready.find(id);return found==particle_ready.end() ? no_texture : found->second;
                    },particle_frame);
                };
                loop_overlap={};
                if(render_overlap && !take_capture) {
                    // The frame is drawn on the render thread. Until it has been waited for, this thread
                    // touches nothing the draw reads or the avatar thread writes: not the renderer, the
                    // interface, the scene or the coordinator. It does what needs none of them: the
                    // particles' simulation, and taking the window's messages out of the queue as they
                    // come. They are handed to the window when the next frame begins (pump_messages).
                    const auto overlap_start=stamp();
                    pump_frame_done=render_thread.done();pump_avatar_done=avatar_thread_running ? avatar_thread.done() : nullptr;
                    pump_syncs=0;pump_overlap_peek_ms=0;const auto taken_before=pump_taken.size();
                    const auto draw_started=Clock::now();bool took=false;
                    // Held from before the draw starts until the interface's layout is up to date, so the
                    // draw cannot reach the interface first (Ui::update_layout).
                    std::unique_lock<std::mutex> ui_lock;
                    if(ui)ui_lock=std::unique_lock(ui->frame_mutex());
                    render_thread.start(draw_frame);pump_overlapped=true;
                    try {
                        if(ui) {pump_layout=true;ui->update_layout(diagnostics,profile);pump_layout=false;ui_lock.unlock();}
                        loop_overlap.layout=elapsed_ms(overlap_start);const auto particles_beside=stamp();
                        simulate_particles();
                        loop_overlap.particles=elapsed_ms(particles_beside);
                        // The next frame's world update and avatar content. The avatar thread has to be done
                        // first: it writes the scene too. The renderer takes new meshes and textures beside a
                        // draw and answers whether they are ready; it refuses removals until the draw is over
                        // (Renderer::resources_), and the frame after this one hands those back.
                        if(avatar_thread_running && world_scene.active() && scene_ahead_option.value_or(true)) {
                            const auto scene_start=stamp();
                            avatar_thread.wait();avatar_thread_running=false;overlapped_frame=overlapped_next;
                            loop_overlap.avatar_wait=elapsed_ms(scene_start);
                            ahead_was_live=world_scene.active();
                            const auto world_start=stamp();
                            sync_bake_previews();sync_local_textures();world_scene.update(world_worker,renderer,window.camera,assets);
                            loop_overlap.world=elapsed_ms(world_start);const auto publish_start=stamp();
                            if(!overlapped_complete)world_scene.publish_avatars(*overlapped_frame,renderer,assets);
                            loop_overlap.publish=elapsed_ms(publish_start);
                            scene_ahead=true;
                            loop_overlap.scene=elapsed_ms(scene_start);
                            if(profile) {const auto collect_start=stamp();counted_ahead=count_for_capture();loop_overlap.collect=elapsed_ms(collect_start);}
                        }
                        // One pass over the queue, as late as leaves it time to finish before the draw does, so
                        // that what it takes is as fresh as when one thread took it at the frame's start. Taking
                        // messages as they came (the first version) had the system make five mouse moves a frame
                        // where it had made one, and the draw's end went unnoticed while it made one. If the draw
                        // ends first, nothing was taken and the next frame pumps as it would without this thread.
                        const double until_take=draw_expected_ms-take_margin_ms-std::chrono::duration<double,std::milli>(Clock::now()-draw_started).count();
                        if(late_timer.handle && until_take>0) {
                            LARGE_INTEGER due;due.QuadPart=-LONGLONG(until_take*10000.);
                            SetWaitableTimer(late_timer.handle,&due,0,nullptr,nullptr,FALSE);
                            const HANDLE either[2]{pump_frame_done,late_timer.handle};
                            if(WaitForMultipleObjects(2,either,FALSE,1000)!=WAIT_OBJECT_0) {take_messages(window.handle);took=true;}
                        } else {take_messages(window.handle);took=true;}
                    } catch(...) {pump_layout=false;if(ui_lock.owns_lock())ui_lock.unlock();wait_for_frame(pump_frame_done);pump_overlapped=false;throw;}
                    wait_for_frame(pump_frame_done);pump_overlapped=false;pump_took=took;
                    {
                        const double took_ms=std::chrono::duration<double,std::milli>(Clock::now()-draw_started).count();
                        draw_expected_ms=draw_expected_ms>0 ? .8*draw_expected_ms+.2*took_ms : took_ms;
                    }
                    render_thread.wait();
                    loop_overlap.total=elapsed_ms(overlap_start);loop_overlap.peek=pump_overlap_peek_ms;
                    loop_overlap.syncs=pump_syncs;loop_overlap.messages=unsigned(pump_taken.size()-taken_before);
                } else {
                    if(render_overlap && ui)ui->update_layout(diagnostics,profile);
                    draw_frame();simulate_particles();
                }
                const auto draw_returned=stamp();
                if(avatar_thread_running) {avatar_thread.wait();avatar_thread_running=false;overlapped_frame=overlapped_next;}
                loop_avatar_wait_ms=elapsed_ms(draw_returned);const auto tail_start=stamp();
                finish_camera_pick(window,camera);
                if(window.photo_focus_pending && !renderer.camera_focus_pending()) {
                    // Photo mode's click to focus: the surface under the click, or none where it met the sky.
                    window.photo_focus_pending=false;
                    const auto hit=renderer.take_camera_focus();
                    if(ui && ui->photo_mode()) {
                        if(hit) {window.photo_focus_point=hit->point;window.photo_focus_anchor=hit->anchor;window.photo_focus_origin=hit->origin;}
                        ui->photo_focus_picked(window.photo_focus_click.x,window.photo_focus_click.y,hit.has_value());
                    }
                }
                if(window.create_pick_pending && !renderer.camera_focus_pending()) {
                    window.create_pick_pending=false;
                    if(const auto hit=renderer.take_camera_focus())create_at(*hit,camera);
                }
                if(surface_picking && !renderer.camera_focus_pending()) {
                    surface_picking=false;
                    if(const auto hit=renderer.take_camera_focus();hit && hit->normal) {
                        const auto& p=hit->point;const auto& n=*hit->normal;
                        build_editor.surface_hit({p.x,-p.z,p.y},{n.x,-n.z,n.y}); // renderer axes (Y up) to Second Life's
                    }
                }
                if(!renderer.camera_focus_pending() && std::exchange(rez_marker.picking,false) && !rez_pending && !window.free_pick_pending && !window.create_pick_pending) {
                    if(const auto hit=renderer.take_camera_focus()) {
                        std::optional<session::CommerceObject> target;
                        // Items for an object's contents: it is outlined while it would take them all.
                        if(const auto drag=ui ? ui->world_drag() : std::nullopt;drag && !drag->rez) {
                            const auto drops=contents_drops(*hit,drag->entries,(GetKeyState(VK_CONTROL)&0x8000)!=0);
                            drop_outlined.reset();rez_marker.point.reset();
                            if(!drops.empty())drop_outlined=Renderer::Selected{drops.back().key,drops.back().part};
                            ui->set_world_drag_accepted(!drops.empty());
                        } else {
                        rez_marker.point=hit->point;rez_marker.allowed=rez_target(*hit,target);
                        // The Create tool also needs the point within its reach of the camera (see create_at).
                        if(rez_marker.ghost) {
                            const float dx=hit->point.x-camera.position.x,dy=hit->point.y-camera.position.y,dz=hit->point.z-camera.position.z;
                            rez_marker.allowed=rez_marker.allowed && dx*dx+dy*dy+dz*dz<=127.f*127.f;
                        }
                        }
                    } else {rez_marker.point.reset();drop_outlined.reset();}
                }
                if(rez_pending && !window.free_pick_pending && !window.create_pick_pending && !renderer.camera_focus_pending()) {
                    if(const auto hit=renderer.take_camera_focus())rez_at(*hit,camera,*rez_pending);
                    rez_pending.reset();
                }
                // What was just made comes back selected, ready for the Edit tool's handles. Copies from Duplicate come back
                // selected together: the first takes the handles, the rest join it as Shift+click would add them.
                for(const auto& key:world_scene.take_created()) {
                    if(!ui || !ui->build_mode())continue;
                    if(duplicate_awaited && duplicate_sent && now-*duplicate_sent<std::chrono::seconds(15) && (!create_sent || *create_sent<*duplicate_sent)) {
                        if(std::exchange(duplicate_first,false))more_selected.clear();
                        else if(renderer.selected_object().root && more_selected.size()<255)more_selected.push_back({renderer.selected_object(),0});
                        renderer.highlight_object(key);--duplicate_awaited;
                    } else if(create_sent && now-*create_sent<std::chrono::seconds(15)) {renderer.highlight_object(key);create_sent.reset();}
                }
                sync_build_mode(window);
                finish_object_pick(window);
                if(window.pipette_pending) {
                    // The eyedropper's pick: the face's texture goes to the picker, which applies its rule. A click on
                    // nothing pickable gives no result, so it ends after a moment instead.
                    if(const auto pick=renderer.take_world_touch()) {
                        window.pipette_pending.reset();
                        if(ui)ui->finish_texture_pipette(world_scene.face_texture(pick->id,pick->identity,pick->surface.face));
                    } else if(Clock::now()-*window.pipette_pending>std::chrono::milliseconds(750)) {
                        window.pipette_pending.reset();
                        if(ui)ui->finish_texture_pipette(std::nullopt);
                    }
                }
                else if(window.face_pick_pending) {
                    // The face picked selects its object (and its prim, for Edit linked parts); a click on nothing pickable
                    // gives no result, so after a moment it clears the faces (unless Shift was held).
                    if(const auto pick=renderer.take_world_touch()) {
                        window.face_pick_pending.reset();
                        const auto key=world_scene.selection_of(pick->id);
                        if(key && pick->surface.face>=0)choose_face(*key,pick->id,std::uint32_t(pick->surface.face),window.face_pick_add);
                    } else if(Clock::now()-*window.face_pick_pending>std::chrono::milliseconds(750)) {
                        window.face_pick_pending.reset();
                        if(!window.face_pick_add){picked_faces.clear();picked_key={};renderer.clear_selection();}
                    }
                }
                else if(window.attachment_probe) {
                    // A right press's pick: on the agent's own attachment, with the button still down and the camera not yet
                    // turning, its menu opens there. Anything else is left to the release, as before; nothing is touched.
                    if(const auto pick=renderer.take_world_touch()) {
                        window.attachment_probe.reset();
                        const auto item=window.attachment_detach_item ? window.attachment_detach_item(pick->id) : std::nullopt;
                        if(item && window.right_pending && ui) {
                            window.right_pending=false;
                            window.ui_releasing_mouse=true;if(GetCapture()==window.handle)ReleaseCapture();window.ui_releasing_mouse=false;
                            if(const auto key=world_scene.selection_of(pick->id))renderer.highlight_part(*key,pick->id);
                            ui->show_object_menu(window.right_x,window.right_y,[&window,id=pick->id,expected=item->id,owner=item->owner] {
                                auto live=window.attachment_detach_item ? window.attachment_detach_item(id) : std::nullopt;
                                if(live && (live->id!=expected || live->owner!=owner))live.reset();
                                return live;
                            },true);
                            if(window.limit_object_menu)window.limit_object_menu(pick->id);
                            ui->update_object_menu(true);
                        }
                    } else if(Clock::now()-*window.attachment_probe>std::chrono::milliseconds(750)) window.attachment_probe.reset();
                }
                else if(const auto pick=renderer.take_world_touch();pick && online && window.world_touch_epoch && !window.hud.active() &&
                   (!ui || !ui->object_commerce_open())) {
                    const auto commerce=world_scene.object_commerce(pick->id,pick->identity);
                    const bool buy=commerce && commerce->target.click_action==session::click_buy;
                    const bool pay=commerce && commerce->target.click_action==session::click_pay && commerce->target.takes_money;
                    if(ui && (buy || pay)) {
                        if(!window.rlv_world || (window.rlv_world->may_buy() && window.rlv_world->may_reach(commerce->target.part.id,pick->surface.position)))ui->open_object_commerce(buy ? session::CommerceKind::buy : session::CommerceKind::pay,
                            commerce->target,[&,part=pick->id,pinned=*commerce] {return commerce_live(part,pinned);});
                        if(ui->object_commerce_open()) {
                            renderer.highlight_object(commerce->selection);
                            window.commerce_highlight=true;
                        }
                    } else if(auto touch=buy || pay ? std::optional<session::Touch>{} : world_scene.world_touch(pick->id,pick->identity,pick->surface)) {
                        // Still pressed: the touch begins now and the release ends it. Released already: a whole click.
                        const bool held=window.world_press && !window.world_press->released;
                        if(held) {
                            if(world_touch_held) {auto end=world_touch_held->touch;end.phase=session::Touch::Phase::end;online->touch(end);world_touch_held.reset();}
                            touch->phase=session::Touch::Phase::begin;
                            if(online->touch(*touch))world_touch_held=HeldWorldTouch{window.world_press->serial,*touch,Clock::now()};
                        } else online->click_touch(*touch);
                    }
                    if(window.world_press && window.world_press->released)window.world_press.reset();
                }
                if(world_touch_held) {
                    // Ended by the release, a new press, losing focus or the session. The circuit lets a touch go 750 ms
                    // after its last word, so a held one is renewed every 100 ms.
                    const bool down=GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON)<0 || window.test_camera_capture;
                    const auto& press=window.world_press;
                    const auto& holding=world_touch_held->touch;
                    if(!online || !press || press->serial!=world_touch_held->serial || press->released || !down ||
                       (window.rlv_world && !window.rlv_world->may_touch(holding.object,holding.surface.position))) {
                        auto end=world_touch_held->touch;end.phase=session::Touch::Phase::end;
                        if(online)online->touch(end);
                        world_touch_held.reset();
                        if(press && press->released)window.world_press.reset();
                    } else if(const auto since=Clock::now()-world_touch_held->sent;since>=std::chrono::milliseconds(100)) {
                        auto update=world_touch_held->touch;update.phase=session::Touch::Phase::update;
                        update.elapsed_ms=std::uint32_t(std::clamp<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(since).count(),1,10000));
                        if(online->touch(update))world_touch_held->sent=Clock::now();
                    }
                }
                // A press whose pick found nothing to touch.
                if(window.world_press && window.world_press->released && !world_touch_held && Clock::now()-window.world_press->pressed>std::chrono::seconds(1))
                    window.world_press.reset();
                frame_interval_valid = !take_capture;
                if (take_capture && !capture.empty()) save_bmp(capture,renderer.width(),renderer.height(),pixels);
                if (parting) ui->parting_frame(pixels,renderer.width(),renderer.height());
                if (photo_shot) ui->photo_frame(pixels,renderer.width(),renderer.height());
                if (ui && ui->take_close()) { save_window_state(window); PostQuitMessage(0); }
                if (agent_picture) {
                    // The bridge turns it into a PNG and scales it for the agent (tools/prism_mcp.py).
                    AgentPicture done;
                    try {
                        const auto folder=prism::performance_directory().parent_path()/"agent"/"pictures";
                        std::filesystem::create_directories(folder);
                        const auto stamp=std::format("{:%Y%m%d-%H%M%S}",std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
                        const auto file=folder/(stamp+".bmp");
                        save_bmp(file,renderer.width(),renderer.height(),pixels);
                        done.path=file.string();done.width=renderer.width();done.height=renderer.height();
                    } catch (const std::exception& error) {done.error=error.what();}
                    agent_picture_done=std::move(done);agent_picture.reset();
                }
                if (mesh_capture) {
                    auto path = mesh_evidence; path += L"-"+std::to_wstring(mesh_generation)+L".bmp";
                    save_bmp(path,renderer.width(),renderer.height(),pixels); mesh_image_saved = true;
                    mesh_counts=world_worker.stats();
                    if (bundle) bundle->finish(mesh_counts.capture_match && !mesh_counts.capture_post_events &&
                                                !mesh_counts.input_queued && !mesh_counts.output_queued && !mesh_counts.failed &&
                                                !world_scene.needs_frame() && !world_scene.failed() && !texture_stats.failed &&
                                                !material_stats.failed && !legacy_stats.failed && !mesh_counts.avatar_content.needs_poll && !mesh_counts.avatar_content.limit &&
                                                !renderer.pending_upload_bytes() && !renderer.queued_texture_bytes() && !renderer.dropped_draws());
                }
                if (mesh_log.is_open() && (mesh_capture || now-mesh_sample >= std::chrono::seconds(1))) {
                    const auto bundle_stats=bundle ? bundle->stats() : prism::capture::BundleStats{};
                    const auto pipeline=asset_streamer ? asset_streamer->stats() : streaming::PipelineStats{};
                    const auto disk=asset_streamer ? asset_streamer->disk_stats() : streaming::DiskCacheStats{};
                    const auto ram=memory::status();
                    const auto light_state=world_scene.light_counts(); const auto& light_render=renderer.lighting_counts();
                    mesh_log << "{\"elapsed_ms\":" << std::chrono::duration_cast<std::chrono::milliseconds>(now-start).count()
                             << ",\"generation\":" << mesh_generation << ",\"online\":" << int(mesh_online)
                             << ",\"world_active\":" << int(world_scene.active()) << ",\"settled\":" << int(settled)
                             << ",\"capture_forced\":" << int(capture_forced)
                             << ",\"capture_post_events\":" << mesh_counts.capture_post_events
                             << ",\"viewport_width\":" << renderer.width() << ",\"viewport_height\":" << renderer.height()
                             << ",\"camera_x\":" << camera.position.x << ",\"camera_y\":" << camera.position.y
                             << ",\"camera_z\":" << camera.position.z << ",\"camera_yaw\":" << camera.yaw
                             << ",\"camera_pitch\":" << camera.pitch
                             << ",\"image_saved\":" << int(mesh_image_saved) << ",\"prims\":" << mesh_counts.prims
                             << ",\"sculpt_instances\":" << mesh_counts.sculpts << ",\"sculpt_ready\":" << sculpt_counts.ready
                             << ",\"sculpt_pending\":" << sculpt_counts.pending << ",\"sculpt_failed\":" << sculpt_counts.failed
                             << ",\"mesh_instances\":" << mesh_counts.meshes << ",\"mesh_ready\":" << rendered_meshes
                             << ",\"mesh_decoded\":" << mesh_counts.mesh_ready
                             << ",\"mesh_pending\":" << mesh_counts.mesh_pending << ",\"mesh_failed\":" << mesh_counts.mesh_failed
                             << ",\"terrain\":" << mesh_counts.terrain << ",\"fetches\":" << mesh_counts.assets.requests
                             << ",\"http_requests\":" << mesh_counts.assets.http_requests << ",\"received_bytes\":" << mesh_counts.assets.received_bytes
                             << ",\"http_ok\":" << mesh_counts.assets.http_ok << ",\"http_status_errors\":" << mesh_counts.assets.http_status
                             << ",\"http_tls_errors\":" << mesh_counts.assets.http_tls << ",\"http_network_errors\":" << mesh_counts.assets.http_network
                             << ",\"http_timeouts\":" << mesh_counts.assets.http_timeout << ",\"http_redirects\":" << mesh_counts.assets.http_redirect
                             << ",\"http_other_errors\":" << mesh_counts.assets.http_other << ",\"last_http_status\":" << mesh_counts.assets.last_http_status
                             << ",\"last_http_error\":" << mesh_counts.assets.last_http_error << ",\"last_native_error\":" << mesh_counts.assets.last_native_error
                             << ",\"last_range_error\":" << mesh_counts.assets.last_range_error
                             << ",\"cache_hits\":" << mesh_counts.assets.cache_hits << ",\"cache_bytes\":" << mesh_counts.assets.cached_bytes
                             << ",\"asset_rigged\":" << mesh_counts.assets.rigged << ",\"asset_too_large\":" << mesh_counts.assets.too_large
                             << ",\"asset_invalid\":" << mesh_counts.assets.invalid << ",\"asset_unavailable\":" << mesh_counts.assets.unavailable
                             << ",\"asset_uv_fallback_faces\":" << mesh_counts.assets.uv_fallback_faces
                             << ",\"asset_overflow\":" << mesh_counts.assets.overflow
                             << ",\"mesh_cap_flags\":" << (online ? online->mesh_capability_flags() : 0)
                             << ",\"input_queued\":" << mesh_counts.input_queued << ",\"output_queued\":" << mesh_counts.output_queued
                             << ",\"output_bytes\":" << mesh_counts.output_bytes << ",\"asset_queued\":" << mesh_counts.assets.queued
                             << ",\"world_resources\":" << world_scene.resource_count() << ",\"world_resource_bytes\":" << world_scene.resource_bytes()
                             << ",\"renderer_live_bytes\":" << renderer.live_mesh_bytes() << ",\"renderer_retired_bytes\":" << renderer.retired_mesh_bytes()
                             << ",\"upload_queue_bytes\":" << renderer.pending_upload_bytes() << ",\"upload_remaining_bytes\":" << renderer.remaining_upload_bytes()
                             << ",\"uploaded_bytes\":" << renderer.uploaded_bytes() << ",\"upload_deferrals\":" << renderer.upload_deferrals()
                             << ",\"dropped_draws\":" << renderer.dropped_draws()
                             << ",\"texture_total\":" << texture_counts.total << ",\"texture_ready\":" << texture_counts.ready
                             << ",\"texture_recovered\":" << texture_stats.recovered
                             << ",\"texture_pending\":" << texture_counts.pending << ",\"texture_failed\":" << texture_counts.failed
                             << ",\"texture_representations\":" << texture_counts.representations
                             << ",\"texture_representations_ready\":" << texture_counts.representation_ready
                             << ",\"texture_representations_pending\":" << texture_counts.representation_pending
                             << ",\"texture_representations_failed\":" << texture_counts.representation_failed
                             << ",\"texture_visible_pending\":" << texture_counts.visible_pending << ",\"texture_evicted\":" << texture_counts.evicted
                             << ",\"texture_evictions\":" << texture_counts.evictions << ",\"texture_step_downs\":" << texture_counts.step_downs
                             << ",\"texture_work_queued\":" << texture_counts.queued << ",\"texture_deferred_objects\":" << texture_counts.deferred_objects
                             << ",\"texture_deferred_projectors\":" << texture_counts.deferred_projectors
                             << ",\"texture_limit\":" << int(texture_counts.limit) << ",\"texture_fetches\":" << texture_stats.requests
                             << ",\"texture_http_requests\":" << texture_stats.http_requests << ",\"texture_http_ok\":" << texture_stats.http_ok
                             << ",\"texture_http_status\":" << texture_stats.http_status << ",\"texture_http_tls\":" << texture_stats.http_tls
                             << ",\"texture_http_network\":" << texture_stats.http_network << ",\"texture_http_timeout\":" << texture_stats.http_timeout
                             << ",\"texture_http_redirect\":" << texture_stats.http_redirect << ",\"texture_http_other\":" << texture_stats.http_other
                             << ",\"texture_last_status\":" << texture_stats.last_http_status << ",\"texture_last_error\":" << texture_stats.last_http_error
                             << ",\"texture_last_native_error\":" << texture_stats.last_native_error << ",\"texture_last_range_error\":" << texture_stats.last_range_error
                             << ",\"texture_last_failure_status\":" << texture_stats.last_failure_status << ",\"texture_last_failure_error\":" << texture_stats.last_failure_error
                             << ",\"texture_last_failure_native_error\":" << texture_stats.last_failure_native_error << ",\"texture_last_failure_range_error\":" << texture_stats.last_failure_range_error
                             << ",\"texture_received_bytes\":" << texture_stats.received_bytes << ",\"texture_cache_hits\":" << texture_stats.cache_hits
                             << ",\"texture_cache_bytes\":" << texture_stats.cached_bytes << ",\"texture_queued\":" << texture_stats.queued
                             << ",\"texture_invalid\":" << texture_stats.invalid << ",\"texture_unsupported\":" << texture_stats.unsupported
                             << ",\"texture_too_large\":" << texture_stats.too_large << ",\"texture_unavailable\":" << texture_stats.unavailable
                             << ",\"texture_overflow\":" << texture_stats.overflow << ",\"texture_decode_us\":" << texture_stats.decode_us
                             << ",\"texture_max_decode_us\":" << texture_stats.max_decode_us
                             << ",\"texture_compressed\":" << texture_stats.compressed << ",\"texture_compressed_bc1\":" << texture_stats.compressed_bc1 << ",\"texture_compress_us\":" << texture_stats.compress_us
                             << ",\"texture_compressed_saved_bytes\":" << texture_stats.compressed_saved_bytes
                             << ",\"asset_disk_hits\":" << disk.hits << ",\"asset_disk_misses\":" << disk.misses
                             << ",\"asset_shared_fetches\":" << disk.shared << ",\"asset_disk_writes\":" << disk.writes
                             << ",\"asset_disk_corrupt\":" << disk.corrupt << ",\"asset_disk_errors\":" << disk.errors
                             << ",\"asset_disk_evictions\":" << disk.evictions << ",\"asset_disk_bytes\":" << disk.bytes
                             << ",\"stream_fetch_queued\":" << pipeline.fetch_queued << ",\"stream_decode_queued\":" << pipeline.decode_queued
                             << ",\"stream_fetch_active\":" << pipeline.fetching << ",\"stream_decode_active\":" << pipeline.decoding
                             << ",\"stream_encoded_reserved\":" << pipeline.reserved_bytes << ",\"stream_encoded_peak\":" << pipeline.peak_reserved_bytes
                             << ",\"stream_fetch_queue_us\":" << pipeline.fetch_queue_us << ",\"stream_decode_queue_us\":" << pipeline.decode_queue_us
                             << ",\"stream_fetch_us\":" << pipeline.fetch_us << ",\"stream_decode_us\":" << pipeline.decode_us
                             << ",\"stream_upload_latency_us\":" << renderer.upload_latency_us() << ",\"stream_max_upload_latency_us\":" << renderer.max_upload_latency_us()
                             << ",\"texture_ready_latency_us\":" << texture_counts.ready_us << ",\"texture_max_ready_latency_us\":" << texture_counts.max_ready_us
                             << ",\"pbr_material_total\":" << material_counts.total << ",\"pbr_material_ready\":" << material_counts.ready
                             << ",\"pbr_material_pending\":" << material_counts.pending << ",\"pbr_material_failed\":" << material_counts.failed
                             << ",\"pbr_assigned_faces\":" << material_counts.faces << ",\"pbr_unresolved_faces\":" << material_counts.unresolved_faces
                             << ",\"glow_suppressed_faces\":" << material_counts.glow_faces
                             << ",\"unsupported_texgen_faces\":" << material_counts.unsupported_texgen_faces
                             << ",\"pbr_material_limit\":" << int(material_counts.limit)
                             << ",\"object_light_records\":" << material_counts.lights << ",\"object_projector_records\":" << material_counts.projectors
                             << ",\"light_records\":" << light_state.total << ",\"light_projector_records\":" << light_state.projectors
                             << ",\"light_deferred_projectors\":" << light_state.deferred << ",\"light_state_overflow\":" << light_state.overflow
                             << ",\"light_candidates\":" << light_render.candidates << ",\"light_selected\":" << light_render.selected
                             << ",\"light_projectors_selected\":" << light_render.projectors << ",\"light_projector_maps\":" << light_render.maps
                             << ",\"light_culled\":" << light_render.culled
                             << ",\"light_inactive\":" << light_render.inactive << ",\"light_invalid\":" << light_render.invalid
                             << ",\"light_missing_maps\":" << light_render.missing_maps << ",\"light_dropped\":" << light_render.dropped
                             << ",\"legacy_material_total\":" << legacy_counts.total << ",\"legacy_material_ready\":" << legacy_counts.ready
                             << ",\"legacy_material_pending\":" << legacy_counts.pending << ",\"legacy_material_failed\":" << legacy_counts.failed
                             << ",\"legacy_assigned_faces\":" << legacy_counts.faces << ",\"legacy_unresolved_faces\":" << legacy_counts.unresolved_faces
                             << ",\"legacy_material_limit\":" << int(legacy_counts.limit)
                             << ",\"legacy_cap_flags\":" << (online ? online->legacy_material_capability_flags() : 0)
                             << ",\"legacy_fetches\":" << legacy_stats.requests << ",\"legacy_received_bytes\":" << legacy_stats.received_bytes
                             << ",\"legacy_http_ok\":" << legacy_stats.http_ok << ",\"legacy_http_status\":" << legacy_stats.http_status
                             << ",\"legacy_http_network\":" << legacy_stats.http_network << ",\"legacy_http_tls\":" << legacy_stats.http_tls
                             << ",\"legacy_http_other\":" << legacy_stats.http_other << ",\"legacy_last_status\":" << legacy_stats.last_status
                             << ",\"legacy_last_error\":" << legacy_stats.last_error << ",\"legacy_last_native_error\":" << legacy_stats.last_native_error
                             << ",\"legacy_last_failure_status\":" << legacy_stats.last_failure_status << ",\"legacy_last_failure_error\":" << legacy_stats.last_failure_error
                             << ",\"legacy_last_failure_native_error\":" << legacy_stats.last_failure_native_error
                             << ",\"pbr_fetches\":" << material_stats.requests << ",\"pbr_received_bytes\":" << material_stats.received_bytes
                             << ",\"pbr_http_ok\":" << material_stats.http_ok << ",\"pbr_http_status\":" << material_stats.http_status
                             << ",\"pbr_http_network\":" << material_stats.http_network << ",\"pbr_http_tls\":" << material_stats.http_tls
                             << ",\"pbr_http_other\":" << material_stats.http_other << ",\"pbr_last_status\":" << material_stats.last_status
                             << ",\"pbr_last_error\":" << material_stats.last_error << ",\"pbr_last_native_error\":" << material_stats.last_native_error
                             << ",\"pbr_last_failure_status\":" << material_stats.last_failure_status << ",\"pbr_last_failure_error\":" << material_stats.last_failure_error
                             << ",\"pbr_last_failure_native_error\":" << material_stats.last_failure_native_error
                             << ",\"pbr_invalid_encodings\":" << json_counts(material_stats.invalid_encodings)
                             << ",\"pbr_invalid_assets\":" << json_counts(material_stats.invalid_assets)
                             << ",\"pbr_invalid_gltf\":" << json_counts(material_stats.invalid_gltf)
                             << ",\"pbr_invalid_textures\":" << json_counts(material_stats.invalid_textures)
                             << ",\"pbr_invalid_uris\":" << json_counts(material_stats.invalid_uris)
                             << ",\"pbr_last_invalid_encoding\":" << unsigned(material_stats.last_invalid.encoding)
                             << ",\"pbr_last_invalid_asset\":" << unsigned(material_stats.last_invalid.asset)
                             << ",\"pbr_last_invalid_gltf\":" << unsigned(material_stats.last_invalid.gltf)
                             << ",\"pbr_last_invalid_texture\":" << unsigned(material_stats.last_invalid.texture)
                             << ",\"pbr_last_invalid_uri\":" << unsigned(material_stats.last_invalid.uri)
                             << ",\"pbr_last_invalid_body_bytes\":" << material_stats.last_invalid.body_bytes
                             << ",\"pbr_last_invalid_json_bytes\":" << material_stats.last_invalid.json_bytes
                             << ",\"texture_gpu_count\":" << renderer.live_texture_count() << ",\"texture_gpu_bytes\":" << renderer.live_texture_bytes()
                             << ",\"texture_gpu_retired_bytes\":" << renderer.retired_texture_bytes() << ",\"texture_gpu_queue_bytes\":" << renderer.queued_texture_bytes()
                             << ",\"texture_gpu_allocation_bytes\":" << renderer.live_texture_allocation_bytes()
                             << ",\"texture_gpu_retired_allocation_bytes\":" << renderer.retired_texture_allocation_bytes()
                             << ",\"texture_budget_sampled\":" << int(renderer.texture_budget_sampled())
                             << ",\"texture_pool_budget_bytes\":" << renderer.texture_budget()
                             << ",\"ram_available_bytes\":" << ram.host.available << ",\"ram_commit_available_bytes\":" << ram.host.commit_available << ",\"ram_commit_growth_bytes\":" << ram.host.commit_growth
                             << ",\"ram_managed_bytes\":" << ram.managed << ",\"ram_pool_budget_bytes\":" << ram.budget
                             << ",\"ram_mesh_pool_bytes\":" << ram.pools[unsigned(memory::Pool::mesh)]
                             << ",\"ram_texture_pool_bytes\":" << ram.pools[unsigned(memory::Pool::texture)]
                             << ",\"video_local_budget_bytes\":" << renderer.texture_budget_reported()
                             << ",\"video_local_usage_bytes\":" << renderer.texture_budget_usage()
                             << ",\"texture_gpu_uploaded_bytes\":" << renderer.texture_uploaded_bytes()
                             << ",\"invalid_appearance_updates\":" << mesh_counts.invalid_appearance_updates
                             << ",\"avatar_assets\":" << mesh_counts.avatar_content.total << ",\"avatar_pending\":" << mesh_counts.avatar_content.pending
                             << ",\"avatar_ready\":" << mesh_counts.avatar_content.ready << ",\"avatar_failed\":" << mesh_counts.avatar_content.failed
                             << ",\"avatar_mesh_ready\":" << mesh_counts.avatar_content.meshes << ",\"avatar_rigged_ready\":" << mesh_counts.avatar_content.rigged
                             << ",\"avatar_animation_ready\":" << mesh_counts.avatar_content.animations << ",\"avatar_baked_ready\":" << mesh_counts.avatar_content.baked
                             << ",\"avatar_texture_ready\":" << mesh_counts.avatar_content.textures << ",\"avatar_asset_limit\":" << int(mesh_counts.avatar_content.limit)
                             << ",\"bundle_enabled\":" << int(bool(bundle)) << ",\"bundle_good\":" << int(bundle_stats.good)
                             << ",\"bundle_finished\":" << int(bundle_stats.finished) << ",\"bundle_complete\":" << int(bundle_stats.complete)
                             << ",\"bundle_saved\":" << bundle_stats.saved << ",\"bundle_missing\":" << bundle_stats.missing
                             << ",\"bundle_overflow\":" << bundle_stats.overflow << ",\"bundle_unsupported\":" << bundle_stats.unsupported
                             << ",\"bundle_failed_mesh_saved\":" << bundle_stats.failed_mesh_saved
                             << ",\"bundle_failed_mesh_overflow\":" << bundle_stats.failed_mesh_overflow
                             << ",\"bundle_failed_pbr_saved\":" << bundle_stats.failed_pbr_saved
                             << ",\"bundle_failed_pbr_overflow\":" << bundle_stats.failed_pbr_overflow
                             << ",\"bundle_failed_pbr_blocked\":" << bundle_stats.failed_pbr_blocked
                             << ",\"bundle_queued_bytes\":" << bundle_stats.queued_bytes << ",\"bundle_inflight_bytes\":" << bundle_stats.inflight_bytes
                             << ",\"bundle_reserved_bytes\":" << bundle_stats.reserved_bytes << ",\"bundle_rejected\":" << bundle_stats.rejected
                             << ",\"failed\":" << int(mesh_counts.failed || mesh_counts.assets.failed || texture_stats.failed || material_stats.failed || legacy_stats.failed || world_scene.failed()) << "}\n";
                    mesh_log.flush(); check(bool(mesh_log),"mesh evidence could not be written"); mesh_sample = now;
                }
                loop_tail_ms=elapsed_ms(tail_start);
                ++frame;
            }
            performance.stop("shutdown");
            renderer.finish();performance.finish();
            if (!performance_root.empty()) {
                check(performance_started,"performance capture never started; increase --frames or reduce --perf-warmup-frames");
                check(performance.state()==PerformanceCapture::State::saved,"performance capture could not be saved");
                std::cout<<"Performance capture: "<<performance.directory()<<'\n';
            }
            if (!world_replay.empty() && !asset_bundle.empty()) {
                const auto& a=avatars.stats();
                std::cout<<"Avatar frame: avatars="<<a.avatars<<" assets_ready="<<a.ready<<" components="<<a.components<<" rigged="<<a.rigged
                    <<" body="<<a.body<<" rigid="<<a.rigid<<" pending="<<a.pending<<" failed="<<a.failed<<" masks="<<a.masks_pending
                    <<" clips_pending="<<a.clips_pending<<" unsupported="<<a.unsupported<<" rejected="<<a.rejected<<" target_seconds="<<avatar_target<<'\n';
                std::cout<<"Avatar policy: adaptive="<<a.adaptive<<" automatic="<<a.automatic<<" workers="<<a.work.workers<<" jobs="<<a.work.jobs
                    <<" estimate_ms="<<a.estimated_ms<<" visible="<<a.visible<<" lod_pending="<<a.lod_pending<<" lod_fallbacks="<<a.lod_fallbacks
                    <<" requested_lods="<<a.requested_lods[0]<<','<<a.requested_lods[1]<<','<<a.requested_lods[2]<<','<<a.requested_lods[3]
                    <<" resident_lods="<<a.resident_lods[0]<<','<<a.resident_lods[1]<<','<<a.resident_lods[2]<<','<<a.resident_lods[3]<<'\n';
                if(!a.error.empty()) std::cout<<"Avatar evaluation: "<<a.error<<'\n';
                const auto world=world_worker.stats(); const auto textures=world_scene.texture_counts(renderer);
                const auto materials=world_scene.material_counts();
                const auto sculpts=world_scene.sculpt_counts(renderer);
                const auto legacy_values=world_scene.legacy_counts();
                const auto light_state=world_scene.light_counts(); const auto& light_render=renderer.lighting_counts();
                const auto texture_stats=assets.texture_stats();
                const auto material_stats=assets.material_stats();
                const auto legacy_stats=assets.legacy_stats();
                const auto ram=memory::status();
                if(graphics.physical_sky) {const auto [gains,means,horizon,zenith,sky]=renderer.physical_sky_summary();
                    std::cout << "Physical sky: sky gain " << gains.x << " (" << sky.x << ' ' << sky.y << ' ' << sky.z << "), glow gain " << gains.z << ", fallback " << gains.y << ", physical " << means.x
                              << ", second life " << means.y << ", ring samples " << means.z << ", horizon " << horizon.x << ' ' << horizon.y << ' ' << horizon.z
                              << ", zenith " << zenith.x << ' ' << zenith.y << ' ' << zenith.z << '\n';}
                std::cout << "{\"replay_records_fed\":" << replay_position << ",\"replay_records_total\":" << replay_events.size()
                          << ",\"world_active\":" << int(world_scene.active()) << ",\"visible_objects\":" << world_scene.object_count()
                          << ",\"prims\":" << world.prims << ",\"sculpts\":" << world.sculpts << ",\"avatars\":" << world.avatars
                          << ",\"sculpt_ready\":" << sculpts.ready << ",\"sculpt_pending\":" << sculpts.pending << ",\"sculpt_failed\":" << sculpts.failed
                          << ",\"attachments\":" << world.attachments << ",\"unsupported\":" << world.unsupported
                          << ",\"mesh_instances\":" << world.meshes << ",\"mesh_ready\":" << world_scene.ready_mesh_instances(renderer)
                          << ",\"mesh_pending\":" << world.mesh_pending << ",\"mesh_failed\":" << world.mesh_failed
                          << ",\"mesh_uv_fallback_faces\":" << world.assets.uv_fallback_faces
                          << ",\"terrain\":" << world.terrain << ",\"texture_total\":" << textures.total
                          << ",\"texture_ready\":" << textures.ready << ",\"texture_pending\":" << textures.pending
                          << ",\"texture_representations\":" << textures.representations
                          << ",\"texture_representations_ready\":" << textures.representation_ready
                          << ",\"texture_representations_pending\":" << textures.representation_pending
                          << ",\"texture_representations_failed\":" << textures.representation_failed
                          << ",\"texture_failed\":" << textures.failed << ",\"texture_limit\":" << int(textures.limit)
                          << ",\"texture_visible_pending\":" << textures.visible_pending << ",\"texture_evicted\":" << textures.evicted
                          << ",\"texture_evictions\":" << textures.evictions << ",\"texture_step_downs\":" << textures.step_downs
                          << ",\"pbr_material_total\":" << materials.total << ",\"pbr_material_ready\":" << materials.ready
                          << ",\"pbr_material_pending\":" << materials.pending << ",\"pbr_material_failed\":" << materials.failed
                          << ",\"pbr_assigned_faces\":" << materials.faces << ",\"pbr_unresolved_faces\":" << materials.unresolved_faces
                          << ",\"glow_suppressed_faces\":" << materials.glow_faces
                          << ",\"unsupported_texgen_faces\":" << materials.unsupported_texgen_faces
                          << ",\"object_light_records\":" << materials.lights << ",\"object_projector_records\":" << materials.projectors
                          << ",\"light_records\":" << light_state.total << ",\"light_projector_records\":" << light_state.projectors
                          << ",\"light_deferred_projectors\":" << light_state.deferred << ",\"light_state_overflow\":" << light_state.overflow
                          << ",\"light_candidates\":" << light_render.candidates << ",\"light_selected\":" << light_render.selected
                          << ",\"light_projectors_selected\":" << light_render.projectors << ",\"light_projector_maps\":" << light_render.maps
                          << ",\"light_culled\":" << light_render.culled
                          << ",\"light_inactive\":" << light_render.inactive << ",\"light_invalid\":" << light_render.invalid
                          << ",\"light_missing_maps\":" << light_render.missing_maps << ",\"light_dropped\":" << light_render.dropped
                          << ",\"legacy_material_total\":" << legacy_values.total << ",\"legacy_material_ready\":" << legacy_values.ready
                          << ",\"legacy_material_pending\":" << legacy_values.pending << ",\"legacy_material_failed\":" << legacy_values.failed
                          << ",\"legacy_assigned_faces\":" << legacy_values.faces << ",\"legacy_unresolved_faces\":" << legacy_values.unresolved_faces
                          << ",\"legacy_material_limit\":" << int(legacy_values.limit)
                          << ",\"texture_deferred_objects\":" << textures.deferred_objects << ",\"texture_deferred_projectors\":" << textures.deferred_projectors
                          << ",\"world_input_queued\":" << world.input_queued
                          << ",\"world_output_queued\":" << world.output_queued << ",\"scene_needs_frame\":" << int(world_scene.needs_frame())
                          << ",\"mesh_upload_queued_bytes\":" << renderer.pending_upload_bytes()
                          << ",\"mesh_upload_remaining_bytes\":" << renderer.remaining_upload_bytes()
                          << ",\"texture_upload_queued_bytes\":" << renderer.queued_texture_bytes()
                          << ",\"texture_gpu_count\":" << renderer.live_texture_count() << ",\"texture_gpu_bytes\":" << renderer.live_texture_bytes()
                          << ",\"texture_gpu_retired_bytes\":" << renderer.retired_texture_bytes()
                          << ",\"texture_gpu_allocation_bytes\":" << renderer.live_texture_allocation_bytes()
                          << ",\"texture_gpu_retired_allocation_bytes\":" << renderer.retired_texture_allocation_bytes()
                          << ",\"texture_budget_sampled\":" << int(renderer.texture_budget_sampled())
                          << ",\"texture_pool_budget_bytes\":" << renderer.texture_budget()
                          << ",\"ram_available_bytes\":" << ram.host.available << ",\"ram_commit_available_bytes\":" << ram.host.commit_available << ",\"ram_commit_growth_bytes\":" << ram.host.commit_growth
                          << ",\"ram_managed_bytes\":" << ram.managed << ",\"ram_pool_budget_bytes\":" << ram.budget
                          << ",\"ram_mesh_pool_bytes\":" << ram.pools[unsigned(memory::Pool::mesh)]
                          << ",\"ram_texture_pool_bytes\":" << ram.pools[unsigned(memory::Pool::texture)]
                          << ",\"video_local_budget_bytes\":" << renderer.texture_budget_reported()
                          << ",\"video_local_usage_bytes\":" << renderer.texture_budget_usage()
                          << ",\"dropped_draws\":" << renderer.dropped_draws()
                          << ",\"failed\":" << int(world.failed || world.assets.failed || texture_stats.failed || material_stats.failed || legacy_stats.failed || world_scene.failed()) << "}\n";
            }
            end_free_drag(window,false);window.attachment_detach_item={};window.inspect_object_commerce={};
            window.renderer=nullptr;window.ui = nullptr;window.rlv=nullptr;
        }
        DestroyWindow(window.handle);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Prism: " << error.what() << '\n';
        // Kept on disk too: started without a console that stays open, the viewer just vanishes and the line above is lost.
        try {
            std::ofstream log(prism::log_directory()/"fatal-errors.log",std::ios::app);
            SYSTEMTIME now{};GetSystemTime(&now);
            log << std::setfill('0') << now.wYear << '-' << std::setw(2) << now.wMonth << '-' << std::setw(2) << now.wDay << ' ' << std::setw(2) << now.wHour
                << ':' << std::setw(2) << now.wMinute << ':' << std::setw(2) << now.wSecond << "Z pid " << GetCurrentProcessId() << " v" << prism::version_text() << ' ' << prism::build_commit() << ": " << error.what();
            for(int i=1;i<argc;++i)log << (i==1 ? " [" : " ") << argv[i];
            log << (argc>1 ? "]\n" : "\n");
        } catch(...) {}
        // Without a console the viewer would just vanish: say so on screen, and where the log is.
        if (prism::packaged() || output_logged) {
            const std::string text=std::string("Prism stopped: ")+error.what()+"\n\nThis was recorded in "+(prism::log_directory()/"fatal-errors.log").string();
            MessageBoxA(nullptr,text.c_str(),"Prism",MB_OK|MB_ICONERROR);
        }
        return 1;
    }
}
