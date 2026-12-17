#include "image.h"
#include <array>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace prism {
void save_bmp(const std::filesystem::path& path, unsigned width, unsigned height, std::span<const std::uint8_t> rgba)
{
    if (rgba.size() != std::size_t(width)*height*4) throw std::runtime_error("invalid screenshot size");
    const std::uint32_t row = (width*3 + 3) & ~3u, size = 54 + row*height;
    std::array<std::uint8_t,54> header{};
    auto put = [&](int offset,std::uint32_t value) { for (int i = 0; i < 4; ++i) header[offset+i] = std::uint8_t(value >> (i*8)); };
    header[0]='B'; header[1]='M'; put(2,size); put(10,54); put(14,40); put(18,width); put(22,height);
    header[26]=1; header[28]=24; put(34,row*height);
    std::ofstream out(path,std::ios::binary);
    if (!out) throw std::runtime_error("cannot create screenshot");
    out.write(reinterpret_cast<const char*>(header.data()),header.size());
    std::vector<std::uint8_t> scanline(row);
    for (unsigned y = height; y-- > 0;) {
        for (unsigned x = 0; x < width; ++x) {
            const auto* pixel = rgba.data() + (std::size_t(y)*width+x)*4;
            scanline[x*3]=pixel[2]; scanline[x*3+1]=pixel[1]; scanline[x*3+2]=pixel[0];
        }
        out.write(reinterpret_cast<const char*>(scanline.data()),scanline.size());
    }
    if (!out) throw std::runtime_error("screenshot write failed");
}
}
