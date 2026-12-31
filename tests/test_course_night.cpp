// Courses lit for another time of day (formats/course/night.h, docs/MODDING.md "Night and day"): the list's lines, what
// each kind of picture becomes, and the New Season mod's three courses against the disc.

#include "formats/course/forecast.h"
#include "game/data/event_rules.h"
#include "test_framework.h"

#include "base/file.h"
#include "formats/course/course_model.h"
#include "formats/course/dusk.h"
#include "formats/course/night_mounts.h"
#include "track/track.h"
#include "formats/course/night.h"
#include "formats/model/gtm1.h"
#include "game/data/car_database.h"
#include "vfs/vfs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string_view>

using namespace gt3r;
using namespace gt3r::course;

namespace {

scene::Texture picture(const char* name, u32 w, u32 h, auto&& texel) {
    scene::Texture t;
    t.name = name, t.width = w, t.height = h;
    std::vector<u32> px;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) px.push_back(texel(x, y));
    t.rgba = std::move(px);
    return t;
}

// A 10 m square facing up at height y, in `texture`.
void square(scene::Mesh& m, float x, float y, float z, int texture, u32 color, u32 flags = scene::kUnlit) {
    const u32 base = u32(m.vertices.size());
    for (int k = 0; k < 4; ++k) {
        scene::Vertex v;
        v.pos[0] = x + float(k & 1) * 10, v.pos[1] = y, v.pos[2] = z + float(k >> 1) * 10;
        v.uv[0] = float(k & 1), v.uv[1] = float(k >> 1), v.color = color;
        m.vertices.push_back(v);
    }
    scene::Primitive p;
    p.texture = texture, p.flags = flags, p.first_index = u32(m.indices.size()), p.index_count = 6;
    for (const u32 i : {0u, 1u, 2u, 2u, 1u, 3u}) m.indices.push_back(base + i);
    m.primitives.push_back(p);
}

std::string hex(u64 k) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(k));
    return b;
}

float red(const scene::Mesh& m, const scene::Primitive& p) {
    float most = 0;
    for (u32 i = p.first_index; i < p.first_index + p.index_count; ++i)
        most = std::max(most, float(m.vertices[m.indices[i]].color & 0xFF) / (p.flags & scene::kVertexColor2x ? 128.0f : 255.0f));
    return most;
}

} // namespace

TEST(course_night_list) {
    const IniDocument ini = IniDocument::parse("[light]\npictures = a.txt\nsigns = s.png\nambient = 0.1, 0.2, 0.3\nwindows = 0.5\n");
    CHECK(night_list(ini) == "a.txt" && night_signs(ini) == "s.png");
    CHECK(night_list(IniDocument::parse("[course]\nname = A\n")).empty());
    const NightLook n = night_look(ini, "; a comment\n0123456789abcdef glow 0.8 ; a sign\n0000000000000001 windows 0.4\n"
                                        "0000000000000002 lamp 0.5 0.25\ncell 0 0 32 64 1 0 0\nsign 1 2 3 90 2 4 0 7\n\n");
    CHECK(n.rules.size() == 3 && n.signs.size() == 1 && n.cells.size() == 1);
    CHECK(n.rules.at(0x0123456789abcdefull).kind == NightLook::Rule::Glow && n.rules.at(2).b == 0.25f);
    CHECK(n.signs[0].node == 7 && n.signs[0].yaw == 90 && n.windows == 0.5f && n.ambient[2] == 0.3f && !n.day());
    CHECK(night_look(IniDocument::parse("[light]\npictures = a\nambient = 2, 2, 2\n"), "0000000000000001 day\n").day());
    auto throws = [](const char* text, const char* list) {
        try {
            const IniDocument i = IniDocument::parse(text);
            night_list(i);
            night_look(i, list);
        } catch (const FormatError&) {
            return true;
        }
        return false;
    };
    const char* good = "[light]\npictures = a\n";
    CHECK(!throws(good, "0000000000000001 glow\n"));
    for (const char* list : {"", "01 glow\n", "000000000000000g glow\n", "0000000000000001 shines\n", "0000000000000001 lamp 0.5\n", "0000000000000001 glow x\n",
                             "0000000000000001 glow\nsign 1 2 3\n", "0000000000000001 glow\nsign 1 2 3 0 1 1 0 0\n", "0000000000000001 glow\ncell 0 0 1 nan 1 1 1\n",
                             "0000000000000001 glow\nlight 1 2 3 1 1 1 30\n"})
        CHECK(throws(good, list));
    for (const char* text : {"[light]\n", "[light]\npictures = a\nmoon = 1\n", "[light]\npictures = a\nambient = 1, 2\n", "[light]\npictures = a\nwindows = 2\n"})
        CHECK(throws(text, "0000000000000001 glow\n"));
}

