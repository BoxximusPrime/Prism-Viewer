#pragma once
#include "avatar_system.h"
#include <filesystem>

namespace prism::avatar {
struct AvatarContent {
    std::shared_ptr<const AvatarDefinition> definition;
    // Indexed by definition.meshes; base files and referenced LOD vertices are shared.
    std::vector<std::shared_ptr<const SystemPart>> parts;
};
// Load packaged compatibility data before joining a session; pose workers never perform file I/O.
AvatarContent load_avatar_content(const std::filesystem::path& directory);
}
