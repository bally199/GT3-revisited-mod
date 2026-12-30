#pragma once

// What holds the lights a mod puts up (night.h): the floodlights' masts, street lamps' arms, brackets on walls, fittings
// under roofs; the signs' cases, arms, struts and poles. Plain steel, lit where it stands as the scenery is.

#include "formats/course/night.h"

#include <functional>

namespace gt3r::course {

struct MountLight {
    std::array<float, 3> ambient{};                              // the night's
    std::function<std::array<float, 3>(const float[3])> lamps;   // and the lamps' at a place
    bool by_day = false;                                         // the meshes keep their colours by day (scene::Mesh::by_day)
};

// The floodlights with what they hang on (untextured triangles; the caller adds the primitive).
void mount_flood(scene::Mesh& me, const NightLook::Flood& q, const MountLight& light);
// A sign's case and what holds it; `rgb`: the sign's own light. The boards stand kSignDepth out from its middle.
constexpr float kSignDepth = 0.15f;
void mount_sign(scene::Mesh& me, const NightLook::Sign& q, const float rgb[3], const MountLight& light);

} // namespace gt3r::course
