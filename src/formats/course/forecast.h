#pragma once

// A course whose weather changes while it is raced (docs/MODDING.md "Changing weather"): ours, a mod course's [forecast].
// It lists the rains there may be; each race draws one (draw_rain), which the race itself runs on (rules::Rainfall:
// sim/exact/race.h, the road's grip and the tires) and which its replay keeps. The course's file is a dry one; the clouds,
// the wet road's look and the rain are laid over it as they come.

#include "base/config.h"
#include "base/bytes.h"

#include <array>
#include <string>
#include <vector>

namespace gt3r::course {

struct CourseForecast {
    // Each: (share of the race, amount of rain) in thousandths, by share, straight between them. An empty one: a dry race.
    std::vector<std::vector<std::array<int, 2>>> rains;
    int vary = 0;            // each race the whole comes earlier or later by up to this share (thousandths)
    std::string sky;         // the course whose sky the clouds are ("": the sky stays)
    bool lightning = false;  // in the heavier rain
    float darkness = 0.18f;  // the share of light the clouds take
    bool any() const { return !rains.empty(); }
    bool operator==(const CourseForecast&) const = default;
};

// [forecast] of a course INI (none: any() false): "rain = 0.2:0, 0.3:0.8, ..." and as many more as "rain2" .. "rain9"
// ("dry": none), "vary", "sky", "lightning", "darkness". Throws FormatError.
CourseForecast course_forecast(const IniDocument& ini);
// The rain of one race, by its seed. Empty: it stays dry.
std::vector<std::array<int, 2>> draw_rain(const CourseForecast& f, u32 seed);

} // namespace gt3r::course
