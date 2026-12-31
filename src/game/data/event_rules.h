#pragma once

#include "base/config.h"
#include "game/data/driver_profile.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace gt3r::rules {

// All indices below are zero based. Files and the public HUD use one-based entry IDs.
struct Patch {
    int speed = -1, braking = -1, edge = -1, kerbs = -1, care = -1;
    void apply(Driving& d) const;
    bool empty() const;
};
struct Competitor {
    int ballast_kg = 0, penalty_s = 0, change_at = 0;
    std::string driver, relief, category;
    Patch driving, second;
};
struct Sector {
    int number = 0, car = -1, start = 0, end = 0;
    Patch driving;
    bool covers(int index, double station) const;
};

// The rain of a race whose weather changes (a mod course's [forecast], formats/course/course_weather.h), over the share
// of the race that is run. Whole thousandths, so that every machine that steps the race again has the same road.
struct Rainfall {
    static constexpr int kSteps = 1024;
    // The rain as drawn for this race: (share, amount) in thousandths, by share; straight between them.
    std::vector<std::array<int, 2>> points;
    std::vector<int> rain, wet; // by step (kSteps + 1): the rain, and the water it leaves on the road
    // By step: how much of that water the cars have taken off the line they drive (thousandths), once the rain lets up.
    std::vector<int> line;
    // Whether the tires feel it (`line = 1`: not in the records of the first races with rain).
    bool line_grip = false;
    // The water under a tire with `near` thousandths of the dried line's middle.
    int water_at(int step, int near) const { return int((long long)(wet[size_t(step)]) * (1000000 - (long long)(line_grip ? line[size_t(step)] : 0) * near) / 1000000); }
    bool any() const { return !points.empty(); }
    // The points' tables: the road wets in about a thirtieth of the race and dries in about a tenth.
    void build();
    // How many steps the road takes to be some two thirds of the way wet in the rain, and dry after it: as in the first
    // races with rain, unless their record says otherwise (`pace`: a short race's road takes more of it).
    int wets = 32, dries = 96;
    void pace(double seconds); // a race about that long: half a minute, and one and a half or more
    static std::string write(const std::vector<std::array<int, 2>>& points); // "220:0 300:800 ..."
    static bool read(const std::string& s, std::vector<std::array<int, 2>>& points);
};
// Grip on a sealed road with `wet` thousandths of water, in thousandths of the dry road's on GT3's dry tires.
enum class Tires { Any, Dry, Wet };
int wet_grip(Tires tires, int wet);

struct Book {
    static constexpr int kCars = 32;
    int stops = 0, missed_stop_s = 60, off_track_s = 0, contact_s = 0, refuel_dl_s = 0;
    // With a changing weather: dry tires lose much of their grip on a wet road and the pits fit wet ones (0: every tire
    // loses the fifth GT3's wet roads take).
    int wet_tires = 0;
    Rainfall weather;
    Patch driving;
    std::array<Competitor, kCars> cars;
    std::vector<Sector> sectors;
    // Canonical section names without the race number. Used by the event editor and
    // race records, so an already-started race never consults a changing mod folder.
    IniDocument source;
    Driving profile(int car, double station, int services) const;
    const std::string& driver(int car, int services) const;
    int required(int car) const;
    bool due(int car, int services, int lap, int laps) const;
    void write(IniDocument& out, const std::string& prefix) const;
};
using Options = std::shared_ptr<const Book>;

// No matching keys gives an empty pointer and no error. Recognized but malformed rules
// reject the event with a precise diagnostic instead of quietly applying only some of it.
Options read(const IniDocument& ini, const std::string& prefix, std::string& error);

// Per-entry state, stepped by the simulation even when no HUD is installed. Repeated
// contact over several steps is one incident. All time additions are whole seconds.
struct Steward {
    int stops = 0, penalties = 0;
    bool off = false, touching = false, finished = false, servicing = false;
    int contact_until_ms = -1;
    void observe(const Book& book, int car, int now_ms, bool off_track, bool contact, bool service, bool finish);
    int seconds(const Book& book, int car) const;
};

} // namespace gt3r::rules
