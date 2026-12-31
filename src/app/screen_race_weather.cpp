// A course whose weather changes while it is raced (a mod course's [forecast], formats/course/forecast.h): the race has
// the rain, the wet road and the tires (sim/exact/race.h); here are the clouds, the falling rain, the road's reflection,
// the dimmed sun and the word to the player.

#include "app/screen_race_impl.h"

#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gt3r::race_screen {

// What the course's weather may need, loaded with the course (after its own weather and wet road: it takes their place).
void RaceScreen::load_road_weather(App& app, ByteSpan course, ByteSpan env, const course::NightLook* relit) {
    smoke_.set_spray(1);
    forecast_ = db_.course_forecast(courses_[size_t(course_sel_)].label);
    rain_now_ = wet_now_ = cloud_now_ = 0;
    road_weather_set_ = cloud_light_ = false;
    weather_told_ = 0;
    if (!forecast_.any() || !app.gpu() || !course_scene_) return;
    if (!forecast_.sky.empty())
        if (const std::optional<Bytes> file = app.vfs()->read(course_file_path(*app.vfs(), forecast_.sky))) course_scene_->load_clouds(*app.gpu(), *file, forecast_.sky);
    if (!wet_.active()) wet_.load_made(*app.gpu(), *app.vfs(), course, env, relit, &course_scene_->night_lamps(), true);
    wet_.set_wet(0, 0, 0);
    const bool by_night = !turning() && relit && !relit->day();
    cloud_light_ = !turning() && !by_night && sun_.params().has_env && !point_lights_.active();
    if (cloud_light_) change_day_ = change_night_ = sun_.params();
    if (weather_level_ != render::WeatherEffects::Off) {
        rain_.load(*app.gpu(), weather_level_ == render::WeatherEffects::Full ? race::Rain::kFull : race::Rain::kReduced);
        course::CourseWeather all;
        all.rain = 1, all.lightning = forecast_.lightning;
        weather_sound_.load(all);
    }
    LOG_INFO("Race: the weather changes here: %zu rains, clouds from %s, reflection %s", forecast_.rains.size(),
             forecast_.sky.empty() ? "none" : forecast_.sky.c_str(), wet_.active() ? "made" : "none");
}

void RaceScreen::update_road_weather() {
    if (!forecast_.any()) return;
    race::RaceField::RoadWeather w;
    if (const RaceField* f = exact_field()) w = f->road_weather();
    static const char* fixed = SDL_getenv("GT3R_RAIN"); // (screenshots: "<rain>,<wet>,<cloud>")
    if (fixed) {
        w.changes = true;
        float v[3] = {1, 1, 1};
        std::sscanf(fixed, "%f,%f,%f", v, v + 1, v + 2);
        w.rain = v[0], w.wet = v[1], w.cloud = v[2];
    }
    // The picture follows the race's weather, never by a jump but a run's start's or a replay's put elsewhere.
    const float dt = float(std::clamp(frame_dt_, 0.0, 0.1));
    const bool all = !road_weather_set_ || std::fabs(w.cloud - cloud_now_) > 0.35f || std::fabs(w.wet - wet_now_) > 0.35f;
    const auto to = [&](float& now, float then, float rate) { now = all ? then : now + std::clamp(then - now, -rate * dt, rate * dt); };
    to(rain_now_, w.rain, 0.20f), to(wet_now_, w.wet, 0.10f), to(cloud_now_, w.cloud, 0.06f);
    if (!road_weather_set_) wet_tires_told_ = w.wet_tires;
    road_weather_set_ = true;
    weather_.rain = rain_now_ < 0.01f ? 0 : rain_now_;
    weather_.darkness = forecast_.darkness * cloud_now_ * (turning() ? 1 - 0.6f * dusk_.night : 1.0f);
    weather_.lightning = forecast_.lightning && rain_now_ > 0.5f;
    smoke_.set_spray(std::clamp((wet_now_ - 0.15f) / 0.5f, 0.0f, 1.0f));
    if (course_scene_) {
        course_scene_->set_clouds(cloud_now_ * (turning() ? 1 - 0.35f * dusk_.night : 1.0f));
        // The road mirrors the sky it has now.
        const float *sky = course_scene_->sky_color(), *cloud = course_scene_->cloud_color();
        float rgb[3];
        for (size_t k = 0; k < 3; ++k) rgb[k] = (sky[k] + (cloud[k] - sky[k]) * cloud_now_) * (turning() ? 0.12f + 0.88f * std::min(dusk_.day[k], 1.0f) : 1.0f);
        // The first drops darken it, the water stands in its dips, then all over it. Once the rain is over the cars dry their
        // line (faster than it rains lightly), the dips keep theirs longest, and the damp stays when the last of it is gone.
        const auto ease = [](float x) { return x = std::clamp(x, 0.0f, 1.0f), x * x * (3 - 2 * x); };
        const float line = std::clamp(1 - 2.5f * rain_now_, 0.0f, 1.0f) * ease((0.86f - wet_now_) / 0.5f);
        wet_.set_wet(std::clamp((wet_now_ - 0.10f) / 0.72f, 0.0f, 1.0f), ease(wet_now_ / 0.36f), line, cloud_light_ || turning() ? rgb : nullptr);
    }
    if (replaying_ || paused_ || all) return;
    const auto tell = [&](int what, const char* text) {
        if (weather_told_ == what) return;
        weather_told_ = what;
        toast(text);
    };
    if (w.tire_rule && w.wet_tires != wet_tires_told_) {
        wet_tires_told_ = w.wet_tires;
        weather_told_ = 5;
        toast(w.wet_tires ? "Wet tires fitted" : "Dry tires fitted");
        return;
    }
    // (Not before the road itself says so.)
    if (w.tire_rule && w.change && (w.wet_tires ? w.wet < 0.25f : w.wet > 0.30f)) tell(w.wet_tires ? 4 : 3, w.wet_tires ? "The road is drying: dry tires are ready in the pits" : "The road is wet: wet tires are ready in the pits");
    else if (weather_told_ == 0 && w.cloud > 0.25f && w.rain <= 0) tell(1, "Dark clouds are coming in");
    else if (weather_told_ <= 1 && w.rain > 0.05f) tell(2, "It is starting to rain");
}

} // namespace gt3r::race_screen
