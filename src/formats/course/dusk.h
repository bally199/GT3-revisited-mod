#pragma once

// A course that turns from day to night while it is raced (docs/MODDING.md "Day into night"): ours, a mod course's
// [change] section, which names the course that is the same place by night. Both are lit as the course loads
// (formats/course/night.h) and drawn as one, whose colours are mixed as the race goes on.

#include "base/config.h"

#include <array>
#include <string>

namespace gt3r::course {

struct CourseChange {
    std::string into;            // the course it turns into, by its label ("": it stays as it is)
    float from = 0.15f, to = 0.8f; // the shares of the race at which it starts to and has turned
    float dawn_from = 2, dawn_to = 2; // the shares at which it starts to turn back and is day again (over 1: it does not)
    float minutes = 20;          // how long the whole takes where no race ends it (free runs, time trials)
    bool any() const { return !into.empty(); }
};
// [change] of a course INI. Throws FormatError.
CourseChange course_change(const IniDocument& ini);
// How far from day (0) to night (1) it is at a share of the race.
float change_at(const CourseChange& c, double share);

// The light at a moment of it.
struct DuskMix {
    std::array<float, 3> day{1, 1, 1}; // what is left of the daylight, and its colour
    float night = 0;                   // how far the night's light is there (its lamps on), 0 .. 1
    float sun = 1;                     // the sun's own strength (0 once it is down)
    float sun_height = 1;              // its height over the horizon, of that at the start (below 0: under it)
    float glow = 0;                    // the evening red low in the sky, 0 .. 1
    bool operator==(const DuskMix&) const = default;
};
// `t`: 0 day .. 1 night.
DuskMix dusk_mix(float t);

} // namespace gt3r::course
