#pragma once

// A day course at night (docs/MODDING.md "Night and day"): ours, a mod course's [light] section with a list of what its
// scenery's pictures are. The course file stays as it is; the models built from it are lit again: the daylight in the
// vertex colours goes down to `ambient`, signs, shop interiors and ceiling lights shine by themselves, windows of the
// building fronts are lit here and there, the glass panes lose the sky they show, and each street lamp lights the
// road and the walls around it (vertices are added there for it to show). All of it is worked out as the course
// loads: a night course costs a frame what the day's does.

#include "base/config.h"
#include "scene/model.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gt3r::gtm1 {
class AnimatedNodes;
}

namespace gt3r::course {

struct NightLook {
    std::array<float, 3> ambient{0.16f, 0.19f, 0.30f}; // what is left of the daylight
    std::array<float, 3> lamp{1.0f, 0.80f, 0.52f};     // the street lamps' colour
    float lamp_light = 1.0f;                           // how much light they give under them
    float lamp_reach = 26;                             // and how far (m)
    float glow = 1.0f;                                 // the signs' and interiors' brightness
    float windows = 0.4f;                              // the share of windows lit
    float headlamps = 0;                               // how much light the cars' headlamps throw on the road (0: GT3's own small pool)

    // What a picture is, by its texels' hash (picture_key): the list names those that are not plain surfaces.
    struct Rule {
        enum Kind { Glow, Interior, Windows, Glass, Panes, Day, Haze, Lamp } kind = Glow;
        float a = 1, b = 0; // Glow, Interior: a = brightness; Windows: a = darker than this share of white is a pane
                            // (below 0: the blue ones are); Glass: a = its alpha's share; Panes: windows drawn as glass
                            // before a dark room, lit or not; Day: a night course's tower block by day; Haze: its skyline;
                            // Lamp: a, b = the lamp's place (u, v)
    };
    std::unordered_map<u64, Rule> rules;

    // Signs put up along the road: a cell of `sign_picture` on both sides of a board, whose light falls around it.
    struct Sign {
        float pos[3] = {0, 0, 0}; // its middle
        float yaw = 0;            // the way it faces (degrees, 0 along +z, 90 along +x)
        float w = 1, h = 1;       // metres
        int cell = 0;
        int node = -1;            // the scenery node it stands with (drawn when that is)
        // What holds it, in metres (0: not that; none of them: it hangs in its place alone):
        float side = 0;           // arms to a wall beside it (to its right seen from its front, or -: its left)
        float back = 0;           // struts to a wall along the way it faces (-: behind it)
        float foot = 0;           // poles, from its middle down to the ground
    };
    struct Cell {
        float x = 0, y = 0, w = 0, h = 0; // texels
        float rgb[3] = {1, 1, 1};         // its light
    };
    // Floodlights put up along a road that has no lamps, on a mast or (0) under a roof.
    struct Flood {
        float pos[3] = {0, 0, 0}; // its head
        float rgb[3] = {1, 1, 1};
        float reach = 30;
        float mast = 0; // metres down to its foot
        float yaw = 0;  // the way it looks (degrees, as a sign's); under a roof: the way it lies
        float arm = 0.55f; // metres back to its mast or its wall; under a roof: up to that
        enum Style { Bank, Street, Wall } style = Bank; // two rows of lamps on a mast, a street lamp, two lamps on a wall
    };
    std::vector<Flood> floods;
    std::vector<Sign> signs;
    std::vector<Cell> cells;
    scene::Texture sign_picture;

    // Daylight over a night course: its street lamps are off.
    bool day() const { return std::max({ambient[0], ambient[1], ambient[2]}) > 1; }
    bool empty() const { return rules.empty(); }
};

// The key of a picture: its size and its texels (RGBA8).
u64 picture_key(const scene::Texture& t);

// [light] of a course INI and its list (`list`: the text of the file its `pictures` names; a line per picture:
// "<key in hex> glow [brightness]", "... interior [brightness]", "... windows <threshold>", "... glass [share]",
// "... panes", "... day", "... haze", "... lamp <u> <v>"; "cell <x> <y> <w> <h> <r> <g> <b>" a part of the signs' picture,
// "sign <x> <y> <z> <yaw> <w> <h> <cell> <node> [side back foot]"; "light <x> <y> <z> <r> <g> <b> <reach> <mast> [yaw arm style]";
// ';' starts a comment). Throws FormatError.
NightLook night_look(const IniDocument& ini, std::string_view list);
// The list's file ("" when the course has no [light]), and the signs' picture ("": none).
std::string night_list(const IniDocument& ini);
std::string night_signs(const IniDocument& ini);

// A light: a street lamp's head, or a sign (model space).
struct NightLamp {
    float pos[3] = {0, 0, 0};
    float rgb[3] = {1, 1, 1};
    float reach = 26;
    bool post = true; // a street lamp: light down from it, a glow at its head
    bool flood = false; // (a post) one the mod put up
};

// The lamps `m`'s pictures show (and those of the nodes left out of it), and the signs.
std::vector<NightLamp> night_lamps(const scene::Model& m, const NightLook& look, const std::vector<gtm1::AnimatedNodes>* animated = nullptr);
// A picture made for the night, and the one it was made from: both of one size.
struct NightPicture {
    int night = 0, day = 0;
};
// The name of the meshes with the floodlights: they have no node, so they are to be drawn apart from the scenery's lists.
inline constexpr const char* kNightMasts = "night_masts";
// Lights `m` (and the nodes left out of it) for the night. Its textures keep their places; others are added after them.
// `signs`: puts up the signs and the floodlights' masts too. `pictures`: receives the pictures it made, and every mesh keeps
// the colours it had by day (scene::Mesh::by_day), for a course that turns.
void apply_night(scene::Model& m, const NightLook& look, const std::vector<NightLamp>& lamps,
                 std::vector<gtm1::AnimatedNodes>* animated = nullptr, bool signs = false, std::vector<NightPicture>* pictures = nullptr);

} // namespace gt3r::course
