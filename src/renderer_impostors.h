#pragma once
#include "renderer.h"

namespace prism {
struct Renderer::ImpostorState {
    nvrhi::GraphicsPipelineHandle opaque,blend,picture_opaque,picture_blend;
    struct Entry {
        std::uint64_t texture=no_texture,bytes=0;
        nvrhi::TextureHandle depth,color;
        nvrhi::FramebufferHandle target;
        // A picture (renderer_pictures.cpp): its own size, eye and shading without sun shadows.
        unsigned width=0,height=0;
        bool picture=false;
        std::uint64_t content=0;
        Instance quad;
        DirectX::XMFLOAT4X4 projection{};
        DirectX::XMFLOAT3 root{},direction{},light{}; // light: the sun's direction it was lit by
        DirectX::XMFLOAT4 rotation{};
        float yaw=0,pitch=0,pixels=0;
        double updated=-1;
        unsigned resolution=0;
        bool valid=false;
    };
    struct Part {
        SceneId id=0;
        std::uint64_t identity=0,revision=0,mesh=no_texture;
        std::vector<std::pair<std::uint64_t,bool>> textures;
        std::shared_ptr<const SkinPose> skin;
        std::array<float,13> transform{};
        DirectX::XMFLOAT3 minimum{},maximum{};
        bool ready=false,visible=false,bounds_valid=false;
    };
    struct Group {
        SceneId id=0;
        std::vector<std::size_t> objects;
        std::vector<Part> parts;
        std::vector<std::uint64_t> textures;
        std::uint64_t content=0;
        DirectX::XMFLOAT3 root{},direction{},minimum{},maximum{};
        DirectX::XMFLOAT4 rotation{};
        float left=0,right=0,bottom=0,top=0,depth=0,score=0,pixels=0;
        // ready: every part can be captured. geometry: wanted as its parts this frame whatever its rank
        // (selected, under a pointer, across the near plane, or nowhere a quad could stand).
        // away: out of view and too far for its shadow to be missed; it keeps its capture and stays out of the
        // list, so turning the camera towards it changes neither.
        bool self=false,ready=true,geometry=false,away=false,visible=false,full=false,urgent=false,dirty=false;
        bool was_full=false; // in full in view the frame before
        // shown: drawn in view this frame, in full, as its quad or as its parts; was_shown: the frame before.
        bool shown=false,was_shown=false;
        // When it began to wait out of the list for a capture, and when it came among the nearest in view
        // with the camera moving; -1 for neither.
        double waiting=-1,near_since=-1;
        double visible_since=-1; // when it came into view; -1 out of it
        bool textures_dirty=false,dependencies_dirty=false;
        // What the last look at every part left: all of them ready with bounds, and one of them the player's.
        bool parts_ready=false,self_parts=false;
        bool own=false,animesh_object=false; // Instance's, the same for all its parts
        unsigned resolution=64;
        double priority=0;
    };
    std::map<SceneId,Group> groups;
    std::map<SceneId,Entry> entries;
    // Capture textures an avatar gave up (drawn in full again, gone, or wanting another size), kept for the next
    // that wants that size. A camera going round a crowd made and destroyed them on 43% of its frames, each
    // such frame 1.4 ms longer in impostor preparation (2026-11-23). Counted in `bytes`.
    struct Spare {std::uint64_t texture=no_texture,bytes=0;unsigned resolution=0;nvrhi::TextureHandle depth,color;nvrhi::FramebufferHandle target;};
    std::vector<Spare> spares;
    std::vector<const Instance*> instances;
    std::vector<Instance> quads;
    std::vector<SceneId> avatars,refreshes;
    // By place in `instances`: there for a capture alone (always the list's tail), and which capture.
    std::vector<bool> suppressed,placed_suppressed;
    std::vector<int> capture,placed_capture;
    std::vector<Entry*> updates;
    std::uint64_t mesh=no_texture,epoch=0,next_identity=1;
    std::uint64_t bytes=0;
    std::uint64_t next_content=1;
    // The scene list's layout when the groups were last gone through (SceneLayout): while it holds and the
    // updates follow one another, each group's `objects` are still its parts' places.
    std::uint64_t layout_serial=0,layout_update=0;
    bool layout_valid=false;
    unsigned width=0,height=0;
    bool lit=false,probes=false;
    bool blank=false;std::uint64_t blank_texture=no_texture; // VisionFrame's, as the groups' content last counted it
    shadows::Mode shadows=shadows::Mode::off;
    // Captures are lit. A region's day moves the sun a little every frame, so a new direction does not
    // discard them (it did, all of them, every frame: 56 of 58 drawn in full, 2026-11-23); one lit by a
    // sun more than a degree away is captured again ahead of the others (Entry::light).
    DirectX::XMFLOAT3 light{};
    // The camera a frame ago, and when it last turned or travelled fast.
    DirectX::XMFLOAT3 camera_position{};
    float camera_yaw=0,camera_pitch=0;
    double camera_seconds=-1,camera_moved=-1e9;
};
struct Renderer::PictureState {
    std::mutex mutex; // queued, cancelled and results cross threads; the rest is the drawing thread's
    std::vector<AvatarPictureCapture> queued;
    std::vector<AvatarPictureResult> results;
    bool cancelled=false;
    struct Active {AvatarPictureCapture request;std::chrono::steady_clock::time_point queued;};
    std::vector<Active> active;
    struct Target {unsigned width=0,height=0;nvrhi::TextureHandle color,depth;nvrhi::FramebufferHandle framebuffer;};
    std::vector<Target> targets;
    struct Capture {AvatarPictureCapture request;ImpostorState::Entry entry;std::vector<const Instance*> instances;bool recorded=false;};
    std::vector<Capture> captures; // this frame's
    struct Readback {
        AvatarPictureCapture request;
        nvrhi::StagingTextureHandle pixels;
        nvrhi::BufferHandle exposure;
        nvrhi::EventQueryHandle done;
        bool submitted=false;
    };
    std::vector<Readback> readbacks;
    std::vector<const Instance*> visible,combined;
};
}
