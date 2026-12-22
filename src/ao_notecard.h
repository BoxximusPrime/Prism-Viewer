/** @file ao_notecard.h
 * @brief ZHAO-II/Firestorm AO notecard text interchange.
 * Copyright (c) 2026 Boxxy Viewer contributors. LGPL-2.1-or-later.
 */
#ifndef PRISM_AO_NOTECARD_H
#define PRISM_AO_NOTECARD_H

#include <array>
#include <string>
#include <vector>

namespace prism::ao::notecard
{
constexpr size_t STATE_COUNT = 26;
// The last state is no movement: Firestorm's "Always" plays beside whichever state the avatar is in.
constexpr size_t ALWAYS = 25;
extern const std::array<std::string, STATE_COUNT> STATE_NAMES;
// Per state, its steps in order; the names in one step play together ("a,b" in the card).
using Animations = std::array<std::vector<std::vector<std::string>>, STATE_COUNT>;

// Accepts standard ZHAO-II names and the Oracul aliases supported by Firestorm.
int stateIndex(std::string name);
bool parse(const std::string& text, Animations& result, std::string& error);
bool serialize(const Animations& animations, std::string& text, std::string& error);
}

#endif
