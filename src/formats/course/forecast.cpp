#include "formats/course/forecast.h"

#include "base/bytes.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace gt3r::course {

namespace {

float number(const std::string& key, const std::string& v, float lo, float hi) {
    char* end = nullptr;
    const float f = std::strtof(v.c_str(), &end);
    if (v.empty() || *end || !(f >= lo && f <= hi)) throw FormatError("[forecast] " + key + " is not '" + v + "'");
    return f;
}

std::vector<std::array<int, 2>> rain(const std::string& key, const std::string& value) {
    std::vector<std::array<int, 2>> out;
    if (to_lower(value) == "dry") return out;
    size_t at = 0;
    while (at <= value.size()) {
        const size_t end = std::min(value.find(',', at), value.size());
        const std::string part(trim(std::string_view(value).substr(at, end - at)));
        const size_t colon = part.find(':');
        if (colon == part.npos) throw FormatError("[forecast] " + key + " is a list of share:amount, not '" + part + "'");
        const auto thousandths = [&](const std::string& v) { return int(std::lround(number(key, std::string(trim(v)), 0, 1) * 1000)); };
        const std::array<int, 2> p{thousandths(part.substr(0, colon)), thousandths(part.substr(colon + 1))};
        if (!out.empty() && p[0] <= out.back()[0]) throw FormatError("[forecast] " + key + ": the shares go up");
        out.push_back(p);
        at = end + 1;
    }
    if (out.size() > 16) throw FormatError("[forecast] " + key + ": at most 16 points");
    return out;
}

} // namespace

CourseForecast course_forecast(const IniDocument& ini) {
    CourseForecast f;
    const IniDocument::Section* s = ini.find("forecast");
    if (!s) return f;
    for (const auto& [key, value] : s->entries) {
        if (key == "rain" || (key.size() == 5 && key.starts_with("rain") && key[4] >= '2' && key[4] <= '9')) f.rains.push_back(rain(key, value));
        else if (key == "vary") f.vary = int(std::lround(number(key, value, 0, 0.3f) * 1000));
        else if (key == "sky") f.sky = value;
        else if (key == "darkness") f.darkness = number(key, value, 0, 1);
        else if (key == "lightning") {
            const std::string v = to_lower(value);
            if (v != "on" && v != "off") throw FormatError("[forecast] lightning is on or off, not '" + value + "'");
            f.lightning = v == "on";
        } else throw FormatError("[forecast] has no key '" + key + "' (rain, rain2 .. rain9, vary, sky, lightning, darkness)");
    }
    if (f.rains.empty()) throw FormatError("[forecast] needs a rain");
    return f;
}

std::vector<std::array<int, 2>> draw_rain(const CourseForecast& f, u32 seed) {
    if (f.rains.empty()) return {};
    const auto next = [&] { // (a small generator of its own: the race's draws stay as they are)
        seed += 0x9E3779B9u;
        u32 z = seed;
        z = (z ^ (z >> 16)) * 0x85EBCA6Bu, z = (z ^ (z >> 13)) * 0xC2B2AE35u;
        return z ^ (z >> 16);
    };
    std::vector<std::array<int, 2>> out = f.rains[next() % f.rains.size()];
    const int by = f.vary ? int(next() % u32(2 * f.vary + 1)) - f.vary : 0;
    if (by == 0 || out.empty()) return out;
    for (auto& p : out) p[0] = std::clamp(p[0] + by, 0, 1000);
    // (Points moved onto each other at an end: the inner one of them stands.)
    std::vector<std::array<int, 2>> kept;
    for (const auto& p : out) {
        if (!kept.empty() && p[0] == kept.back()[0]) {
            if (p[0] == 0) kept.back() = p;
            continue;
        }
        kept.push_back(p);
    }
    return kept;
}

} // namespace gt3r::course
