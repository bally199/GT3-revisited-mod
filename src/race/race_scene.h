#pragma once

// GPU-side scene of a race or a replay: the course (scenery, the licence course line, distant backdrop,
// camera-centred sky domes) and each car (body LODs plus four separately transformed wheels).

#include "formats/course/dusk.h"
#include "formats/course/visibility.h"
#include "formats/model/brake_model.h"
#include "formats/model/car_model.h"
#include "race/clut_animations.h"
#include "race/driver_seat.h"
#include "race/hood_camera.h"
#include "formats/course/night.h"
#include "race/occluder.h"
#include "race/procedural_cameras.h"
#include "race/scenery_fade.h"
#include "scene/model.h"
#include "render/gpu_model.h"
#include "race/lamp_glows.h"
#include "render/view3d.h"
#include "race/wheel_fx.h"
#include "sim/sim_types.h"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gt3r::race {

struct CourseStats {
    size_t meshes = 0, triangles = 0;
};

class CourseScene {
public:
    // GT3 draws the backdrop (slot 22) with Scale(0.01) x view: its depth and fog distance are a
    // hundredth of the true ones, so its far plane lies 100 times as far as the scenery's.
    static constexpr float kBackdropScale = 0.01f;

    // Builds the models from a decompressed course file.
    // `sheen`: draw the road sheen passes (gtm1::Options::road_sheen).
    // `night`: a day course lit for the night (formats/course/night.h), null: as it is.
    // `by_night`: with `night`, the file of the course this one turns into (formats/course/dusk.h), whose skies it has too;
    // it starts by day, and set_dusk turns it.
    CourseScene(render::GpuContext& ctx, ByteSpan course_file, const std::string& name, bool sheen = true,
                const course::NightLook* night = nullptr, ByteSpan by_night = {});
    // Turns it to the light `m` (once per drawn frame, before upload_animations). It goes over the vertices a few thousand
    // at a time and the pictures one by one, round and round, so that no frame pays for more; `all`: everything now (a run's
    // start, a replay put somewhere else). `sun`: towards the sun, whose side of the sky has the evening's red.
    void set_dusk(const course::DuskMix& m, const render::Vec3& sun, bool all);
    bool turns() const { return !turning_.empty(); }
    // The night's street lamps (none by day).
    // Ours, a changing weather's clouds (formats/course/forecast.h): the sky of another course's file laid over this one's,
    // `share` of it (0..1).
    void load_clouds(render::GpuContext& ctx, ByteSpan course, const std::string& name);
    void set_clouds(float share) { clouds_ = share; }
    const float* cloud_color() const { return cloud_rgb_; } // their mean
    const std::vector<course::NightLamp>& night_lamps() const { return night_lamps_; }

    // Appends draw items for a camera at `eye`: sky, backdrop, scenery and, on courses that
    // have one, the licence course line right after the scenery. The game draws that line in
    // every view of the course: live runs, demonstrations and replays in any replay mode
    // (course.md "Course line"). The scenery: the nodes of `view`'s visibility list for `eye`
    // (visible_nodes), or with `fade` its nodes drawn whole and, translucent, those fading in
    // or out (SceneryFade, updated with that list). Mirror and SplitMirror: the rear-view
    // mirror's pass (GT3 draws the low-resolution sky, slot 24, then slot 1: no backdrop).
    void add_items(std::vector<render::DrawItem>& items, const render::Vec3& eye,
                   course::SceneryView view = course::SceneryView::Main, const SceneryFade* fade = nullptr) const;
    // The scenery nodes `view` draws from `eye`, in GT3's order (its slot 1 nodes and their
    // billboards): the visibility list of the view point nearest `eye`. Null: every node (no
    // list). Valid while the scene lives.
    const std::vector<u16>* visible_nodes(const render::Vec3& eye, course::SceneryView view) const {
        return vis_[size_t(view)].visible(eye.x, eye.y, eye.z);
    }
    const CourseStats& stats() const { return stats_; }
    // Fog/clear colour picked from the sky (average horizon colour).
    const float* horizon_color() const { return horizon_; }
    // Reflection environment stand-ins: sky textures' upper halves, scenery below the horizon.
    const float* sky_color() const { return sky_rgb_; }
    const float* ground_color() const { return ground_; }
    // The car reflection map's scene (GT3): the slot 23 sky dome centred on `eye`, rotated by
    // `sky_rotation` (RotY(Env0 +0x28) RotX(Env0 +0x48)), then the slot 5 scenery, which is
    // much darker than the drawn scenery and made for reflections: the nodes of slot 6's list
    // for `eye` (the map's camera). False when the course has none.
    bool add_env_items(std::vector<render::DrawItem>& items, const render::Vec3& eye,
                       const render::Mat4& sky_rotation) const;
    // Opaque scenery and backdrop triangles for ray tests (the sun glare's and the lamp glows'
    // visibility), the moving nodes included in their start pose.
    const Occluder& occluder() const { return occluder_; }
    // The lights of the course's own lit packets (Env0 scene lights: SunParams::course_lights),
    // given to every course item; none = the draw options' lights.
    void set_lights(const render::ItemLights& lights) { lights_ = lights, has_lights_ = true; }

