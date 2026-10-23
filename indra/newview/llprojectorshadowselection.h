/**
 * Projector ownership policy, independent of render-target and receiver capacity.
 * Copyright (C) 2026 Prism Viewer contributors. SPDX-License-Identifier: LGPL-2.1-only
 */
#ifndef LL_LLPROJECTORSHADOWSELECTION_H
#define LL_LLPROJECTORSHADOWSELECTION_H

#include <algorithm>
#include <cassert>
#include <iterator>

namespace LLProjectorShadowSelection
{
template<class Slots, class Light>
bool hasOwner(const Slots& slots, Light light)
{
    return light && std::any_of(std::begin(slots), std::end(slots),
        [light](const auto& slot) { return slot.owner == light; });
}

template<class Slots, class Light>
bool hasPending(const Slots& slots, Light light)
{
    return light && std::any_of(std::begin(slots), std::end(slots),
        [light](const auto& slot) { return slot.pendingOwner == light; });
}

template<class Slots>
bool uniqueOwners(const Slots& slots)
{
    for (auto i = std::begin(slots); i != std::end(slots); ++i)
        if (i->owner)
            for (auto j = std::next(i); j != std::end(slots); ++j)
                if (i->owner == j->owner) return false;
    return true;
}

template<class Slots>
void advance(Slots& slots, float step)
{
    // Retire every expired owner before assigning vacancies, regardless of slot order.
    for (auto& slot : slots)
    {
        if (slot.owner && hasPending(slots, slot.owner))
            slot.fade = std::min(slot.fade + step, 1.f);
        else
        {
            slot.fade = std::max(slot.fade - step, 0.f);
            if (!slot.owner || slot.fade == 0.f)
            {
                slot.owner = nullptr;
                slot.content.owner = nullptr;
                slot.fade = 0.f;
            }
        }
    }
    for (auto& slot : slots)
        if (!slot.owner)
            for (const auto& nomination : slots)
                if (nomination.pendingOwner && !hasOwner(slots, nomination.pendingOwner))
                {
                    slot.owner = nomination.pendingOwner;
                    slot.content.owner = nullptr;
                    break;
                }
    assert(uniqueOwners(slots));
}
}
#endif