TEST(course_night_model) {
    scene::Model m;
    m.textures.push_back(picture("road", 4, 4, [](u32, u32) { return 0xFF808080u; }));
    m.textures.push_back(picture("sign", 4, 4, [](u32, u32) { return 0xFF2020F0u; }));
    m.textures.push_back(picture("front", 32, 32, [](u32 x, u32 y) { return x % 8 < 5 && y % 8 < 5 ? 0xFF201810u : 0xFFC0C0C0u; }));
    m.textures.push_back(picture("lamp", 4, 4, [](u32 x, u32) { return x < 2 ? 0xFFFFFFFFu : 0u; }));
    scene::Mesh me;
    square(me, 0, 0, 0, 0, 0xFFFFFFFFu);     // the road under the lamp
    square(me, 300, 0, 0, 0, 0xFFFFFFFFu);   // and away from it
    square(me, 300, 20, 0, 1, 0xFF808080u);  // a sign
    square(me, 300, 40, 0, 2, 0xFFFFFFFFu);  // a building's front
    square(me, 0, 8, 0, 3, 0xFFFFFFFFu);     // the lamp's head
    m.meshes.push_back(me);
    const std::string list = hex(picture_key(m.textures[1])) + " glow 1\n" + hex(picture_key(m.textures[2])) + " windows 0.4\n" +
                             hex(picture_key(m.textures[3])) + " lamp 0.5 0.5\n";
    const NightLook night = night_look(IniDocument::parse("[light]\npictures = a\nambient = 0.2, 0.2, 0.3\nwindows = 0.5\n"), list);
    const std::vector<NightLamp> lamps = night_lamps(m, night);
    CHECK(lamps.size() == 1);
    CHECK(std::fabs(lamps[0].pos[0] - 5.0f) < 0.01f);
    CHECK(std::fabs(lamps[0].pos[1] - 8.0f) < 0.01f);
    scene::Model dark = m;
    apply_night(dark, night, lamps);
    const scene::Mesh& d = dark.meshes[0];
    CHECK(d.primitives.size() == 5);
    for (const u32 i : d.indices) CHECK(i < d.vertices.size());
    CHECK(std::fabs(red(d, d.primitives[1]) - 0.2f) < 0.01f); // what is left of the day
    CHECK(red(d, d.primitives[0]) > 0.5f);          // the lamp's light under it
    CHECK(red(d, d.primitives[2]) > 0.95f);         // the sign shines
    CHECK(d.primitives[0].index_count > 6);         // (cut finer for the light to show)
    // The front is a picture of its own, some of its panes lit and some dark; the disc's pictures stay as they are.
    const int front = d.primitives[3].texture;
    CHECK(front >= 4 && size_t(front) < dark.textures.size());
    CHECK(picture_key(dark.textures[2]) == picture_key(m.textures[2]));
    int lit = 0, unlit = 0;
    for (u32 y = 2; y < 32; y += 8)
        for (u32 x = 2; x < 32; x += 8) (int(dark.textures[size_t(front)].rgba.vec()[y * 32 + x] & 0xFF) > 90 ? lit : unlit) += 1;
    CHECK(lit > 1 && unlit > 1);
    // A floodlight of the mod's: a lamp beside the course's, its mast drawn once, and the road away from the lamp lit.
    const NightLook masts = night_look(IniDocument::parse("[light]\npictures = a\nambient = 0.2, 0.2, 0.3\nheadlamps = 1.5\n"), list + "light 305 10 5 0.5 0.8 1 30 10\n");
    CHECK(masts.floods.size() == 1 && masts.headlamps == 1.5f);
    const std::vector<NightLamp> more = night_lamps(m, masts);
    CHECK(more.size() == 2 && more[1].flood && more[1].post && !more[0].flood);
    for (const bool signs : {false, true}) {
        scene::Model lit = m;
        apply_night(lit, masts, more, nullptr, signs);
        CHECK(lit.meshes.size() == (signs ? 2u : 1u));
        CHECK(red(lit.meshes[0], lit.meshes[0].primitives[1]) > 0.35f);
    }
    // Daylight over a night course: brighter than its pictures alone.
    const NightLook day = night_look(IniDocument::parse("[light]\npictures = a\nambient = 1.8, 1.8, 1.8\n"), list);
    scene::Model bright = m;
    apply_night(bright, day, {});
    CHECK(std::fabs(red(bright.meshes[0], bright.meshes[0].primitives[1]) - 1.8f) < 0.02f);
}

