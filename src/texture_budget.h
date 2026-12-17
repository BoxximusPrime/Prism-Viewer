#pragma once

#include <algorithm>
#include <cstdint>

namespace prism {

// DXGI usage is process-wide, not per-resource residency. Live and retired
// texture backing requirements estimate the texture portion of that usage;
// the OS budget already reflects other processes' needs. The result is the
// allowance for both live and retired allocations together.
inline std::uint64_t texture_budget_target(std::uint64_t budget, std::uint64_t usage,
                                           std::uint64_t live, std::uint64_t retired)
{
    const auto reserve=budget/5;
    if (budget<=reserve) return 0;
    const auto after_live=usage>live ? usage-live : 0;
    const auto other=after_live>retired ? after_live-retired : 0;
    const auto available=budget-reserve;
    return available>other ? available-other : 0;
}

// held: what the owner holds and gives up when the budget comes down under it (0: nothing is given up).
// What the adapter offers moves by a few hundred megabytes from one second to the next. Every step down
// was taken at once and none back up short of a thirty-second, so the budget settled on the lowest value
// seen and 420 MiB of resident textures were given up for it in forty seconds (2026-12-06). It comes down
// under what is held only by the margin it needs to go up.
inline std::uint64_t adjust_texture_budget(std::uint64_t current,std::uint64_t target,std::uint64_t held=0)
{
    const auto hysteresis=std::max<std::uint64_t>(1,current/32);
    if (target>=current) return target-current>=hysteresis ? target : current;
    if (target>=held || held-target>=hysteresis) return target;
    return std::min(current,held);
}

// Geometry before textures: textures count as room the meshes may take, and the texture budget, which
// counts meshes as taken, comes down to make it (WorldScene::trim_textures gives up the least wanted).
// A texture can be had smaller; a mesh that is not admitted is not drawn at all. Counted as taken, the
// textures had filled a simulated 8 GB card and left the meshes 0.2 GB with 0.26 GB held: an avatar
// that logged back in stayed invisible for minutes, and appeared as soon as the limit was raised
// (2026-12-10).
inline std::uint64_t mesh_budget_target(std::uint64_t budget,std::uint64_t usage,
                                       std::uint64_t live,std::uint64_t retired,std::uint64_t textures)
{
    return std::min(budget/4,texture_budget_target(budget,usage,live+retired+textures,0));
}

}
