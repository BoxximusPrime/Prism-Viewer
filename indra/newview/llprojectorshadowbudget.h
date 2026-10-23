/**
 * Client-local, equal-resolution projector depth budget.
 * Copyright (C) 2026 Prism Viewer contributors. SPDX-License-Identifier: LGPL-2.1-only
 */
#ifndef LL_LLPROJECTORSHADOWBUDGET_H
#define LL_LLPROJECTORSHADOWBUDGET_H
#include <algorithm>
#include <cstdint>
namespace LLProjectorShadowBudget
{
struct Plan { uint32_t side = 0, count = 0; uint64_t bytes = 0; };
inline Plan plan(uint32_t count, uint32_t requestedSide, uint32_t maximumSide,
                 uint64_t budget, uint64_t reserved, bool automatic = false)
{
    Plan result;
    if (!count || maximumSide < 256 || budget <= reserved) return result;
    uint32_t side = std::min(std::clamp(requestedSide, 256u, 8192u), maximumSide);
    if (automatic && count > 2)
    {
        // Keep at most two ceiling-sized maps' texels, without scene-dependent reallocations.
        const uint64_t texels = uint64_t(side)*side*2;
        side -= side % 64;
        while (side > 256 && uint64_t(side)*side > texels/count) side -= 64;
    }
    const uint64_t available = budget - reserved;
    // Preserve count before detail, but never go below the explicit quality floor.
    while (side > 256 && uint64_t(side)*side*4 > available/count)
        side = std::max(256u, (side-1)/64*64);
    count = uint32_t(std::min(uint64_t(count), available/(uint64_t(side)*side*4)));
    if (count) result = {side, count, uint64_t(side)*side*4*count};
    return result;
}
}
#endif