    // The course's animations: the CLUT animations of the scenery, backdrop and slot 5 texture
    // sets (flashing lights, the start-signal lights) and the nodes the +0x3C animators move
    // (flags, spinning parts, flip-book crowds and screens; gtm1::AnimatedNodes), as the game
    // plays them. A run's start: back to their start, then the start signal for a countdown of
    // `countdown` seconds (0 without one).
    void restart_animations(float countdown);
    // Advances them (seconds of race steps: 1/60 each; not while paused).
    void animate(float seconds);
    // Uploads what changed since the last call (once per drawn frame).
    void upload_animations();
    // Within about `budget_ms` for the recoloured textures (ClutAnimations::upload_drawn); returns how many.
    // The moving nodes no view drew lately are built again only every few frames.
    int upload_animations(double budget_ms);
    // The last upload's moving nodes: the milliseconds they took and how many were built again.
    double moving_ms() const { return moving_ms_; }
    int moving_built() const { return moving_built_; }
    // Their state (ours: photo mode draws them at other times, then puts this back).
    struct AnimationState {
        std::vector<ClutPlayer> cluts;
        std::vector<gtm1::AnimatedNodes::State> nodes;
    };
    AnimationState animation_state() const;
    void set_animation_state(const AnimationState& s);

private:
    // Moving nodes, rebuilt as they move into a model sharing `textures`' textures.
    struct Moving {
        std::vector<gtm1::AnimatedNodes> nodes;
        // Each node as last built (the model's meshes, in this order).
        struct Built {
            size_t set = 0, node = 0; // nodes[set], its node number `node`
            bool made = false;
            std::vector<gtm1::Draw> draws; // what it was built from
            scene::Mesh mesh;
            render::GpuModel::MeshPiece piece;
        };
        std::vector<Built> built;
        std::vector<const render::GpuModel::MeshPiece*> pieces;
        bool resend = false; // the last upload failed
        std::unique_ptr<render::GpuModel> gpu;
    };
    void set_moving(Moving& m, render::GpuContext& ctx, const render::GpuModel* textures,
                    std::vector<gtm1::AnimatedNodes>&& nodes);

