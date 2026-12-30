#include "formats/course/dusk.h"

#include "base/bytes.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace gt3r::course {

CourseChange course_change(const IniDocument& ini) {
    CourseChange c;
    const IniDocument::Section* s = ini.find("change");
    if (!s) return c;
    const auto number = [](const std::string& key, const std::string& v, float lo, float hi) {
        char* end = nullptr;
        const float f = std::strtof(v.c_str(), &end);
        if (v.empty() || *end || !(f >= lo && f <= hi)) throw FormatError("[change] " + key + " is not '" + v + "'");
        return f;
    };
    for (const auto& [key, value] : s->entries) {
        if (key == "into") c.into = value;
        else if (key == "from") c.from = number(key, value, 0, 1);
        else if (key == "to") c.to = number(key, value, 0, 1);
        else if (key == "dawn_from") c.dawn_from = number(key, value, 0, 1);
        else if (key == "dawn_to") c.dawn_to = number(key, value, 0, 1);
        else if (key == "minutes") c.minutes = number(key, value, 0.1f, 1440);
        else throw FormatError("[change] has no key '" + key + "' (into, from, to, dawn_from, dawn_to, minutes)");
    }
    if (c.into.empty()) throw FormatError("[change] needs into = <the course it turns into>");
    if (!(c.from < c.to)) throw FormatError("[change] from is before to");
    if ((c.dawn_from <= 1) != (c.dawn_to <= 1)) throw FormatError("[change] dawn_from and dawn_to go together");
    if (c.dawn_from <= 1 && !(c.to <= c.dawn_from && c.dawn_from < c.dawn_to)) throw FormatError("[change] dawn_from is after to, and before dawn_to");
    return c;
}

float change_at(const CourseChange& c, double share) {
    const auto way = [&](float from, float to) { return std::clamp((share - double(from)) / double(to - from), 0.0, 1.0); };
    const double dusk = way(c.from, c.to), dawn = c.dawn_from <= 1 ? way(c.dawn_from, c.dawn_to) : 0.0;
    return float(dusk * (1 - dawn));
}

DuskMix dusk_mix(float t) {
    struct Key {
        float at, day[3], night, sun, height, glow;
    };
    // Afternoon, the low golden sun, sunset, dusk with the lamps coming on, the last blue light, night.
    static constexpr Key kKeys[] = {
        {0.00f, {1.00f, 1.00f, 1.00f}, 0.00f, 1.00f, 1.00f, 0.00f},
        {0.22f, {1.03f, 0.95f, 0.81f}, 0.00f, 1.00f, 0.55f, 0.18f},
        {0.40f, {1.08f, 0.84f, 0.62f}, 0.00f, 0.85f, 0.16f, 0.75f},
        {0.50f, {0.98f, 0.75f, 0.65f}, 0.24f, 0.30f, 0.00f, 1.00f},
        {0.60f, {0.54f, 0.48f, 0.56f}, 0.76f, 0.00f, -0.10f, 0.70f},
        {0.75f, {0.18f, 0.20f, 0.32f}, 0.90f, 0.00f, -0.20f, 0.25f},
        {1.00f, {0.00f, 0.00f, 0.00f}, 1.00f, 0.00f, -0.30f, 0.00f},
    };
    t = std::clamp(t, 0.0f, 1.0f);
    size_t i = 0;
    while (i + 2 < std::size(kKeys) && t > kKeys[i + 1].at) ++i;
    const Key &a = kKeys[i], &b = kKeys[i + 1];
    float k = (t - a.at) / (b.at - a.at);
    const auto mix = [&](float x, float y) { return x + (y - x) * k; };
    DuskMix m;
    for (size_t c = 0; c < 3; ++c) m.day[c] = mix(a.day[c], b.day[c]);
    m.night = mix(a.night, b.night), m.sun = mix(a.sun, b.sun), m.sun_height = mix(a.height, b.height), m.glow = mix(a.glow, b.glow);
    return m;
}

} // namespace gt3r::course
