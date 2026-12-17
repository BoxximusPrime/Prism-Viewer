#pragma once
#include "scene.h"
#include "texture_decode.h"
#include <array>
#include <memory>

namespace prism {
// One picture of an avatar draw group (Renderer::capture_avatar_pictures): the group drawn alone, lit by
// the frame's sun, sky and local lights without sun shadows, tone-mapped as the main view is, into an
// sRGB image. Positions are renderer world coordinates.
struct AvatarPictureCapture {
    std::uint64_t id=0;
    SceneId group=0;
    DirectX::XMFLOAT3 eye{},target{};
    float fov=1.0471976f; // vertical, radians
    // Parallel projection showing what `fov` would show at the target's distance, without perspective.
    bool orthographic=false;
    unsigned width=128,height=128;
    // Linear colour behind the avatar; alpha 0 keeps the picture transparent around it.
    std::array<float,4> background{0,0,0,0};
};
// `image` is null when the group never became drawable.
struct AvatarPictureResult {
    std::uint64_t id=0;
    std::shared_ptr<const texture::Image> image;
};
}