    ClutAnimations cluts_;
    // The moving nodes where they stand now; without `all`, those out of every view only in turn.
    void upload_moving(bool all);
    Moving scenery_moving_, backdrop_moving_;
    bool moving_changed_ = true;
    bool moving_all_ = true; // the next upload builds every node: they were put somewhere else, not moved on
    u32 moving_turn_ = 0;
    double moving_ms_ = 0;
    int moving_built_ = 0;
    bool frame_alpha_ = false; // the scenery draws with the PS2's frame alpha (sheen masks)
    Occluder occluder_;
    std::vector<course::NightLamp> night_lamps_;
    std::unique_ptr<render::GpuModel> fittings_; // the floodlights a mod put up (course/night.h), on their masts
    std::unique_ptr<render::GpuModel> scenery_, line_, backdrop_, sky_, sky_low_;
    CourseStats stats_;
    float horizon_[3] = {0.62f, 0.70f, 0.80f};
    float sky_rgb_[3] = {0.35f, 0.55f, 0.85f};
    std::unique_ptr<render::GpuModel> env_scenery_, env_sky_; // slots 5 and 23
    // A course that turns from day to night (set_dusk).
    struct Turning { // a model whose vertices have two colours
        render::GpuModel* model = nullptr;
        std::vector<u32> day, night;
    };
    struct TurningPicture {
        render::GpuModel* model = nullptr;
        size_t index = 0;
        scene::Texels day, night;
        float at = 0; // how far it was turned last
    };
    struct TurningSky { // a sky dome: its own by day, the night's over it
        render::GpuModel* model = nullptr;
        std::vector<scene::Vertex> day;
    };
    void add_turning(render::GpuModel* gpu);
    static void start_by_day(scene::Model& m, const std::vector<course::NightPicture>& pictures, Turning& t, std::vector<TurningPicture>& p);
    std::vector<Turning> turning_;
    std::vector<TurningPicture> turning_pictures_;
    std::vector<TurningSky> turning_skies_;
    std::unique_ptr<render::GpuModel> cloud_sky_;
    float clouds_ = 0, cloud_rgb_[3] = {0.4f, 0.42f, 0.45f};
    std::unique_ptr<render::GpuModel> night_sky_, night_sky_low_, night_env_sky_, dusk_glow_;
    course::DuskMix dusk_, dusk_done_; // the light now, and the one every vertex has at least
    size_t dusk_model_ = 0, dusk_vertex_ = 0, dusk_picture_ = 0; // where the round is
    course::DuskMix dusk_round_;                                 // the light at its start
    int dusk_frame_ = 0;
    std::array<course::Visibility, 4> vis_; // slot 1's lists per course::SceneryView
    course::Visibility env_vis_;            // slot 5's (slot 6)
    render::ItemLights lights_;
    bool has_lights_ = false;
    float ground_[3] = {0.18f, 0.17f, 0.16f};
};

// Fraction to pull a projected car shadow towards the eye along its view rays.
float car_shadow_bias(const sim::VehicleState& s, const sim::Vec3& center, const sim::Vec3& eye,
                      const sim::TrackQuery* road);

// Car shadows (GT3 car model nodes 1 and 6; colour and direction from the course's Env0):
// node 1 is sheared along the light (x' = x + d.x y, y' = 0, z' = z + d.z y in the car's ground
// frame), node 6 is the contact shadow under the car; both are lifted 2 cm, blended over the
// road (no depth writes), RGB = `rgb`, alpha = vertex alpha x alpha_scale (x CarLook::shadow for node 1).
struct CarShadowParams {
    bool enabled = false;
    float rgb[3] = {0, 0, 0};
    float alpha_scale = 0.5f; // Env0 +0xA6C
    render::Vec3 shear{0, 0, 0}; // world-space shift per metre of height (Env0 +0xA70..+0xA78)
    // Node 5, the headlamp pool on the road ahead (night / dusk courses): Env0 +0x58 scales
    // its vertex alpha; drawn additively (Cs As + Cd) in the ground frame. 0 = not drawn.
    float headlamp = 0;
    float beam = 0; // ours, on a course lit for the night: the headlamps' light on the road ahead, in node 5's place
};

// The view drawing the cars, for their wheels (race/wheel_fx.h): GT3 picks each wheel's detail
// from its size on screen, draws the brake parts on the near ones whose outer face is in view,
// and in the main view blurs the spinning wheels. Without one (the mirrors) the wheels are drawn
// plain.
struct WheelView {
    render::Mat4 view, proj;
    render::Vec3 eye;
    bool blur = false; // the main view: the spin blurs (not the 2P halves)
    WheelEnv env;      // the course's blur time and falloff, the rotors' glow gain
    float height = 1;  // the picture's share of the screen's height (a 2P half: less), for the cars' LODs (car_size)
};

// Where a car's wheel centres were on screen the last frame the main view drew it (normalised
// device coordinates), for the blur.
struct WheelTrack {
    std::array<std::array<float, 2>, 4> ndc{};
};