// What holds the lights: every kind of it, whole, near its light and down to the ground.
TEST(course_night_mounts) {
    const NightLook look = night_look(IniDocument::parse("[light]\npictures = a\n"),
                                      "0123456789abcdef glow 1\ncell 0 0 8 8 1 0.5 0.5\n"
                                      "light 0 12 0 1 1 1 39 12\n"                 // a mast, as the older lists have it
                                      "light 100 12 0 3 3 2 60 14 90 0.55 0\n"     // one looking along +x
                                      "light 200 9 0 1 0.8 0.5 30 9 0 1.5 1\n"     // a street lamp
                                      "light 300 9 0 1 0.8 0.5 30 9 0 0.4 2\n"     // on a wall
                                      "light 400 6 0 1 0.8 0.5 24 0 0 0.35 0\n"    // under a roof
                                      "sign 0 9 50 0 2 5 0 3\nsign 100 9 50 0 2 5 0 3 -1.5 0 0\nsign 200 9 50 0 6 3 0 3 0 -0.2 0\nsign 300 9 50 0 6 3 0 3 0 0 9\n");
    CHECK(look.floods.size() == 5 && look.signs.size() == 4 && look.floods[1].style == NightLook::Flood::Bank && look.floods[2].style == NightLook::Flood::Street);
    CHECK(look.signs[1].side == -1.5f && look.signs[2].back == -0.2f && look.signs[3].foot == 9);
    MountLight light;
    light.ambient = {0.2f, 0.2f, 0.3f}, light.by_day = true;
    light.lamps = [](const float*) { return std::array<float, 3>{1, 1, 1}; };
    const auto whole = [](const scene::Mesh& me, const float at[3], float down, float out) {
        CHECK(!me.vertices.empty() && me.by_day.size() == me.vertices.size() && me.indices.size() % 3 == 0);
        for (u32 i : me.indices) CHECK(i < me.vertices.size());
        float low = 1e9f;
        for (const scene::Vertex& v : me.vertices) {
            low = std::min(low, v.pos[1]);
            CHECK(std::fabs(v.pos[0] - at[0]) < out && std::fabs(v.pos[2] - at[2]) < out && v.pos[1] < at[1] + 4); // (false for a NaN)
        }
        CHECK(std::fabs(low - (at[1] - down)) < 1.0f);
    };
    for (const NightLook::Flood& q : look.floods) {
        scene::Mesh me;
        mount_flood(me, q, light);
        whole(me, q.pos, q.style == NightLook::Flood::Wall ? 0.4f : q.mast, 3);
    }
    const float rgb[3] = {1, 0.5f, 0.5f};
    for (const NightLook::Sign& q : look.signs) {
        scene::Mesh me;
        mount_sign(me, q, rgb, light);
        whole(me, q.pos, q.foot > 0 ? q.foot : q.h / 2, 4);
    }
    // A mount is given whole or not at all.
    for (const char* bad : {"0123456789abcdef glow 1\nlight 0 12 0 1 1 1 39 12 90\n", "0123456789abcdef glow 1\nlight 0 12 0 1 1 1 39 12 90 1\n"}) {
        bool threw = false;
        try {
            night_look(IniDocument::parse("[light]\npictures = a\n"), bad);
        } catch (const FormatError&) {
            threw = true;
        }
        CHECK(threw);
    }
}

