#pragma once
#include <span>
#include <vector>

namespace prism::avatar {
struct Schedule {
    unsigned workers=0;
    double estimated_ms=0;
    std::vector<unsigned> order,offsets;
};
// Costs are recent per-actor CPU-stage wall times. Output storage is reused.
void schedule_avatars(std::span<const double> costs,unsigned cores,unsigned decoding,unsigned previous_workers,Schedule&);
}