// Per-car look for one frame: light colour scales (ambient, diffuse, specular; GT3's road
// shade under the car), the reflection factor (1 - dirt) and the light shadow's factor F.
struct CarLook {
    float light_scale[3] = {1, 1, 1};
    float reflection = 1;
    const sim::TrackQuery* shadow_road = nullptr;
    float shadow = 1; // F (Env0 +0xAB0 / +0xAB8 by road shade)
    float lamp = 0; // brake-lamp factor k/4 (lamp materials' emission)
    bool brake_now = false; // the brake pedal is pressed this frame (the lit-lens geometry)
    // Which drawing of the car this is, 0 the car, 1 its ghost, and which car of the race (cars of one model share their
    // CarVisual): each has its own morph geometry and callback textures (CarVisual::step_look).
    int instance = 0;
    int slot = 0;
    // Point-light courses: the car's own lights, and one node 1 shadow per lamp (world shear,
    // alpha) instead of the sun shadow.
    const render::ItemLights* lights = nullptr;
    int lamp_shadows = 0;
    render::Vec3 lamp_shear[4];
    float lamp_alpha[4] = {};
    // The wheels' view (null: plain wheels), this car's track of them, and whether it is the
    // camera's car (GT3 blurs its tyres and rims; the other cars' rims show their spinning image).
    const WheelView* wheels = nullptr;
    WheelTrack* wheel_track = nullptr;
    // The body's LOD: the size on screen LOD 0 takes (car_lod; the course's SunParams::car_lod_size, half of it for the
    // view's own car), or one GT3 sets whatever the size (-1: none).
    float lod_size = 220;
    int lod = -1;
    bool lit = false;     // ours: as CarVisual::set_lit's car, when it has one
    bool nearest = false; // ours: LOD 0 (the full-detail body, wheels and textures) at any size on screen
    bool focus = false;
    // Showroom rims ([video] showroom_wheels): blurred by turned copies and their filter mask (ours). Off: the modelled rim
    // drawn once, unturned (the ghost car: its screen-door share (DrawItem::fade) and the copies' MSAA samples don't mix).
    bool spin_copies = true;
    // The optional lighting's shadow maps (render/cinema_pass.h) stand in for the shadow the car throws: without it
    // (node 1), the shade under the car (node 6) at 0.85. `headlamp_pool`: false, without the headlamps' light painted
    // on the road (node 5; the lighting's beams light the road instead).
    bool cast_shadow = true;
    bool headlamp_pool = true;
    const sim::TrackQuery* road = nullptr; // what the headlamps' beam (CarShadowParams::beam) lies on
};

// A car's build among the ones made with it.
struct CarBuild {
    gtm1::SharedBuilds* shared = nullptr; // what the field's cars share (none: this car's own)
    bool driver_seat = true;              // find the body's driver seat (driver_seat(): the player's car's is asked for)
    bool generate_mod_lods = false;       // CarModelOptions::generate_mod_lods
    bool frame_alpha_reflection = false;  // CarModelOptions::frame_alpha_reflection (render/car_reflections.h)
};

class CarVisual {
public:
    // `car_file` is cars/day/<model>; wheels are placed from `wheels`.
    // `wheel_file` (optional): a bought wheel (wheel/<label>, GTTW) replacing the car's own.
    // `showroom_car`, `showroom_wheel` (optional): LOD 0's wheels as the menus draw them
    // ([video] showroom_wheels; CarModelOptions::showroom_car, showroom_wheel). `stand_in_rim`
    // (optional): the menus' rim for a race rim with nothing to draw (CarModelOptions::stand_in_rim);
    // `other_tyre` (optional): the menus' tyre, for a texture pack (CarModelOptions::other_tyre).
    CarVisual(render::GpuContext& ctx, ByteSpan car_file, const std::string& model, const WheelSpec& wheels,
              int paint = 0, ByteSpan wheel_file = {}, const CarBodyMod& body_mod = {}, ByteSpan showroom_car = {},
              ByteSpan showroom_wheel = {}, std::function<std::optional<Bytes>()> stand_in_rim = {},
              std::function<std::optional<Bytes>()> other_tyre = {}, const CarBuild& build = {});