// A course that turns from day to night ([change]): what the section takes, and the way through it.
TEST(course_forecast_section) {
    const auto read = [](const std::string& keys) { return course_forecast(IniDocument::parse("[forecast]\n" + keys)); };
    CHECK(!course_forecast(IniDocument::parse("[course]\nname = A\n")).any());
    const CourseForecast f = read("rain = 0.2:0, 0.3:0.8, 0.6:0\nrain2 = dry\nvary = 0.1\nsky = route5\nlightning = on\ndarkness = 0.2\n");
    CHECK(f.any() && f.rains.size() == 2 && f.rains[0].size() == 3 && f.rains[0][1][0] == 300 && f.rains[0][1][1] == 800 && f.rains[1].empty());
    CHECK(f.vary == 100 && f.sky == "route5" && f.lightning);
    for (const char* bad : {"vary = 0.1\n", "rain = 0.2\n", "rain = 0.4:0, 0.3:1\n", "rain = 0.2:2\n", "rain = wet\n", "rain = 0.2:1\nvary = 1\n", "rain = dry\nlightning = maybe\n", "rain = dry\nsnow = 1\n"}) {
        bool threw = false;
        try {
            read(bad);
        } catch (const FormatError&) {
            threw = true;
        }
        CHECK(threw);
    }
    // Every race draws one, the same again for its seed; its points still go up, and it goes through a race's record.
    int dry = 0;
    for (u32 seed = 0; seed < 400; ++seed) {
        const auto r = draw_rain(f, seed);
        CHECK(r == draw_rain(f, seed));
        dry += r.empty();
        for (size_t i = 1; i < r.size(); ++i) CHECK(r[i][0] > r[i - 1][0]);
        if (r.empty()) continue;
        CHECK(r[0][0] >= 100 && r[0][0] <= 300);
        std::vector<std::array<int, 2>> back;
        CHECK(rules::Rainfall::read(rules::Rainfall::write(r), back) && back == r);
    }
    CHECK(dry > 120 && dry < 280);
    // The water: none before the rain, up in it, slowly down after it; wet tires are the better ones in the middle.
    rules::Rainfall w;
    w.points = f.rains[0], w.build();
    CHECK(w.wet[100] == 0 && w.wet[512] > 500 && w.wet[640] > w.wet[800] && w.wet[800] > w.wet[1024] && w.wet[1024] < 100);
    // A short race's road takes more of it to dry than a long one's, and a race's record says how long.
    rules::Rainfall quick, slow;
    quick.pace(300), slow.pace(3000);
    CHECK(quick.wets > slow.wets && quick.dries > slow.dries && slow.dries == 96 && quick.dries <= 300);
    quick.points = w.points, quick.build();
    CHECK(quick.wet[1024] > w.wet[1024] && quick.wet[100] == 0);
    std::string why;
    const auto book = rules::read(IniDocument::parse("[weather]\nrain = 200:0 300:800 600:0\nwets = 50\ndries = 250\n"), "", why);
    CHECK(book && book->weather.wets == 50 && book->weather.dries == 250 && book->weather.wet[1024] > w.wet[1024]);
    const auto old = rules::read(IniDocument::parse("[weather]\nrain = 200:0 300:800 600:0\n"), "", why);
    CHECK(old && old->weather.wet == w.wet); // (a replay from before)
    using rules::Tires;
    CHECK(rules::wet_grip(Tires::Any, 0) == 1000 && rules::wet_grip(Tires::Any, 1000) == 800);
    CHECK(rules::wet_grip(Tires::Dry, 0) > rules::wet_grip(Tires::Wet, 0) && rules::wet_grip(Tires::Dry, 600) < rules::wet_grip(Tires::Wet, 600));
    for (int i = 1; i <= 1000; ++i)
        for (const Tires t : {Tires::Any, Tires::Dry, Tires::Wet}) CHECK(rules::wet_grip(t, i) <= rules::wet_grip(t, i - 1) && rules::wet_grip(t, i) >= 600);
}

