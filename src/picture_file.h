#pragma once
#include <cstdint>
#include <filesystem>
#include <span>

namespace prism {
// Writes an RGBA picture as PNG, or as JPEG at `quality` (0 to 1). Alpha is dropped unless `alpha` asks for it, which
// a PNG keeps (not premultiplied). It is written beside the target first, so a picture is never left half written.
// The calling thread must have COM initialized.
bool write_picture(const std::filesystem::path& path,std::span<const std::uint8_t> rgba,unsigned width,unsigned height,
                   bool jpeg,float quality=.88f,bool alpha=false);
}