    // Car draw items for the (interpolated) state. The LOD is level()'s, or 0 with look.nearest. Returns where the
    // body's and wheels' items start, after the shadows'.
    size_t add_items(std::vector<render::DrawItem>& items, const sim::VehicleState& s, const sim::VehicleSetup& setup,
                   const render::Vec3& eye, const CarLook& look = {}) const;
    // One race step of the car on `slot` (CarLook::slot; its drawing 0): the CLUT animations of its callback textures,
    // as RacePS2Base's frame plays them (the callback's id 10, 0x220EE0 and 0x220D38 on Tokyo-Geneva Europe): a new value
    // of id 10 (the pod's mood) starts the animations of that group again, and that group plays for `seconds`.
    void step_look(int slot, const sim::VehicleState& s, float seconds) const;
    // Lets go of every drawing's look (its morphs and CLUT animations, by slot): a model kept for a race's next build
    // (race/kept_models.h) starts that build as a new one would, its animations from the start, and holds only the slots
    // the new field draws it on.
    void reset_looks() {
        morph_.clear();
        if (lit_) lit_->reset_looks();
    }
    // The same car with its lamps lit (cars/night/), drawn in its place while CarLook::lit is set: for a course that turns
    // from day to night. Give it before set_shadow and set_brake_parts.
    void set_lit(std::unique_ptr<CarVisual> lit) { lit_ = std::move(lit); }
    bool has_lit() const { return lit_ != nullptr; }
    // The wet-road reflection's mirrored car (docs/dev/RACE.md "Wet-road reflection"): body and wheels only, reflected about
    // the road plane under the car (the four wheel contacts). At look.lod (GT3's: 2) or, with look.nearest, LOD 0. False when the plane is unusable.
    bool add_mirror_items(std::vector<render::DrawItem>& items, const sim::VehicleState& s,
                          const sim::VehicleSetup& setup, const render::Vec3& eye, const CarLook& look) const;
    // Reflection about the road plane under the car (I - 2 n n^T, through the contacts' centre).
    static bool road_mirror(const sim::VehicleState& s, render::Mat4& out);
    // GT3's LOD for the car: look.lod, or by its size in look.wheels' view (car_lod; none, a headset's: by the distance from
    // `eye` at the chase camera's lens), without look.nearest; and about how many triangles a LOD has, a showroom rim
    // `copies` times (automatic car detail: render/detail_plan.h).
    int level(const sim::VehicleState& s, const render::Vec3& eye, const CarLook& look) const;
    size_t triangles(int lod, int copies) const;
    // The GTCI lamp lists (headlamps, tail and brake lamps) in the model frame, and the
    // model frame -> world for a state (the body as drawn).
    const CarLampSet& lamps() const { return lamps_; }
    // The car's camera mounts (GTCI): view mode 1's car-mounted shots.
    const std::vector<CarMount>& mounts() const { return mounts_; }
    render::Mat4 body_matrix(const sim::VehicleState& s, const sim::VehicleSetup& setup) const;
    // The body's opaque LOD-0 triangles in the model frame, and the car as the lamp glows' ray tests see it for a
    // state: that body and its wheels as drawn (GT3's depth test sees the drawn car).
    const Occluder& occluder() const { return occluder_; }
    CarOccluder occluder(const sim::VehicleState& s, const sim::VehicleSetup& setup) const;
    // The bonnet camera's mounts on the body (race/hood_camera.h), from its LOD-0 mesh.
    const HoodCameraProfile& hood_profile() const { return hood_profile_; }
    // The seat its driver sits in (race/driver_seat.h), from the same mesh.
    const DriverSeat& driver_seat() const { return driver_seat_; }
    void set_shadow(const CarShadowParams& p);
    bool shadow_set() const { return shadow_set_; }
    // The brake parts inside the wheels (race/brake.bin; the car file's GTCI records which).
    void set_brake_parts(const BrakeParts& bin);

private:
    std::unique_ptr<CarVisual> lit_;
    // `wheel_fx`: the wheels' brake parts and spin blurs (not for the wet road's mirrored car,
    // whose wheels GT3 draws as its farthest level).
    void add_body_items(std::vector<render::DrawItem>& items, const sim::VehicleState& s, const sim::VehicleSetup& setup,
                        const CarLook& look, const render::Mat4& pre, int lod, bool wheel_fx) const;
    // Wheel `i`'s centre in the car frame, and its turn there by the steering and the camber (its hub's frame, before
    // the spin).
    render::Vec3 wheel_place(int i, const sim::VehicleState& s, const sim::VehicleSetup& setup) const;
    static render::Mat4 wheel_turn(int i, const sim::WheelState& w);
    // What one wheel shows this frame (race/wheel_fx.h).
    struct WheelLook {
        bool parts = false;     // the rotor and caliper
        float glow = 0;         // the rotor glow's weight (0: none)
        bool tread = false;     // the tread blur, by tread_shifts
        std::array<float, 3> tread_shifts{};
        int rim = 0;            // 1: the rim blur by rim_angles, 2: the wheel's spinning image, 3: the turning rim (turning_rims_)
        std::array<float, 4> rim_angles{};
        float turn = 0;         // the blur's turn (radians; 0: none), for showroom rims' copies
        bool eye_minus_x = false; // the eye on the -x side of the rim's middle (a showroom rim's mask faces it)
    };
    WheelLook wheel_look(int i, int lod, const render::Mat4& at, const render::Mat4& hub, const sim::WheelState& w,
                         const CarLook& look) const;
    std::unique_ptr<render::GpuModel> body_, body_brake_;
    // Where draw calls are dear (platform::lean_defaults): the car's farthest level as one model, wheels and all (they
    // neither turn nor steer there, a dozen pixels across). Null elsewhere.
    static constexpr int kFarLod = 2;
    struct FarCar {
        scene::Model body;                  // (with lit_level_)
        std::array<scene::Model, 4> wheels; // about their hubs
        std::array<float, 4> y{};           // the hubs' heights the model was made for
        std::unique_ptr<render::GpuModel> gpu;
    };
    std::unique_ptr<FarCar> far_;
    const render::GpuModel* far_model(const sim::VehicleSetup& setup) const;
    int lit_level_ = 0; // joined (formats/model/batch_model.h): body_'s levels with the brake lamps lit start here; 0: none, body_brake_ has them
    // The draws the car's callback morphs (mud flaps, aerials, steering, wings) and the draws under its branches (the
    // pod's tail, lamps and faces), per LOD, drawn from models of morph_model_ (its textures, then its meshes at the
    // defaults), one per drawing of a car (CarLook::slot, instance), rebuilt when the values change. The CLUT animations
    // of the textures they use (the pod's faces: the group of its mood plays) run per car on that model's own copies.
    std::vector<gtm1::MorphDraws> morphs_;
    scene::Model morph_model_;
    struct MorphClut {
        gtm1::ClutSet set;
        std::vector<int> texture; // per record of the set: its morph_model_ texture (-1: none)
    };
    std::vector<MorphClut> morph_cluts_;
    struct Morph {
        std::unique_ptr<render::GpuModel> gpu;
        gtm1::CarCallback values{};
        bool built = false;
        std::vector<MorphClut> cluts; // (morph_cluts_ playing)
        int group = -1;               // the CLUT group playing (id 10's value)
    };
    mutable std::map<std::pair<int, int>, Morph> morph_; // by (slot, instance)
    Morph& morph_of(int slot, int instance) const;
    CarLampSet lamps_;
    Occluder occluder_;
    HoodCameraProfile hood_profile_;
    DriverSeat driver_seat_;
    std::vector<CarMount> mounts_;
    // Each wheel: the tyre (with its black faces) and the rim, drawn spinning; the band, the tyres'
    // arch shade, turned by the camber only; the brake parts (rotor and caliper, steered, not
    // spinning) and the rotor's glow (spinning).
    // (Wheels whose parts draw the same share a model.)
    std::array<std::shared_ptr<render::GpuModel>, 4> tyres_, rims_;
    // A glTF rim's turning rim (CarBodyMod::rim_blur: a mod wheel's [wheel] race_blur), drawn in its place while the
    // wheel turns fast (WheelLook::rim 3); null: none.
    std::array<std::shared_ptr<render::GpuModel>, 4> turning_rims_;
    std::array<std::shared_ptr<render::GpuModel>, 4> bands_;
    std::array<std::shared_ptr<render::GpuModel>, 4> brakes_, glows_;
    // Showroom wheels: LOD 0's brake parts, moved in behind the menus' rim (brake_record_behind_rim;
    // empty where the GTCI place already clears it), and that rim and LOD 0's race rim in the hub frame.
    std::array<std::shared_ptr<render::GpuModel>, 4> showroom_brakes_, showroom_glows_;
    std::array<scene::Model, 4> showroom_rim_, race_rim_;
    std::array<render::Vec3, 4> wheel_center_{}; // where the decoder placed each wheel (car frame)
    std::array<BrakeRecord, 2> brake_records_{}; // GTCI +0x14 / +0x28
    // The wheels' sizes (WheelSpec, per axle): the tyre width and the bounding radius sqrt(R^2 + W^2 / 4).
    std::array<float, 2> wheel_width_{}, wheel_bound_{};
    u32 tyre_flags_ = 0, tyre_repeats_ = 1; // GTTR +0x14 / +0x10
    float tyre_shininess_ = 8;              // GTTR +0x18
    // Per axle: the rim image's width (the blur's mip level) and the wheel's spinning image: the texture
    // index in rims_ (-1: the wheel file has none).
    std::array<u32, 2> rim_width_{};
    std::array<int, 2> rim_spin_texture_{-1, -1};
    std::array<u32, 2> glb_rim_lods_{}; // per axle, one bit per car LOD (gtm1_lod_count, at most 8) with a glTF rim
    // Showroom wheels: LOD 0's rims are the menus' modelled ones (CarModelOptions::showroom_car),
    // blurred by turned copies of their geometry (add_body_items).
    bool showroom_rims_ = false;
    // Showroom wheels: each LOD 0 rim's disc (rim_disc), and the shape each spinning rim's filter mask
    // draws (DrawItem::spin_mask_shape): the disc on the face towards the eye with a sidewall to the
    // tyre's inner ring (spin_mask_shape), for the -x face [0] and the +x face [1].
    std::array<RimDisc, 4> rim_discs_{};
    std::array<std::array<std::unique_ptr<render::GpuModel>, 2>, 4> spin_masks_;
    // Shadow nodes 1 (light) and 6 (contact), and node 5 (headlamp pool); all LODs; CPU copies
    // to recolour.
    std::array<std::unique_ptr<render::GpuModel>, 3> shadow_;
    std::array<scene::Model, 3> shadow_src_;
    std::array<std::unique_ptr<render::GpuModel>, 3> beam_; // the headlamps' beam (CarShadowParams::beam), by stretch
    CarShadowParams shadow_params_;
    render::GpuContext* ctx_ = nullptr;
    bool shadow_set_ = false;
    int lods_ = 1;
};

