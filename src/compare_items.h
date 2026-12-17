#pragma once
// Compare Items: pure rules (the window is in ui_compare_items.cpp). The user picks several tattoos, universals, skins or eyes in the
// inventory; each is shown on the avatar as a local composite (layer_composites.h) without wearing it. Bake avatar (or Keep &
// Close) wears the one shown, which is what sends it to the baking service.
#include "session_messages.h"
#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

namespace prism::compare {

enum class Kind { tattoo, skin, eyes, universal };
inline constexpr unsigned wearable_skin=1,wearable_eyes=3,wearable_tattoo=14,wearable_universal=16;
inline constexpr std::size_t min_items=2,max_items=25;

// An inventory item's kind, from whether it is a body part (else clothing) and its wearable type; none for anything else.
inline std::optional<Kind> kind_of(bool body_part,unsigned wearable) {
    if(body_part && wearable==wearable_skin)return Kind::skin;
    if(body_part && wearable==wearable_eyes)return Kind::eyes;
    if(!body_part && wearable==wearable_tattoo)return Kind::tattoo;
    if(!body_part && wearable==wearable_universal)return Kind::universal;
    return std::nullopt;
}
inline unsigned wearable_type(Kind kind) {return kind==Kind::skin ? wearable_skin : kind==Kind::eyes ? wearable_eyes : kind==Kind::universal ? wearable_universal : wearable_tattoo;}
// Only one can be worn: the worn one is then shown first in the list.
inline bool single(Kind kind) {return kind==Kind::skin || kind==Kind::eyes;}

// What to composite to show `asset` on an avatar that wears `worn` (innermost first within a type; items with `.asset` and
// `.type`): a skin or eyes replaces the worn one; a tattoo or universal goes on top after the compared ones that are worn
// (`alternatives`, the assets of everything being compared) have been taken off.
template<class Item>
std::vector<Item> candidate_set(std::vector<Item> worn,Kind kind,const session::Uuid& asset,const std::vector<session::Uuid>& alternatives) {
    const unsigned type=wearable_type(kind);
    std::erase_if(worn,[&](const Item& item){
        return item.type==type && (single(kind) || std::find(alternatives.begin(),alternatives.end(),item.asset)!=alternatives.end());
    });
    Item added{};added.asset=asset;added.type=type;
    worn.push_back(added);
    return worn;
}

}
