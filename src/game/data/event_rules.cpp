#include "game/data/event_rules.h"

#include <algorithm>
#include <charconv>
#include <set>

namespace gt3r::rules {

void Rainfall::build() {
    rain.assign(kSteps + 1, 0), wet.assign(kSteps + 1, 0), line.assign(kSteps + 1, 0);
    if (points.empty()) return;
    // (The water in millionths, so that a step's share of it is a whole number of some size.)
    long long water = 0;
    for (int i = 0; i <= kSteps; ++i) {
        const int at = i * 1000; // in thousandths of a step's share: points' shares x kSteps
        int r = points.front()[1];
        for (size_t k = 0; k < points.size(); ++k) {
            const int s = points[k][0] * kSteps;
            if (at < s) break;
            r = points[k][1];
            if (k + 1 < points.size()) {
                const int e = points[k + 1][0] * kSteps;
                if (at < e) r += int((long long)(points[k + 1][1] - points[k][1]) * (at - s) / (e - s));
            }
        }
        rain[size_t(i)] = r;
        const long long to = r > 0 ? 300000 + 700LL * r : 0; // light rain leaves a damp road, never a flooded one
        if (i == 0) water = to;                              // (a race that starts in it starts on a wet road)
        else water += (to - water) / (to > water ? wets : dries);
        const int w = wet[size_t(i)] = int(water / 1000);
        // (None in a real rain, all of it once the road is down to a third or so; never quite dry before the rest is.)
        const long long lets = std::clamp(1000 - 5 * r / 2, 0, 1000), x = std::clamp((860 - w) * 2, 0, 1000);
        line[size_t(i)] = int(lets * (x * x * (3000 - 2 * x) / 1000000) / 1000 * 9 / 10);
    }
}

void Rainfall::pace(double seconds) {
    const double step = std::max(seconds, 1.0) / kSteps;
    wets = std::clamp(int(35 / step + 0.5), 24, 110), dries = std::clamp(int(100 / step + 0.5), 96, 300);
}

std::string Rainfall::write(const std::vector<std::array<int, 2>>& points) {
    std::string s;
    for (const auto& p : points) s += (s.empty() ? "" : " ") + std::to_string(p[0]) + ":" + std::to_string(p[1]);
    return s;
}

int wet_grip(Tires tires, int wet) {
    wet = std::clamp(wet, 0, 1000);
    if (tires == Tires::Any) return 1000 - wet / 5;
    if (tires == Tires::Wet) return wet < 300 ? 900 - wet / 15 : 880 - (wet - 300) * 6 / 70;
    return wet < 300 ? 1000 - wet / 2 : 850 - (wet - 300) * 25 / 70;
}

void Patch::apply(Driving& d) const {
    if (speed >= 0) d.speed = speed;
    if (braking >= 0) d.braking = braking;
    if (edge >= 0) d.edge = edge;
    if (kerbs >= 0) d.kerbs = kerbs;
    if (care >= 0) d.care = care;
}

bool Patch::empty() const { return speed < 0 && braking < 0 && edge < 0 && kerbs < 0 && care < 0; }

bool Sector::covers(int index, double station) const {
    if (car >= 0 && index != car) return false;
    if (start < end) return station >= start && station < end;
    return station >= start || station < end;
}

Driving Book::profile(int car, double station, int services) const {
    Driving out;
    driving.apply(out);
    if (car < 0 || car >= kCars) return out;
    const auto& c = cars[size_t(car)];
    c.driving.apply(out);
    if (c.change_at && services >= c.change_at) c.second.apply(out);
    for (const auto& sector : sectors)
        if (sector.covers(car, station)) sector.driving.apply(out);
    return out;
}

const std::string& Book::driver(int car, int services) const {
    const auto& c = cars.at(size_t(car));
    return c.change_at && services >= c.change_at ? c.relief : c.driver;
}

int Book::required(int car) const { return std::max(stops, cars.at(size_t(car)).change_at); }

bool Book::due(int car, int services, int lap, int laps) const {
    const int count = required(car);
    // Spread the stops over the race, with the last chance one lap before the finish.
    if (services >= count || laps < 2 || lap < 1 || lap >= laps) return false;
    return lap >= std::max(1, (services + 1) * laps / (count + 1));
}

void Book::write(IniDocument& out, const std::string& prefix) const {
    for (const auto& section : source.sections())
        for (const auto& [key, value] : section.entries) out.set(prefix + section.name, key, value);
}

namespace {
bool integer(std::string_view s, int lo, int hi, int& n) {
    const char* end = s.data() + s.size();
    auto [p, ec] = std::from_chars(s.data(), end, n);
    return ec == std::errc{} && p == end && n >= lo && n <= hi;
}

bool label(const std::string& s) {
    return !s.empty() && s.size() <= 64 &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
} // namespace

bool Rainfall::read(const std::string& s, std::vector<std::array<int, 2>>& points) {
    points.clear();
    size_t at = 0;
    while (at < s.size()) {
        const size_t end = std::min(s.find(' ', at), s.size()), colon = s.find(':', at);
        std::array<int, 2> p{};
        if (colon >= end || !integer(std::string_view(s).substr(at, colon - at), 0, 1000, p[0]) ||
            !integer(std::string_view(s).substr(colon + 1, end - colon - 1), 0, 1000, p[1]) ||
            (!points.empty() && p[0] <= points.back()[0]) || points.size() >= 32)
            return false;
        points.push_back(p);
        at = end + 1;
    }
    return !points.empty();
}

Options read(const IniDocument& ini, const std::string& prefix, std::string& error) {
    error.clear();
    std::shared_ptr<Book> b;
    for (const auto& section : ini.sections()) {
        if (!section.name.starts_with(prefix)) continue;
        const auto name = std::string_view(section.name).substr(prefix.size());
        if (name != "rules" && name != "weather" && !name.starts_with("car") && !name.starts_with("corner")) continue;
        if (!b) b = std::make_shared<Book>();
        auto fail = [&](const std::string& message) -> Options {
            error = "[" + section.name + "] " + message;
            return {};
        };
        Patch* patch = &b->driving;
        Competitor* car = nullptr;
        Sector* zone = nullptr;
        int n = 0;
        if (name.starts_with("car")) {
            if (!integer(name.substr(3), 1, Book::kCars, n) || name[3] == '0') return fail("Use car1 through car32.");
            car = &b->cars[size_t(n - 1)];
            patch = &car->driving;
        } else if (name.starts_with("corner")) {
            if (!integer(name.substr(6), 1, 256, n) || name[6] == '0') return fail("Use corner1 through corner256.");
            zone = &b->sectors.emplace_back();
            zone->number = n;
            patch = &zone->driving;
        }

        std::set<std::string> keys;
        for (const auto& [key, raw] : section.entries) {
            if (!keys.insert(key).second) return fail("Repeated key " + key);
            const auto end = raw.find_first_of("#;");
            const std::string value(trim(end != raw.npos && end && raw[end - 1] == ' ' ? std::string_view(raw).substr(0, end) : raw));
            bool ok = false;
            auto read_number = [&](int& v, int lo, int hi) {
                ok = integer(value, lo, hi, v);
                if (!ok) error = key + " must be an integer from " + std::to_string(lo) + " to " + std::to_string(hi);
            };
            auto read_name = [&](std::string& v) {
                ok = label(value);
                if (ok) v = value;
                else error = key + " needs a name of 1 to 64 bytes";
            };
            if (name == "rules" && key == "mandatory_stops") read_number(b->stops, 0, 8);
            else if (name == "rules" && key == "wet_tires") read_number(b->wet_tires, 0, 1);
            else if (name == "weather" && key == "rain") { // (what a race has drawn: its record's)
                ok = Rainfall::read(value, b->weather.points);
                if (ok) b->weather.build();
                else error = "rain needs shares and amounts in thousandths, as 220:0 300:800";
            } else if (name == "weather" && key == "wets") {
                read_number(b->weather.wets, 1, 1024);
                b->weather.build();
            } else if (name == "weather" && key == "line") {
                int on = 0;
                read_number(on, 0, 1);
                b->weather.line_grip = on != 0;
            } else if (name == "weather" && key == "dries") {
                read_number(b->weather.dries, 1, 1024);
                b->weather.build();
            } else if (name == "weather")
                return fail("Unknown key " + key);
            else if (name == "rules" && key == "missed_stop_s") read_number(b->missed_stop_s, 1, 3600);
            else if (name == "rules" && key == "off_track_s") read_number(b->off_track_s, 0, 300);
            else if (name == "rules" && key == "contact_s") read_number(b->contact_s, 0, 300);
            else if (name == "rules" && key == "refuel_dl_s") read_number(b->refuel_dl_s, 1, 255);
            else if (car && key == "ballast_kg") read_number(car->ballast_kg, 0, 200);
            else if (car && key == "penalty_s") read_number(car->penalty_s, 0, 3600);
            else if (car && key == "driver") read_name(car->driver);
            else if (car && key == "class") read_name(car->category);
            else if (car && key == "relief") read_name(car->relief);
            else if (car && key == "change_at") read_number(car->change_at, 1, 8);
            else if (zone && key == "from_m") read_number(zone->start, 0, 1000000);
            else if (zone && key == "to_m") read_number(zone->end, 0, 1000000);
            else if (zone && key == "car") {
                read_number(zone->car, 1, Book::kCars);
                if (ok) --zone->car;
            } else {
                auto part = std::string_view(key);
                Patch* p = patch;
                if (car && part.starts_with("relief_")) p = &car->second, part.remove_prefix(7);
                if (part == "speed_pct") read_number(p->speed, 50, 150);
                else if (part == "brake_pct") read_number(p->braking, 50, 150);
                else if (part == "edge_cm") read_number(p->edge, 0, 300);
                else if (part == "kerb_pct") read_number(p->kerbs, 0, 100);
                else if (part == "care_pct") read_number(p->care, 0, 200);
                else return fail("Unknown rule " + key);
            }
            if (!ok) return fail(error);
            b->source.set(name, key, value);
        }
        if (zone && (!keys.contains("from_m") || !keys.contains("to_m") || zone->start == zone->end || patch->empty()))
            return fail("A corner needs different from_m and to_m and at least one driving setting.");
        if (car && ((!car->relief.empty() || !car->second.empty() || car->change_at) &&
                    (car->driver.empty() || car->relief.empty() || !car->change_at)))
            return fail("A driver change needs driver, relief and change_at.");
    }
    if (!b || b->source.sections().empty()) return {};
    std::sort(b->sectors.begin(), b->sectors.end(), [](const auto& a, const auto& z) { return a.number < z.number; });
    return b;
}

void Steward::observe(const Book& book, int car, int now_ms, bool off_track, bool contact, bool service, bool finish) {
    if (finished) return;
    if (service && !servicing) ++stops;
    if (off_track && !off && !service) penalties += book.off_track_s;
    if (contact && !touching && now_ms >= contact_until_ms) {
        penalties += book.contact_s;
        contact_until_ms = now_ms + 1000;
    }
    servicing = service;
    off = off_track;
    touching = contact;
    if (finish) {
        penalties += std::max(0, book.required(car) - stops) * book.missed_stop_s;
        finished = true;
    }
    penalties = std::min(penalties, 86400);
}

int Steward::seconds(const Book& book, int car) const {
    return penalties + book.cars.at(size_t(car)).penalty_s;
}

} // namespace gt3r::rules