TEST(course_change_section) {
    const auto change = [](const std::string& keys) { return course_change(IniDocument::parse("[change]\n" + keys)); };
    CHECK(!course_change(IniDocument::parse("[course]\nname = A\n")).any());
    const CourseChange c = change("into = n_a\nfrom = 0.2\nto = 0.6\nminutes = 12\n");
    CHECK(c.any() && c.into == "n_a" && c.minutes == 12);
    CHECK(change_at(c, 0) == 0 && change_at(c, 0.2) == 0 && std::fabs(change_at(c, 0.4) - 0.5f) < 1e-4f && std::fabs(change_at(c, 0.6) - 1.0f) < 1e-4f && change_at(c, 3) == 1);
    const CourseChange d = change("into = n_a\nfrom = 0.1\nto = 0.4\ndawn_from = 0.6\ndawn_to = 0.9\n");
    CHECK(change_at(d, 0.5) == 1 && std::fabs(change_at(d, 0.75) - 0.5f) < 1e-4f && change_at(d, 0.9) < 1e-4f && change_at(d, 1) == 0);
    for (const char* bad : {"from = 0.2\n", "into = a\nfrom = 0.8\nto = 0.2\n", "into = a\nfrom = x\n", "into = a\nto = 2\n", "into = a\nminutes = 0\n",
                            "into = a\ndawn_from = 0.9\n", "into = a\nto = 0.5\ndawn_from = 0.4\ndawn_to = 0.9\n", "into = a\nmoon = 1\n"}) {
        bool threw = false;
        try {
            change(bad);
        } catch (const FormatError&) {
            threw = true;
        }
        CHECK(threw);
    }
    // The light: all day, all night, and between them no step that would show.
    const DuskMix day = dusk_mix(0), night = dusk_mix(1);
    CHECK(day.day[0] == 1 && day.night == 0 && day.sun == 1 && night.day[2] == 0 && night.night == 1 && night.sun == 0);
    for (int i = 0; i < 1000; ++i) {
        const DuskMix a = dusk_mix(float(i) / 1000), b = dusk_mix(float(i + 1) / 1000);
        CHECK(std::fabs(a.night - b.night) < 0.01f && std::fabs(a.sun - b.sun) < 0.01f && std::fabs(a.glow - b.glow) < 0.01f);
        for (size_t k = 0; k < 3; ++k) CHECK(std::fabs(a.day[k] - b.day[k]) < 0.01f);
    }
}

