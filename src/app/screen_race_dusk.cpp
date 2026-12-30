// A course that turns from day to night while it is raced (formats/course/dusk.h, a mod course's [change]): how far the
// evening is, and the light it gives the course, the cars and the lamps.

#include "app/screen_race_impl.h"

#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace gt3r::race_screen {

// The share of the race run (a lap race's by the player's distance, a timed one's by its clock), or of the minutes the mod
// gives a run no race ends; from it, how far from day to night. A replay shows a moment as the race did.
float RaceScreen::dusk_target() const {
    static const char* fixed = SDL_getenv("GT3R_DUSK"); // (screenshots: 0 .. 1)
    if (fixed) return std::clamp(float(std::atof(fixed)), 0.0f, 1.0f);
    double share = race_time_ / (60.0 * double(std::max(change_.minutes, 0.1f)));
    if (field_ && time_limit_ > 0) share = race_time_ / time_limit_;
    else if (field_ && race_laps_ > 0 && track_ && track_->length() > 0)
        share = track_->race_distance() / (double(race_laps_) * double(track_->length()));
    return course::change_at(change_, share);
}

void RaceScreen::turn_course() {
    if (!light_moves() || !course_scene_) return;
    const float to = turning() ? dusk_target() : 0.0f;
    // On with it as the race goes on, never by a jump that would show; a run's start or a replay put elsewhere at once.
    const bool all = dusk_t_ < 0 || std::fabs(to - dusk_t_) > 0.05f;
    if (all) dusk_t_ = to;
    else {
        const float most = 0.03f * float(std::clamp(frame_dt_, 0.0, 0.1));
        dusk_t_ += std::clamp(to - dusk_t_, -most, most);
    }
    course::DuskMix m = course::dusk_mix(dusk_t_);
    // (Clouds: the sun behind them, and no red evening.)
    m.sun *= 1 - 0.92f * cloud_now_, m.glow *= 1 - cloud_now_;
    if (all || !(m == dusk_)) {
        dusk_ = m;
        const SunParams now = change_day_.turned(change_night_, m);
        sun_.set_params(now);
        sun_disc_.set_sun(now.direction(), m.sun);
        render::ItemLights own;
        now.course_lights(own);
        course_scene_->set_lights(own);
        if (turning()) point_lights_.set_level(m.night), lamps_.set_night_level(m.night);
        world_lamps_ready_ = false;
        std::array<float, 3> smoke{};
        for (size_t i = 0; i < 3; ++i) smoke[i] = std::min(1.0f, m.day[i] + 0.34f * m.night);
        smoke_.set_light(smoke);
    }
    course_scene_->set_dusk(m, change_day_.direction(), all);
}

} // namespace gt3r::race_screen
