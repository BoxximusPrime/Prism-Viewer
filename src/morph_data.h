#pragma once
#include <DirectXMath.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace prism {
inline constexpr unsigned morph_weight_count=36,hand_weight_count=14;
inline constexpr double morph_weight_sum_limit=1.00001;
using MorphWeights=std::array<float,morph_weight_count>;
struct MorphRange { std::uint32_t first=0,count=0;float normal_length=1; };
struct MorphDelta {
    DirectX::XMFLOAT3 position{},normal{};
    DirectX::XMFLOAT2 texcoord{};
    std::uint32_t weight=0;
};
struct MorphData {
    std::vector<MorphRange> ranges;
    std::vector<MorphDelta> deltas;
    std::size_t bytes() const {return ranges.size()*sizeof(MorphRange)+deltas.size()*sizeof(MorphDelta);}
};
// Hands form a convex mixture; face expressions and blinks are independent layers.
inline bool valid_morph_weights(const MorphWeights& weights) {
    double sum=0;
    for(unsigned i=0;i<weights.size();++i) {
        const auto v=weights[i];if(!std::isfinite(v) || v<0 || v>1)return false;
        if(i<hand_weight_count)sum+=v;
    }
    return sum<=morph_weight_sum_limit;
}
inline bool valid_morph_data(const MorphData& data,std::size_t vertices) {
    if(data.ranges.size()!=vertices || data.deltas.empty() || data.deltas.size()>vertices*morph_weight_count)return false;
    std::size_t end=0;
    for(const auto& range:data.ranges) {
        if(range.first!=end || range.count>morph_weight_count || range.count>data.deltas.size()-end ||
           !std::isfinite(range.normal_length) || range.normal_length<0)return false;
        std::uint64_t mask=0;
        for(unsigned i=0;i<range.count;++i) {
            const auto& d=data.deltas[end+i];
            if(d.weight>=morph_weight_count || (mask&(std::uint64_t(1)<<d.weight)))return false;
            mask|=std::uint64_t(1)<<d.weight;
            for(float v:{d.position.x,d.position.y,d.position.z,d.normal.x,d.normal.y,d.normal.z,d.texcoord.x,d.texcoord.y})
                if(!std::isfinite(v) || std::abs(v)>65536)return false;
        }
        end+=range.count;
    }
    return end==data.deltas.size();
}
struct MorphParameters {
    std::uint32_t ranges=0,deltas=0,reserved[2]{};
    MorphWeights weights{};
};
static_assert(sizeof(MorphRange)==12 && sizeof(MorphDelta)==36 && sizeof(MorphParameters)==160);
}
