#pragma once
#include "avatar_frame.h"
#include "avatar_picture.h"
#include <chrono>
#include <deque>
#include <mutex>

namespace prism::avatar {
// Where a picture's camera stands, as the reference viewer aims its appearance editor previews
// (LLVisualParamHint): `distance` metres from `joint` raised by `elevation` metres, `angle` degrees
// around the avatar from straight in front of it, looking back at that point.
struct PictureView {
    std::string joint="mPelvis";
    float distance=.5f,angle=0,elevation=0;
    float fov=1.0471976f; // vertical, radians
    bool orthographic=false; // parallel projection, framed as `fov` frames the target
    unsigned width=128,height=128;
    std::array<float,4> background{0,0,0,0}; // linear; alpha 0 keeps the picture transparent
};
struct PictureRequest {
    std::vector<std::uint8_t> parameters; // the visual parameters to show; empty: the player's own
    PictureView view;
};
// `image` is null when the picture could not be made (the player's avatar not loaded, or it never drew).
struct Picture {std::uint64_t key=0;std::shared_ptr<const texture::Image> image;};

// Pictures of the player's avatar with any shape, and the shape editor's live override of the player's
// own visual parameters. Each picture is taken of a hidden copy of the player's avatar that joins the
// avatar frame (AvatarInput::preview), is evaluated like any avatar in a neutral standing pose, and is
// drawn only into its picture. A couple are made at a time. Thread-safe: the frame calls may come from
// the avatar thread while the UI asks for pictures.
class AvatarPreviews {
public:
    static constexpr unsigned copy_limit=2;
    void set_self(const session::Uuid&);
    // The player's own avatar drawn with these visual parameters until cleared.
    void set_self_parameters(std::optional<std::vector<std::uint8_t>>);
    // The player's visual parameters as last received (not the override); empty until they arrive.
    std::vector<std::uint8_t> received_parameters() const;
    // Replaces any picture still waiting under `key`.
    void request(std::uint64_t key,PictureRequest);
    void cancel(std::uint64_t key);
    void cancel_all();
    std::vector<Picture> take();
    bool busy() const;
    // The avatar frame as the coordinator should see it: pass every frame and change set through here.
    std::shared_ptr<const AvatarFrame> frame(std::shared_ptr<const AvatarFrame>);
    AvatarChanges changes(AvatarChanges);
    // After a finished avatar frame: the pictures to capture now (Renderer::capture_avatar_pictures).
    std::vector<AvatarPictureCapture> captures(const AvatarRenderFrame&);
    // What Renderer::take_avatar_pictures returned.
    void complete(std::vector<AvatarPictureResult>);
private:
    using Clock=std::chrono::steady_clock;
    struct Waiting {std::uint64_t key=0;PictureRequest request;};
    struct Copy {
        std::uint64_t key=0,capture=0;
        PictureRequest request;
        session::Uuid id{};
        std::shared_ptr<const world::Object> root;
        world::Pose pose;
        std::shared_ptr<const AvatarInput> source,input;
        std::shared_ptr<const Appearance> source_appearance,appearance;
        Clock::time_point created;
    };
    std::shared_ptr<const AvatarInput> copy_input(Copy&,const std::shared_ptr<const AvatarInput>& self);
    std::shared_ptr<const AvatarInput> edited_self(const std::shared_ptr<const AvatarInput>& self);
    mutable std::mutex mutex_;
    session::Uuid self_{};
    std::optional<std::vector<std::uint8_t>> self_parameters_;
    std::deque<Waiting> waiting_;
    std::vector<Copy> copies_;
    std::vector<Picture> finished_;
    std::uint64_t revision_=1,built_revision_=0,next_capture_=0;
    std::uint32_t next_copy_=0;
    std::shared_ptr<const AvatarFrame> source_,built_;
    std::shared_ptr<const AvatarInput> self_source_,self_edited_;
    std::shared_ptr<const Appearance> self_source_appearance_,self_appearance_;
    std::uint64_t self_revision_=0,self_edited_revision_=0;
    std::shared_ptr<const Animations> stance_;
    std::shared_ptr<const Appearance> received_;
};
}
