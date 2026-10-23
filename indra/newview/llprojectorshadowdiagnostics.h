/**
 * Diagnostic observations only: unchanged metadata does not prove reusable depth.
 * Copyright (C) 2026 Prism Viewer contributors. SPDX-License-Identifier: LGPL-2.1-only
 */
#ifndef LL_LLPROJECTORSHADOWDIAGNOSTICS_H
#define LL_LLPROJECTORSHADOWDIAGNOSTICS_H
#include "llrendercontentrevision.h"
#include "llshadowcastermembership.h"
#include "lluniformsnapshot.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <utility>
namespace LLProjectorShadowDiagnostics
{
enum Change : uint32_t
{
    NONE = 0, FIRST = 1, OWNER = 2, STORAGE = 4, PROJECTION = 8, ORIGIN = 16,
    PREPARED = 32, GAP = 64, BATCH_LIMIT = 128, NONFINITE = 256, GEOMETRY = 512, TEXTURE = 1024, DURING_CAPTURE = 2048
};
struct Batch
{
    uint32_t type = 0, start = 0, end = 0, count = 0, offset = 0, alphaMode = 0;
    std::array<float, 16> model{}, texture{};
    uint64_t geometryRevision = 0;
    std::vector<uint64_t> textureRevisions;
    float cutoff = 0;
    bool rigged = false, hair = false;
    bool operator==(const Batch& b) const
    {
        return type == b.type && start == b.start && end == b.end && count == b.count &&
            offset == b.offset && alphaMode == b.alphaMode && model == b.model &&
            texture == b.texture && cutoff == b.cutoff && rigged == b.rigged && hair == b.hair;
    }
};
struct SubmittedDraw
{
    LLRenderContentRevision::Watch geometry;
    std::array<unsigned, 6> range{};
    std::array<float, 32> matrices{};
    std::string shader;
    std::vector<std::pair<int, std::array<float, 4>>> uniforms;
    uint32_t inactiveSamplers = 0;
    bool unknownDeformation = false;
    LLUniformSnapshot::Values arrayUniforms;
    std::vector<LLRenderContentRevision::Watch> deformationBuffers;
    std::vector<uint64_t> deformationRevisions;
    std::array<uint64_t, 32> textureRevisions{};
    std::vector<LLRenderContentRevision::Watch> textures;
    bool unknown = false;
    bool operator==(const SubmittedDraw& b) const
    {
        return geometry.revision == b.geometry.revision && range == b.range &&
            matrices == b.matrices && shader == b.shader && uniforms == b.uniforms &&
            LLUniformSnapshot::equal(arrayUniforms, b.arrayUniforms) && deformationRevisions == b.deformationRevisions &&
            inactiveSamplers == b.inactiveSamplers && unknownDeformation == b.unknownDeformation && textureRevisions == b.textureRevisions &&
            unknown == b.unknown;
    }
};
struct Submitted
{
    static constexpr std::size_t MAX_DRAWS = 2048;
    std::vector<SubmittedDraw> draws;
    bool overflow = false, finite = true;
    uint32_t unknownDraws = 0, inactiveSamplers = 0, unknownDeformationDraws = 0;
    void add(SubmittedDraw draw)
    {
        if (draws.size() == MAX_DRAWS) { overflow = true; return; }
        for (float v : draw.matrices) finite &= std::isfinite(v);
        for (const auto& entry : draw.arrayUniforms)
            if (entry.second->type % 10 == 1)
                for (auto word : entry.second->words)
                { float value; std::memcpy(&value, &word, sizeof(value)); finite &= std::isfinite(value); }
        for (const auto& uniform : draw.uniforms)
            for (float v : uniform.second) finite &= std::isfinite(v);
        inactiveSamplers += draw.inactiveSamplers;
        unknownDeformationDraws += draw.unknownDeformation;
        unknownDraws += draw.unknown;
        draws.push_back(std::move(draw));
    }
    std::array<uint32_t, 2> changedDependencies() const
    {
        std::array<uint32_t, 2> changed{};
        for (const auto& draw : draws)
        {
            changed[0] += draw.geometry.changed();
            for (const auto& buffer : draw.deformationBuffers) changed[0] += buffer.changed();
            for (const auto& texture : draw.textures) changed[1] += texture.changed();
        }
        return changed;
    }
};
struct Snapshot
{
    static constexpr std::size_t MAX_BATCHES = 2048;
    LLShadowCasterMembership::Stamp membership = LLShadowCasterMembership::stamp();
    uint64_t membershipCursor = LLShadowCasterMembership::cursor();
    LLShadowCasterMembership::Bounds volume;
    std::string owner;
    uint64_t resource = 0, contentEpoch = 0;
    uint32_t side = 0, layer = 0, backend = 0;
    std::array<float, 32> matrices{};
    std::array<double, 3> origin{};
    std::vector<Batch> batches;
    std::vector<uint32_t> passCounts;
    uint32_t visibleDrawables = 0, riggedBatches = 0, hairBatches = 0;
    bool overflow = false, finite = true;
    void add(Batch batch)
    {
        if (batches.size() == MAX_BATCHES) { overflow = true; return; }
        for (float v : batch.model) finite &= std::isfinite(v);
        for (float v : batch.texture) finite &= std::isfinite(v);
        finite &= std::isfinite(batch.cutoff);
        riggedBatches += batch.rigged; hairBatches += batch.hair;
        batches.push_back(std::move(batch));
    }
};
struct Record
{
    Snapshot captured, pending;
    Submitted submitted, pendingSubmitted;
    bool submittedUnchanged = false;
    bool membershipChanged = false, membershipChangedDuringCapture = false;
    uint64_t submittedUnexplainedDifferences = 0;
    std::array<uint32_t, 2> changedDuringSubmission{};
    uint32_t frame = 0, pendingFrame = 0, changes = FIRST;
    uint64_t captures = 0, unchangedObservations = 0;
    std::array<uint64_t, 12> changeCounts{};
    uint64_t completionEpoch = 0;
    std::vector<uint32_t> depth;
    uint32_t depthFrame = 0, changedPixels = 0, writtenPixels = 0;
    uint64_t depthComparisons = 0, depthDifferences = 0, unexplainedDifferences = 0;
    const char* depthStatus = "disabled";
    void compareDepth(std::vector<uint32_t> fresh, uint32_t currentFrame)
    {
        changedPixels = writtenPixels = 0;
        if (fresh.empty()) { std::vector<uint32_t>().swap(depth); depthFrame = 0; return; }
        const bool compatible = frame == currentFrame && depthFrame + 1 == currentFrame &&
            depth.size() == fresh.size() && !(changes & (FIRST | OWNER | STORAGE | PROJECTION | ORIGIN | GAP));
        depthStatus = compatible ? "compared" : "primed_or_incompatible";
        for (std::size_t i = 0; i < fresh.size(); ++i)
        {
            writtenPixels += fresh[i] != UINT32_MAX;
            if (compatible) changedPixels += fresh[i] != depth[i];
        }
        if (compatible)
        {
            ++depthComparisons;
            depthDifferences += changedPixels != 0;
            unexplainedDifferences += changedPixels != 0 && observedUnchanged;
            submittedUnexplainedDifferences += changedPixels != 0 && submittedUnchanged;
        }
        depth = std::move(fresh); depthFrame = currentFrame;
    }
    bool prepared = false, observedUnchanged = false;
    void prepare(Snapshot snapshot, uint32_t currentFrame)
    {
        pendingSubmitted = {};
        pending = std::move(snapshot); pendingFrame = currentFrame; prepared = true;
    }
    bool commit(uint32_t currentFrame, uint64_t epoch = 0)
    {
        if (!prepared || pendingFrame != currentFrame) { prepared = false; return false; }
        changes = captures ? NONE : FIRST;
        if (captures)
        {
            if (captured.owner != pending.owner) changes |= OWNER;
            if (captured.resource != pending.resource || captured.side != pending.side ||
                captured.layer != pending.layer || captured.backend != pending.backend) changes |= STORAGE;
            if (captured.matrices != pending.matrices) changes |= PROJECTION;
            if (captured.origin != pending.origin) changes |= ORIGIN;
            if (captured.batches != pending.batches || captured.passCounts != pending.passCounts ||
                captured.visibleDrawables != pending.visibleDrawables) changes |= PREPARED;
            if (captured.batches.size() == pending.batches.size())
                for (std::size_t i = 0; i < pending.batches.size(); ++i)
                {
                    if (captured.batches[i].geometryRevision != pending.batches[i].geometryRevision) changes |= GEOMETRY;
                    if (captured.batches[i].textureRevisions != pending.batches[i].textureRevisions) changes |= TEXTURE;
                }
            if (currentFrame != frame + 1) changes |= GAP;
        }
        membershipChanged = captures && LLShadowCasterMembership::changes(captured.membershipCursor, pending.volume) != LLShadowCasterMembership::Stamp{};
        membershipChangedDuringCapture = LLShadowCasterMembership::changes(pending.membershipCursor, pending.volume) != LLShadowCasterMembership::Stamp{};
        changedDuringSubmission = pendingSubmitted.changedDependencies();
        submittedUnchanged = captures && currentFrame == frame + 1 &&
            !membershipChanged && !membershipChangedDuringCapture &&
            pendingSubmitted.unknownDeformationDraws == 0 && submitted.unknownDeformationDraws == 0 &&
            !pendingSubmitted.overflow && !submitted.overflow && pendingSubmitted.finite && submitted.finite &&
            pendingSubmitted.unknownDraws == 0 && submitted.unknownDraws == 0 &&
            changedDuringSubmission == std::array<uint32_t, 2>{} &&
            pendingSubmitted.draws == submitted.draws;
        submitted = std::move(pendingSubmitted);
        completionEpoch = epoch;
        if (pending.contentEpoch != epoch) changes |= DURING_CAPTURE;
        for (float v : pending.matrices) pending.finite &= std::isfinite(v);
        for (double v : pending.origin) pending.finite &= std::isfinite(v);
        if (pending.overflow || (captures && captured.overflow)) changes |= BATCH_LIMIT;
        if (!pending.finite || (captures && !captured.finite)) changes |= NONFINITE;
        for (std::size_t i = 0; i < changeCounts.size(); ++i)
            changeCounts[i] += (changes & (1u << i)) != 0;
        observedUnchanged = changes == 0;
        unchangedObservations += observedUnchanged;
        ++captures; frame = currentFrame; captured = std::move(pending); prepared = false;
        return true;
    }
};
}
#endif