// The car's camera points 0 (in-car) and 1 (chase) from its GTCI block (+0x68 count, +0x6C
// offset of 0x40-byte records, translate p at +0x00); false when it has fewer than two.
bool car_camera_points(ByteSpan car_file, render::Vec3& p0, render::Vec3& p1);

// Car frame -> world matrix for a vehicle state.
render::Mat4 car_matrix(const sim::VehicleState& s);

// GT3's size of a car on screen (docs/specs/presentation.md §U): the radius of a 3 m sphere round it in pixels of the 640 x
// 448 picture, `depth` metres along the view from a camera that magnifies it `zoom` times (lens_zoom).
float car_size(float depth, float zoom);
// GT3's car LOD for that size: 0 above `limit` (CarLook::lod_size), 1 above 0.33 of it, else 2; at most lods - 1.
int car_lod(float size, float limit, int lods);
// How many times larger a projection shows a car than the chase and onboard cameras' lens does.
float lens_zoom(const render::Mat4& proj);

// The car callback's values for a state (gtm1::RunParams::callback; RacePS2Base's frame, 0x1A9B00 on Tokyo-Geneva
// Europe): ids 1-4 the flaps, 0.5 + 0.5 x (physics §8.8); id 5 the steering, 0.5 + 0.5 steer / lock (0.5 straight
// ahead); the later builds' special cars (VehicleState::Special): id 6 the wing, id 7 the tail (its lean, or at level its
// nod in branch 1), id 8 the lamps' class and fade, ids 9 and 10 the mood.
gtm1::CarCallback car_callback_values(const sim::VehicleState& s, const sim::VehicleSetup& setup);

} // namespace gt3r::race
