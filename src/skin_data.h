#pragma once
#include "finite.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <span>

namespace prism::mesh {
inline constexpr unsigned max_skin_joints = 110;
struct Influence {
    std::array<std::uint16_t,4> joints{};
    std::array<float,4> weights{};
};
static_assert(sizeof(Influence)==24 && offsetof(Influence,weights)==8);
// A uniform unit conversion is not a singular transform. Test conditioning in
// normalized linear coordinates, independently of translation and world units.
inline double relative_skin_determinant(std::span<const float,16> m) {
    double scale=0;
    for(unsigned row=0;row<3;++row) for(unsigned column=0;column<3;++column) scale=std::max(scale,std::abs(double(m[4*row+column])));
    if(!scale || !is_finite(scale)) return 0;
    const auto at=[&](unsigned row,unsigned column){return double(m[row*4+column])/scale;};
    return at(0,0)*(at(1,1)*at(2,2)-at(1,2)*at(2,1))-
        at(0,1)*(at(1,0)*at(2,2)-at(1,2)*at(2,0))+at(0,2)*(at(1,0)*at(2,1)-at(1,1)*at(2,0));
}
}