// New Season's Tokyo by night and Special Stage Routes by day: they load, and their lists know the disc's pictures.
TEST(course_night_new_season) {
    Disc* disc = test::test_disc();
    if (!disc) SKIP("needs GT3R_DISC");
    const std::filesystem::path mods = test::temp_dir("course_night_mod") / "mods";
    std::filesystem::create_directories(mods);
    std::filesystem::copy(std::filesystem::path(GT3R_SOURCE_DIR) / "examples/mods/new_season", mods / "new_season", std::filesystem::copy_options::recursive);
    auto vfs = std::make_shared<Vfs>(&disc->volume());
    vfs->scan_mods(mods.generic_string(), nullptr);
    data::CarDatabase db;
    // (Without the list of the course files there are, every recipe is made and checked.)
    CHECK(db.load([vfs](const std::string& p) { return p == Vfs::kCourseFilesList ? std::nullopt : vfs->read(p); }));
    CHECK(!db.course_night("s_trialmt") && !db.course_night("akasaka"));
    // Every one is there, and the game's own load, which doesn't make the recipes of known courses, has the same ones.
    size_t inis = 0;
    for (const auto& e : std::filesystem::directory_iterator(mods / "new_season/courses")) inis += e.path().extension() == ".ini";
    CHECK(db.mod_courses().size() == inis);
    data::CarDatabase quick;
    CHECK(quick.load(*vfs));
    CHECK(quick.mod_courses().size() == inis);
    for (const data::ModCourse& c : db.mod_courses()) {
        CHECK(quick.mod_course(c.label));
        for (const data::Course& a : db.courses())
            for (const data::Course& b : quick.courses())
                if (a.label == c.label && b.label == c.label) CHECK(a.name == b.name && a.surface == b.surface);
    }
    for (const char* label : {"n_akasaka", "n_trialmt", "w_trialmt", "n_grandvalley", "n_deepforest", "n_apricot", "n_montecarlo", "d_route5", "d_route11", "nd_akasaka",
                              "n_midfield", "n_rome", "n_seattle", "n_laguna", "n_super", "n_smtnorth", "n_smtsouth", "n_tahitidirt", "n_tahitimaze", "w_midfield", "w_rome"}) {
        const auto look = db.course_night(label);
        CHECK(look != nullptr);
        if (!look) continue;
        CHECK(look->day() == (label[0] == 'd'));
        const std::optional<Bytes> file = vfs->read(course_file_path(*vfs, label));
        CHECK(file.has_value());
        if (!file) continue;
        CourseModelOptions o;
        o.backdrop = true;
        std::vector<gtm1::AnimatedNodes> moving;
        const scene::Model m = build_course_model(*file, o, label, nullptr, &moving);
        size_t known = 0;
        std::vector<u64> seen;
        for (const scene::Texture& t : m.textures) {
            const u64 k = picture_key(t);
            if (look->rules.count(k) && std::find(seen.begin(), seen.end(), k) == seen.end()) seen.push_back(k), ++known;
        }
        std::printf("  %s: %zu of %zu pictures of the list are the disc's, %zu signs\n", label, known, look->rules.size(), look->signs.size());
        CHECK(known * 10 >= look->rules.size() * 9);
        // A course that turns into it: both lights over the same scenery.
        CHECK(!db.course_change(label).any());
        if (label[0] == 'n' && label[1] == '_' && std::string_view(label) != "n_akasaka") {
            const CourseChange change = db.course_change("c_" + std::string(label + 2));
            CHECK(change.into == label);
            CHECK(!db.course_night("c_" + std::string(label + 2)));
        }
        CHECK((std::string_view(label).ends_with("akasaka") || label[0] == 'd') == look->floods.empty());
        // No mast and no sign's pole stands where a car can drive: the road, its run-off, the pit lane (nor under a gantry there).
        {
            const auto track = track::Track::from_course_file(*file, label);
            size_t feet = 0;
            const auto stands = [&](float x, float y, float z) {
                const sim::SurfaceHit h = track->probe(x, z, y);
                CHECK(!h.hit || y - h.height > 40);
                ++feet;
            };
            for (const NightLook::Flood& q : look->floods) {
                const float a = q.yaw / 57.29578f;
                if (q.mast > 0 && q.style != NightLook::Flood::Wall) stands(q.pos[0] - std::sin(a) * q.arm, q.pos[1], q.pos[2] - std::cos(a) * q.arm);
            }
            for (const NightLook::Sign& q : look->signs) {
                CHECK(q.side != 0 || q.back != 0 || q.foot > q.h / 2); // each one is held by something
                if (q.foot > 0) stands(q.pos[0], q.pos[1], q.pos[2]);
            }
            std::printf("  %s: %zu feet\n", label, feet);
        }
        if (std::string_view(label) != "n_akasaka") continue;
        // Some of its street lamps stand in the nodes whose flags and crowds move: those are lit like the others.
        CHECK(night_lamps(m, *look).size() > 200);
        CHECK(night_lamps(m, *look, &moving).size() > night_lamps(m, *look).size() + 40);
        CourseModelOptions dark = o;
        dark.night = look.get();
        std::vector<gtm1::AnimatedNodes> lit;
        const scene::Model n = build_course_model(*file, dark, label, nullptr, &lit);
        CHECK(lit.size() == moving.size());
        int darker = 0, brighter = 0;
        for (size_t i = 0; i < std::min(lit.size(), moving.size()); ++i) {
            const std::vector<scene::Mesh> was = moving[i].meshes(), is = lit[i].meshes();
            CHECK(was.size() == is.size());
            for (size_t k = 0; k < std::min(was.size(), is.size()); ++k) {
                // The same place: its bounds are the ones it had.
                for (int axis = 0; axis < 3; ++axis) {
                    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
                    for (const scene::Vertex& v : was[k].vertices) lo[0] = std::min(lo[0], v.pos[axis]), hi[0] = std::max(hi[0], v.pos[axis]);
                    for (const scene::Vertex& v : is[k].vertices) lo[1] = std::min(lo[1], v.pos[axis]), hi[1] = std::max(hi[1], v.pos[axis]);
                    CHECK(std::fabs(lo[0] - lo[1]) < 0.02f && std::fabs(hi[0] - hi[1]) < 0.02f);
                }
                for (const u32 at : is[k].indices) CHECK(at < is[k].vertices.size());
                for (const scene::Vertex& v : is[k].vertices) ((v.color & 0xFF) < 0x48 ? darker : brighter) += 1;
            }
        }
        CHECK(darker > 100 && brighter > 100);
    }
}
