/**
 * @file llposerlinkprotocol.h
 * Copyright (C) 2026 Prism Viewer contributors.
 * SPDX-License-Identifier: LGPL-2.1-only
 */
#ifndef LL_LLPOSERLINKPROTOCOL_H
#define LL_LLPOSERLINKPROTOCOL_H

#include <array>
#include <cmath>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
#include <string>

namespace LLPoserLinkProtocol
{
constexpr unsigned short PORT = 17635;
constexpr size_t MAX_LINE = 32768;
struct JointPose
{
    std::array<float, 4> rotation;
    // SL local position, not a rest offset; absent preserves avatar proportions.
    std::optional<std::array<float, 3>> position;
};
using Pose = std::map<std::string, JointPose>;

inline bool hello(const std::string& line, std::string& code, int& version)
{
    if (line.size() != 19 || line.compare(0, 11, "POSER-LINK ") != 0
        || (line[11] != '1' && line[11] != '2') || line[12] != ' ') return false;
    for (size_t i = 13; i < 19; ++i)
        if (line[i] < '0' || line[i] > '9') return false;
    code = line.substr(13);
    version = line[11] - '0';
    return true;
}

inline bool valid(const JointPose& pose)
{
    float norm = 0.f;
    for (float value : pose.rotation)
    {
        if (!std::isfinite(value)) return false;
        norm += value * value;
    }
    if (!std::isfinite(norm) || std::abs(norm - 1.f) > .001f) return false;
    if (pose.position)
        for (float value : *pose.position)
            if (!std::isfinite(value) || std::abs(value) > 5.f) return false;
    return true;
}

inline bool decodePose(const std::string& line, int version, Pose& pose)
{
    if ((version != 1 && version != 2) || line.size() > MAX_LINE) return false;
    std::istringstream stream(line);
    stream.imbue(std::locale::classic());
    std::string command;
    size_t count = 0;
    if (!(stream >> command >> count) || command != "POSE" || count == 0 || count > 160) return false;
    Pose parsed;
    for (size_t i = 0; i < count; ++i)
    {
        std::string name;
        JointPose joint;
        auto& q = joint.rotation;
        if (!(stream >> name >> q[0] >> q[1] >> q[2] >> q[3]) || name.size() > 48) return false;
        if (version == 2)
        {
            int positioned = 0;
            if (!(stream >> positioned) || (positioned != 0 && positioned != 1)) return false;
            if (positioned)
            {
                std::array<float, 3> p;
                if (!(stream >> p[0] >> p[1] >> p[2])) return false;
                joint.position = p;
            }
        }
        if (!valid(joint) || !parsed.emplace(name, joint).second) return false;
    }
    stream >> std::ws;
    if (!stream.eof()) return false;
    pose.swap(parsed);
    return true;
}
}

#endif
