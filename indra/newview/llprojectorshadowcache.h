/** Exact depth inputs and conservative stable-caster classification. */
#ifndef LL_LLPROJECTORSHADOWCACHE_H
#define LL_LLPROJECTORSHADOWCACHE_H
#include "llrendercontentrevision.h"
#include "llshadowcastermembership.h"
#include <array>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
namespace LLProjectorShadowCache
{
struct Texture
{
    LLRenderContentRevision::Watch content;
    std::array<int, 14> sampler{};
    std::array<float, 9> filtering{};
    bool operator==(const Texture& b) const
    { return content.revision == b.content.revision && sampler == b.sampler && filtering == b.filtering; }
};
struct Draw
{
    uintptr_t identity = 0; // Lookup token only; equality compares rendered inputs.
    LLRenderContentRevision::Watch geometry;
    std::array<uint32_t, 6> range{};
    std::array<float, 19> model{};
    std::array<float, 25> material{}; // texture matrix, packed PBR UV transform, cutoff
    std::vector<Texture> textures;
    std::string shader;
    bool operator==(const Draw& b) const
    { return geometry.revision == b.geometry.revision && range == b.range && model == b.model &&
        material == b.material && textures == b.textures && shader == b.shader; }
};
struct Key
{
    std::string owner, shader;
    uint64_t resource = 0;
    uint32_t side = 0, layer = 0, backend = 0;
    std::array<float, 32> matrices{};
    std::array<double, 3> origin{};
    std::vector<bool> renderTypes;
    std::vector<Draw> draws;
    bool eligible = false, emptyPreparation = false;
    uint32_t rejectedPasses = 0, rejectedDraws = 0, rejectedTextures = 0;
    bool dependenciesUnchanged() const
    {
        for (const auto& draw : draws)
        {
            if (!draw.geometry.revision || draw.geometry.changed()) return false;
            for (const auto& texture : draw.textures)
                if (!texture.content.revision || texture.content.changed()) return false;
        }
        return true;
    }
    bool usable() const
    {
        if (!eligible || owner.empty() || shader.empty() || !side || draws.size() > 2048) return false;
        for (auto v : matrices) if (!std::isfinite(v)) return false;
        for (auto v : origin) if (!std::isfinite(v)) return false;
        for (const auto& draw : draws)
        {
            if (!draw.geometry.revision || draw.geometry.changed()) return false;
            for (auto v : draw.model) if (!std::isfinite(v)) return false;
            for (auto v : draw.material) if (!std::isfinite(v)) return false;
            for (const auto& texture : draw.textures)
                {
                    if (!texture.content.revision || texture.content.changed()) return false;
                    for (auto v : texture.filtering) if (!std::isfinite(v)) return false;
                }
        }
        return true;
    }
    bool sameView(const Key& b) const
    {
        return owner == b.owner && shader == b.shader && resource == b.resource &&
            side == b.side && layer == b.layer && backend == b.backend && matrices == b.matrices &&
            origin == b.origin && renderTypes == b.renderTypes;
    }
    bool operator==(const Key& b) const { return sameView(b) && draws == b.draws; }
};
// A changed/new caster stays dynamic until a second identical prepared observation.
using Observations = std::vector<Draw>;
inline Key stableCasters(Key candidates, Observations& previous)
{
    const auto token = [](const Draw& draw) { return std::make_pair(draw.identity, draw.range[0]); };
    Observations current = std::move(candidates.draws);
    const bool ordered = current.size() == previous.size() &&
        std::equal(current.begin(), current.end(), previous.begin(),
            [&](const Draw& a, const Draw& b) { return token(a) == token(b); });
    if (ordered && current == previous)
    {
        candidates.draws = std::move(current);
        return candidates;
    }
    candidates.draws.reserve(current.size());
    if (ordered)
    {
        for (size_t i = 0; i < current.size(); ++i)
            if (current[i] == previous[i]) candidates.draws.push_back(current[i]);
    }
    else
    {
        // Reordering is uncommon; sort pointers, never the large draw snapshots.
        std::vector<const Draw*> sorted;
        sorted.reserve(previous.size());
        for (const auto& draw : previous) sorted.push_back(&draw);
        std::sort(sorted.begin(), sorted.end(),
            [&](const Draw* a, const Draw* b) { return token(*a) < token(*b); });
        for (const auto& draw : current)
        {
            const auto found = std::lower_bound(sorted.begin(), sorted.end(), token(draw),
                [&](const Draw* old, const auto& value) { return token(*old) < value; });
            if (found != sorted.end() && token(**found) == token(draw) && **found == draw)
                candidates.draws.push_back(draw);
        }
    }
    previous = std::move(current);
    return candidates;
}
struct Record
{
    Key captured;
    bool valid = false, wouldReuse = false, skippedPreparation = false;
    uint32_t captureFrame = 0, reusedFrame = 0;
    uint64_t membership = 0, contentEpoch = 0, captures = 0, hits = 0, prepareHits = 0, oraclePairs = 0, oracleFailures = 0;
    mutable uint64_t checkedEpoch = ~uint64_t(0), dependencyQueries = 0, dependencyScans = 0;
    mutable bool checkedDependencies = false;
    bool dependenciesUnchanged() const
    {
        ++dependencyQueries;
        const auto epoch = LLRenderContentRevision::epoch();
        if (checkedEpoch != epoch)
        {
            ++dependencyScans;
            checkedDependencies = captured.dependenciesUnchanged();
            checkedEpoch = epoch == LLRenderContentRevision::epoch() ? epoch : ~uint64_t(0);
        }
        return checkedDependencies;
    }
    bool matches(const Key& key) const { return !oracleFailures && valid && dependenciesUnchanged() && key.usable() && captured == key; }
    bool canSkipPreparation(const Key& header) const
    {
        // Empty preparation has no visibility/streaming/LOD side effects to retain.
        return captured.emptyPreparation && matches(header) &&
            contentEpoch == LLRenderContentRevision::epoch() &&
            LLShadowCasterMembership::changes(membership, {}) == LLShadowCasterMembership::Stamp{};
    }
    void compare(const std::vector<uint32_t>& before, const std::vector<uint32_t>& after)
    {
        if (before.empty() || before.size() != after.size()) return;
        ++oraclePairs;
        if (before != after) { ++oracleFailures; valid = false; }
    }
    void capture(Key key, uint32_t frame)
    {
        checkedEpoch = ~uint64_t(0);
        captured = std::move(key); valid = captured.usable(); captureFrame = frame; reusedFrame = 0;
        membership = LLShadowCasterMembership::cursor(); contentEpoch = LLRenderContentRevision::epoch(); ++captures;
    }
    void reuse(uint32_t frame, bool skipped)
    {
        reusedFrame = frame; skippedPreparation = skipped; ++hits; prepareHits += skipped;
        membership = LLShadowCasterMembership::cursor();
    }
    bool unchangedSinceValidation() const
    {
        return valid && dependenciesUnchanged() &&
            LLShadowCasterMembership::changes(membership, {}) == LLShadowCasterMembership::Stamp{};
    }
};
}
#endif
