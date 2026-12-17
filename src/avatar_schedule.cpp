#include "avatar_schedule.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace prism::avatar {
void schedule_avatars(std::span<const double> costs,unsigned cores,unsigned decoding,unsigned previous,Schedule& out) {
    if(costs.size()>32768)throw std::runtime_error("Avatar schedule limit");
    out.workers=0;out.estimated_ms=0;out.order.resize(costs.size());out.offsets.clear();
    std::iota(out.order.begin(),out.order.end(),0u);
    for(const auto cost:costs) {
        if(!std::isfinite(cost) || cost<0)throw std::runtime_error("Invalid avatar cost estimate");
        out.estimated_ms+=cost;
    }
    // Leave capacity for main/world ownership and the two geometry workers.
    const auto occupied=4ull+decoding;
    const auto available=unsigned(std::min<unsigned long long>(8,cores>occupied ? cores-occupied : 0));
    if(costs.empty())return;
    if(!available || out.estimated_ms<(previous ? .12 : .18)) {out.offsets={0,unsigned(costs.size())};return;}
    std::stable_sort(out.order.begin(),out.order.end(),[&](auto a,auto b){return costs[a]>costs[b];});
    out.offsets.push_back(0);double batch=0;
    for(unsigned i=0;i<out.order.size();++i) {
        const auto cost=costs[out.order[i]];
        if(batch>0 && (cost>=.12 || batch+cost>.18)) {out.offsets.push_back(i);batch=0;}
        batch+=std::max(.001,cost);
        if(batch>=.12) {out.offsets.push_back(i+1);batch=0;}
    }
    if(out.offsets.back()!=costs.size())out.offsets.push_back(unsigned(costs.size()));
    out.workers=std::min(available,unsigned(out.offsets.size()-1));
}
}
