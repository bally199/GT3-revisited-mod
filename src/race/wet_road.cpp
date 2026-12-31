#include "race/wet_road.h"

#include "base/log.h"
#include "formats/course/course_model.h"
#include "formats/course/ai_lines.h"
#include "formats/course/road.h"
#include "formats/model/gltf.h"
#include "formats/gs_memory.h"
#include "formats/tex1.h"
#include "formats/texture_pack.h"
#include "render/gpu_context.h"
#include "render/gpu_model.h"
#include "vfs/vfs.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <map>
#include <optional>

namespace gt3r::race {

namespace {

// A quad model: corners in (x, y, z) with UVs, one primitive with `flags`, the given colour.
std::unique_ptr<render::GpuModel> make_quad(render::GpuContext& ctx, const std::array<render::Vec3, 4>& pos,
                                            const std::array<std::array<float, 2>, 4>& uv, u32 color, u32 flags,
                                            int texture = -1, scene::Texture* tex = nullptr) {
    scene::Model m;
    if (tex) m.textures.push_back(*tex);
    scene::Mesh mesh;
    mesh.name = "quad";
    for (int i = 0; i < 4; ++i) {
        scene::Vertex v;
        v.pos[0] = pos[size_t(i)].x, v.pos[1] = pos[size_t(i)].y, v.pos[2] = pos[size_t(i)].z;
        v.normal[2] = 1;
        v.uv[0] = uv[size_t(i)][0], v.uv[1] = uv[size_t(i)][1];
        v.color = color;
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    scene::Primitive p;
    p.index_count = 6;
    p.texture = texture;
    p.flags = flags;
    mesh.primitives.push_back(p);
    m.meshes.push_back(std::move(mesh));
    m.compute_bounds();
    return std::make_unique<render::GpuModel>(ctx, m);
}

// How much of the made reflection shows over the road (load_made).
constexpr float kMadeWeight = 0.62f;
constexpr u32 kQuadFlags = scene::kUnlit | scene::kNoDepthWrite | scene::kDoubleSided;

} // namespace

WetRoad::WetRoad() = default;
WetRoad::~WetRoad() = default;

bool WetRoad::load(render::GpuContext& ctx, const Vfs& vfs, ByteSpan course, ByteSpan env, const course::NightLook* night,
                   const std::vector<course::NightLamp>* lamps) {
    ctx_ = &ctx;
    reflection_.reset(), mask_.reset(), streaks_.reset(), grazing_.reset(), smear_.reset();
    reflection_vis_ = mask_vis_ = {};
    for (FrameQuads& q : quads_) q = FrameQuads{};
    for (auto& q : blur_quad_) q.reset();
    p_ = {}, far_ = 0, lights_ = false;
    std::fill(std::begin(sky_), std::end(sky_), 0.0f);
    if (env.size() < 0xE80 || std::memcmp(env.data(), "Env0", 4) != 0) return false;
    try {
        course::CourseModelOptions o;
        o.scenery = o.course_line = o.backdrop = o.sky = false;
        o.road_reflection = true;
        std::vector<gtm1::ClutSet> cluts;
        scene::Model refl = course::build_course_model(course, o, "reflection", &cluts);
        // (GT4 Prologue's courses have a dozen triangles here that mirror nothing, and no mask: as if there was none.)
        size_t faces = 0;
        for (const scene::Mesh& me : refl.meshes) faces += me.indices.size() / 3;
        course::CourseModelOptions of_mask = o;
        of_mask.road_reflection = false, of_mask.road_reflection_mask = true;
        if (faces < 24 && (faces == 0 || course::build_course_model(course, of_mask, "reflection_mask").meshes.empty()))
            return load_made(ctx, vfs, course, env, night, lamps);
        reflection_ = std::make_unique<render::GpuModel>(ctx, refl);
        cluts_ = {};
        cluts_.add(reflection_.get(), std::move(cluts));
        o.road_reflection = false;
        o.road_reflection_mask = true;
        o.frame_alpha = true; // its passes write only the frame alpha
        scene::Model mask = course::build_course_model(course, o, "reflection_mask");
        // (Its vertex alpha is the weight: GT3 clips it at the guard band, DrawItem::guard_band.)
        if (!mask.meshes.empty()) mask_ = std::make_unique<render::GpuModel>(ctx, mask, true);
        // Each drawn node by node from its visibility list, as the scenery (presentation §I7).
        const course::CourseFile file = course::CourseFile::parse(course);
        reflection_vis_ = course::Visibility::parse(file.section(course, course::kSlotWetReflectionVis));
        mask_vis_ = course::Visibility::parse(file.section(course, course::kSlotWetMaskVis));
    } catch (const std::exception& e) {
        LOG_WARN("Wet road: %s", e.what());
        reflection_.reset();
        return false;
    }
    p_ = WetRoadParams::from_env0(env);
    finish(ctx, vfs);
    return true;
}

bool WetRoad::load(render::GpuContext& ctx, const Vfs& vfs, const scene::Model& reflection, const scene::Model& mask,
                   const WetRoadParams& p) {
    ctx_ = &ctx;
    reflection_.reset(), mask_.reset(), streaks_.reset(), grazing_.reset(), smear_.reset();
    reflection_vis_ = mask_vis_ = {};
    for (FrameQuads& q : quads_) q = FrameQuads{};
    for (auto& q : blur_quad_) q.reset();
    cluts_ = {};
    p_ = p, far_ = 0, lights_ = false;
    std::fill(std::begin(sky_), std::end(sky_), 0.0f);
    if (reflection.meshes.empty() || mask.meshes.empty()) return false;
    reflection_ = std::make_unique<render::GpuModel>(ctx, reflection);
    mask_ = std::make_unique<render::GpuModel>(ctx, mask, true);
    finish(ctx, vfs);
    return true;
}

namespace {

// The mirrored scenery and the road's mask made light to draw: the reflection is drawn into 64 x 128 texels, where a
// picture is a few colours, so each face takes its texture's colour at its corners (big faces cut up first, for their
// pictures to show) and all of them go into one untextured mesh for every kChunk metres of ground. Hundreds of draws
// become a couple of dozen.
constexpr float kChunk = 60.0f, kMirrorFar = 260.0f;

class Bake {
public:
    explicit Bake(const scene::Model& m) : m_(m), small_(m.textures.size()) {}
    // The mean colour (and share covered) of texture `t` about (u, v).
    std::array<float, 4> at(int t, float u, float v) {
        const scene::Texture& tex = m_.textures[size_t(t)];
        std::vector<std::array<float, 4>>& s = small_[size_t(t)];
        if (s.empty()) {
            s.resize(kSide * kSide);
            std::array<float, 4> none{};
            std::fill(s.begin(), s.end(), none);
            std::vector<float> n(kSide * kSide, 0);
            const std::vector<u32>& px = tex.rgba.vec();
            for (u32 y = 0; y < tex.height; ++y)
                for (u32 x = 0; x < tex.width; ++x) {
                    const u32 c = px[size_t(y) * tex.width + x];
                    const size_t i = size_t(y * kSide / tex.height) * kSide + x * kSide / tex.width;
                    const float a = std::min(1.0f, float(c >> 24) / 200.0f);
                    for (int k = 0; k < 3; ++k) s[i][size_t(k)] += a * float((c >> (8 * k)) & 0xFF) / 255.0f;
                    s[i][3] += a, n[i] += 1;
                }
            for (size_t i = 0; i < s.size(); ++i) {
                const float a = s[i][3];
                for (int k = 0; k < 3; ++k) s[i][size_t(k)] = a > 0 ? s[i][size_t(k)] / a : 0;
                s[i][3] = n[i] > 0 ? a / n[i] : 0;
            }
        }
        auto wrap = [](float x) { return int((x - std::floor(x)) * kSide) % kSide; };
        return s[size_t(wrap(v)) * kSide + size_t(wrap(u))];
    }

    // How much its colours differ (0..1).
    float contrast(int t) {
        if (contrast_.empty()) contrast_.assign(small_.size(), -1.0f);
        float& c = contrast_[size_t(t)];
        if (c < 0) {
            at(t, 0, 0);
            float lo = 9, hi = 0;
            for (const std::array<float, 4>& s : small_[size_t(t)]) {
                const float l = std::max({s[0], s[1], s[2]}) * s[3];
                lo = std::min(lo, l), hi = std::max(hi, l);
            }
            c = std::max(0.0f, hi - lo);
        }
        return c;
    }

private:
    static constexpr int kSide = 8;
    std::vector<float> contrast_;
    const scene::Model& m_;
    std::vector<std::vector<std::array<float, 4>>> small_;
};

struct Chunks {
    struct One {
        scene::Mesh mesh;
        std::unordered_map<u64, u32> made;
    };
    std::map<std::pair<int, int>, One> all;
    void add(const scene::Vertex v[3]) {
        const float x = (v[0].pos[0] + v[1].pos[0] + v[2].pos[0]) / 3, z = (v[0].pos[2] + v[1].pos[2] + v[2].pos[2]) / 3;
        One& o = all[{int(std::floor(x / kChunk)), int(std::floor(z / kChunk))}];
        for (int k = 0; k < 3; ++k) {
            // (Corners that are the same to 2 cm and in colour are one.)
            u64 h = 0xCBF29CE484222325ull;
            for (int i = 0; i < 3; ++i) h = (h ^ u64(u32(s32(std::lround(v[k].pos[i] * 50))))) * 0x100000001B3ull;
            h = (h ^ (v[k].color & 0xFCFCFCFCu)) * 0x100000001B3ull;
            const auto [it, fresh] = o.made.emplace(h, u32(o.mesh.vertices.size()));
            if (fresh) o.mesh.vertices.push_back(v[k]);
            o.mesh.indices.push_back(it->second);
        }
    }
    scene::Model model(const std::string& name, u32 flags) {
        scene::Model m;
        m.name = name;
        for (auto& [key, o] : all) {
            o.mesh.name = name;
            scene::Primitive p;
            p.index_count = u32(o.mesh.indices.size());
            p.flags = flags;
            o.mesh.primitives.push_back(p);
            m.meshes.push_back(std::move(o.mesh));
        }
        m.compute_bounds();
        return m;
    }
};

scene::Model light_mirror(const scene::Model& m, const std::function<bool(float, float, float)>& near_road,
                          const std::vector<course::NightLamp>* lamps, const std::function<std::optional<float>(float, float)>& road_height,
                          float glow) {
    Bake bake(m);
    Chunks out;
    auto bright = [](const scene::Vertex* v, float full) {
        u32 most = 0;
        for (int k = 0; k < 3; ++k)
            for (int i = 0; i < 3; ++i) most = std::max(most, (v[k].color >> (8 * i)) & 0xFF);
        return float(most) / full;
    };
    std::function<void(const scene::Vertex*, int, int, float)> face = [&](const scene::Vertex* v, int texture, int depth, float full) {
        float longest = 0;
        int at = 0;
        for (int k = 0; k < 3; ++k) {
            const float *p = v[k].pos, *q = v[(k + 1) % 3].pos;
            const float d = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]);
            if (d > longest) longest = d, at = k;
        }
        // (Cut up for its picture: small where that has light and dark in it, large where it is one colour.)
        const float cut = texture >= 0 && bake.contrast(texture) * bright(v, full) > 0.22f ? 3.5f : 16.0f;
        if (texture >= 0 && depth < 6 && longest > cut * cut) {
            scene::Vertex mid;
            const scene::Vertex &p = v[at], &q = v[(at + 1) % 3], &r = v[(at + 2) % 3];
            for (int k = 0; k < 3; ++k) mid.pos[k] = 0.5f * (p.pos[k] + q.pos[k]);
            for (int k = 0; k < 2; ++k) mid.uv[k] = 0.5f * (p.uv[k] + q.uv[k]);
            mid.color = 0;
            for (int k = 0; k < 4; ++k) mid.color |= ((((p.color >> (8 * k)) & 0xFF) + ((q.color >> (8 * k)) & 0xFF)) / 2) << (8 * k);
            const scene::Vertex a[3] = {p, mid, r}, b[3] = {mid, q, r};
            face(a, texture, depth + 1, full), face(b, texture, depth + 1, full);
            return;
        }
        if (longest < 0.16f) return; // (under 0.4 m: nothing in this picture)
        const float x = (v[0].pos[0] + v[1].pos[0] + v[2].pos[0]) / 3, z = (v[0].pos[2] + v[1].pos[2] + v[2].pos[2]) / 3;
        if (!near_road(x, (v[0].pos[1] + v[1].pos[1] + v[2].pos[1]) / 3, z)) return;
        scene::Vertex w[3] = {v[0], v[1], v[2]};
        float cover = 0;
        const float cu = (v[0].uv[0] + v[1].uv[0] + v[2].uv[0]) / 3, cv = (v[0].uv[1] + v[1].uv[1] + v[2].uv[1]) / 3;
        for (int k = 0; k < 3; ++k) {
            std::array<float, 4> c{1, 1, 1, 1};
            if (texture >= 0) c = bake.at(texture, v[k].uv[0] + 0.3f * (cu - v[k].uv[0]), v[k].uv[1] + 0.3f * (cv - v[k].uv[1]));
            cover += c[3] / 3;
            w[k].color = 0xFF000000u;
            for (int i = 0; i < 3; ++i)
                w[k].color |= u32(std::clamp(float((v[k].color >> (8 * i)) & 0xFF) / full * c[size_t(i)], 0.0f, 1.0f) * 255.0f + 0.5f) << (8 * i);
            w[k].uv[0] = w[k].uv[1] = 0;
        }
        if (cover > 0.4f) out.add(w);
    };
    for (const scene::Mesh& me : m.meshes)
        for (const scene::Primitive& p : me.primitives) {
            if (p.flags & (scene::kAdditive | scene::kAlphaOnly | scene::kMultiplyDest)) continue;
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count && i + 2 < me.indices.size(); i += 3) {
                const scene::Vertex v[3] = {me.vertices[me.indices[i]], me.vertices[me.indices[i + 1]], me.vertices[me.indices[i + 2]]};
                if ((p.flags & scene::kAlphaBlend) && ((v[0].color >> 24) + (v[1].color >> 24) + (v[2].color >> 24)) / 3 < 110) continue; // (glass)
                face(v, p.texture, 0, p.flags & scene::kVertexColor2x ? 128.0f : 255.0f);
            }
        }
    // The street lamps' long lights on the wet road: from the head's mirror image towards the camera.
    if (lamps)
        for (const course::NightLamp& l : *lamps) {
            if (!l.post) continue;
            const std::optional<float> h = road_height(l.pos[0], l.pos[2]);
            if (!h || !near_road(l.pos[0], 2 * *h - l.pos[1], l.pos[2])) continue;
            // (Brightest at the image, less towards the lamp's foot and dying away towards the viewer.)
            const float at = 2 * *h - l.pos[1], ys[3] = {at + 7.5f, at, at - 9.0f}, share[3] = {0.25f, 1.0f, 0.12f};
            for (int turn = 0; turn < 2; ++turn)
                for (int part = 0; part < 2; ++part) {
                    scene::Vertex v[4];
                    for (int k = 0; k < 4; ++k) {
                        const float side = k == 1 || k == 2 ? 0.5f : -0.5f;
                        const int end = part + (k < 2 ? 0 : 1);
                        v[k].pos[0] = l.pos[0] + (turn ? 0 : side), v[k].pos[1] = ys[end], v[k].pos[2] = l.pos[2] + (turn ? side : 0);
                        v[k].color = 0xFF000000u;
                        for (int i = 0; i < 3; ++i) v[k].color |= u32(std::clamp(l.rgb[i] * glow * share[end], 0.0f, 1.0f) * 255.0f) << (8 * i);
                    }
                    const scene::Vertex a[3] = {v[0], v[1], v[2]}, b[3] = {v[0], v[2], v[3]};
                    out.add(a), out.add(b);
                }
        }
    return out.model("road_reflection", scene::kUnlit | scene::kDoubleSided);
}

// Wet tarmac is no mirror: water stands in its dips and the stones stick out of it elsewhere. A tile of that: the share
// of the reflection each place gives.
constexpr float kFilmTile = 13.0f; // metres
constexpr u32 kFilmSide = 128;
// One value a texel, 0..1, with as many texels below any value as that value's share: `t` of them are the lowest.
std::vector<float> film_noise(std::initializer_list<std::array<float, 2>> octaves, u32 seed) {
    const auto hash = [](u32 x, u32 y, u32 k) {
        u32 h = x * 374761393u + y * 668265263u + k * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return float((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
    };
    std::vector<float> out(kFilmSide * kFilmSide, 0.0f);
    for (const auto& [count, weight] : octaves) { // (it repeats after `cells`)
        const u32 cells = u32(count);
        ++seed;
        for (u32 y = 0; y < kFilmSide; ++y)
            for (u32 x = 0; x < kFilmSide; ++x) {
                const float fx = float(x) / kFilmSide * float(cells), fy = float(y) / kFilmSide * float(cells);
                const u32 ix = u32(fx), iy = u32(fy);
                float tx = fx - float(ix), ty = fy - float(iy);
                tx = tx * tx * (3 - 2 * tx), ty = ty * ty * (3 - 2 * ty);
                const auto at = [&](u32 a, u32 b) { return hash(a % cells, b % cells, seed); };
                const float p = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * tx, q = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * tx;
                out[size_t(y) * kFilmSide + x] += weight * (p + (q - p) * ty);
            }
    }
    return out;
}
std::vector<float> ranked(const std::vector<float>& v) {
    std::vector<u32> order(v.size());
    for (u32 i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return v[a] < v[b]; });
    std::vector<float> out(v.size());
    for (size_t i = 0; i < order.size(); ++i) out[order[i]] = float(i) / float(order.size() - 1);
    return out;
}
// The road's film, the damp's and the dried line's (WetRoad::set_wet).
struct Films {
    std::vector<float> full, dip, patch, worn; // the film all wet; the dips' ranks (1: the deepest); the line's
    Films() {
        const std::vector<float> pools = film_noise({{4, 0.62f}, {9, 0.38f}}, 0), grain = film_noise({{32, 0.55f}, {64, 0.45f}}, 2);
        full.resize(pools.size());
        std::vector<float> d(pools.size()), p(pools.size());
        const std::vector<float> broad = film_noise({{3, 0.6f}, {7, 0.4f}}, 10), wear = film_noise({{5, 0.45f}, {13, 0.35f}, {40, 0.2f}}, 20);
        for (size_t i = 0; i < pools.size(); ++i) {
            const float t = std::clamp((pools[i] - 0.36f) / 0.34f, 0.0f, 1.0f), pool = t * t * (3 - 2 * t);
            full[i] = std::clamp(0.36f + 0.64f * pool - 0.22f * (1 - pool) * grain[i], 0.0f, 1.0f);
            d[i] = pools[i] + 0.10f * grain[i];
            p[i] = 0.55f * pools[i] + 0.45f * broad[i] + 0.10f * grain[i];
        }
        dip = ranked(d), patch = ranked(p), worn = ranked(wear);
    }
};
const Films& films() {
    static const Films* f = new Films;
    return *f;
}
// How much of a place of rank `r` is covered when `level` of the whole is (`soft`: the edge's width in ranks).
float covered(float level, float r, float soft) {
    const float t = std::clamp((level * (1 + soft) - (1 - r)) / soft, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
enum Film { kWater, kDamp, kLine };
std::vector<u32> film_texels(Film which, float level, float other = 0) {
    const Films& f = films();
    std::vector<u32> px(kFilmSide * kFilmSide);
    // (Where water stands the road mirrors the sky; the damp shows most as that goes.)
    const float dark = 0.52f * (1 - 0.62f * other);
    for (size_t i = 0; i < px.size(); ++i) {
        const float a = which == kWater ? f.full[i] * covered(level, f.dip[i], 0.45f) : which == kDamp ? dark * covered(level, f.patch[i], 0.6f) : 0.95f * covered(level, f.worn[i], 0.7f);
        px[i] = 0x00FFFFFFu | u32(std::clamp(a, 0.0f, 1.0f) * 255 + 0.5f) << 24;
    }
    return px;
}
scene::Texture film_picture(Film which, float level) {
    scene::Texture t;
    t.name = which == kWater ? "water_film" : which == kDamp ? "damp_film" : "dry_line", t.width = t.height = kFilmSide;
    t.rgba = film_texels(which, level);
    return t;
}

// The film's place on each surface: a tile of it every kFilmTile metres of ground.
void tile_film(scene::Model& made) {
    for (scene::Mesh& me : made.meshes) {
        // (From its own corner of the tiling: small numbers for the texture's coordinates.)
        const float x0 = me.vertices.empty() ? 0 : std::floor(me.vertices[0].pos[0] / kFilmTile), z0 = me.vertices.empty() ? 0 : std::floor(me.vertices[0].pos[2] / kFilmTile);
        for (scene::Vertex& v : me.vertices) v.uv[0] = v.pos[0] / kFilmTile - x0, v.uv[1] = v.pos[2] / kFilmTile - z0;
        for (scene::Primitive& p : me.primitives) p.texture = 0;
    }
}

// The faces of the mask within reach of the line `near` measures to (m; far beyond it: over 100), cut small enough for it to
// have edges, each corner with the line's share of it.
scene::Model line_mask(const scene::Model& m, const std::function<float(const float*)>& near) {
    constexpr float kInner = 1.0f, kOuter = 3.4f, kCut = 2.3f; // metres
    Chunks out;
    std::function<void(const scene::Vertex*, int)> face = [&](const scene::Vertex* v, int depth) {
        float longest = 0, mid[3] = {}, reach = 0;
        int at = 0;
        for (int k = 0; k < 3; ++k) {
            const float *p = v[k].pos, *q = v[(k + 1) % 3].pos;
            const float d = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]);
            if (d > longest) longest = d, at = k;
            for (int i = 0; i < 3; ++i) mid[i] += p[i] / 3;
        }
        for (int k = 0; k < 3; ++k) reach = std::max(reach, std::hypot(v[k].pos[0] - mid[0], v[k].pos[2] - mid[2]));
        if (reach < 90 && near(mid) > reach + kOuter) return;
        if (longest > kCut * kCut && depth < 16) {
            scene::Vertex half = v[at];
            const scene::Vertex &q = v[(at + 1) % 3], &r = v[(at + 2) % 3];
            for (int i = 0; i < 3; ++i) half.pos[i] = 0.5f * (v[at].pos[i] + q.pos[i]);
            const scene::Vertex a[3] = {v[at], half, r}, b[3] = {half, q, r};
            face(a, depth + 1), face(b, depth + 1);
            return;
        }
        scene::Vertex w[3] = {v[0], v[1], v[2]};
        u32 any = 0;
        for (scene::Vertex& c : w) {
            const float t = std::clamp((kOuter - near(c.pos)) / (kOuter - kInner), 0.0f, 1.0f);
            const u32 a = u32(t * t * (3 - 2 * t) * 255 + 0.5f);
            c.color = 0x00FFFFFFu | a << 24, any |= a;
        }
        if (any) out.add(w);
    };
    u32 flags = scene::kAlphaOnly | scene::kUnlit | scene::kNoDepthWrite | scene::kCoplanarOverlay;
    for (const scene::Mesh& me : m.meshes)
        for (const scene::Primitive& p : me.primitives) {
            flags |= p.flags & scene::kDoubleSided;
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count && i + 2 < me.indices.size(); i += 3) {
                const scene::Vertex v[3] = {me.vertices[me.indices[i]], me.vertices[me.indices[i + 1]], me.vertices[me.indices[i + 2]]};
                face(v, 0);
            }
        }
    scene::Model made = out.model("dry_line", flags);
    made.textures.push_back(film_picture(kLine, 0));
    tile_film(made);
    return made;
}

scene::Model light_mask(const scene::Model& m) {
    Chunks out;
    u32 flags = scene::kAlphaOnly | scene::kUnlit | scene::kNoDepthWrite;
    for (const scene::Mesh& me : m.meshes)
        for (const scene::Primitive& p : me.primitives) {
            flags |= p.flags & scene::kDoubleSided;
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count && i + 2 < me.indices.size(); i += 3) {
                const scene::Vertex v[3] = {me.vertices[me.indices[i]], me.vertices[me.indices[i + 1]], me.vertices[me.indices[i + 2]]};
                out.add(v);
            }
        }
    scene::Model made = out.model("road_reflection_mask", flags);
    made.textures.push_back(film_picture(kWater, 1));
    tile_film(made);
    return made;
}
// Water reflects little of what is above it seen from over it and nearly all seen along it: the weight by the angle below
// the level the eye looks down at, on a ball of 1 m round it.
scene::Model grazing_dome() {
    constexpr struct { float down, weight; } kRings[] = {{-30, 1}, {0, 1}, {2.5f, 0.97f}, {5, 0.87f}, {8, 0.74f}, {12, 0.60f}, {17, 0.50f}, {24, 0.42f}, {35, 0.34f}, {55, 0.26f}, {90, 0.22f}};
    constexpr int kTurn = 24;
    scene::Mesh me;
    me.name = "grazing";
    for (const auto& ring : kRings)
        for (int k = 0; k <= kTurn; ++k) {
            const float e = ring.down * 0.0174533f, a = float(k) * 6.2831853f / kTurn;
            scene::Vertex v;
            v.pos[0] = std::cos(e) * std::cos(a), v.pos[1] = -std::sin(e), v.pos[2] = std::cos(e) * std::sin(a);
            v.color = 0x00FFFFFFu | u32(ring.weight * 255 + 0.5f) << 24;
            me.vertices.push_back(v);
        }
    for (u32 r = 0; r + 1 < std::size(kRings); ++r)
        for (u32 k = 0; k < u32(kTurn); ++k) {
            const u32 a = r * (kTurn + 1) + k, b = a + kTurn + 1;
            me.indices.insert(me.indices.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    scene::Primitive p;
    p.index_count = u32(me.indices.size()), p.texture = -1, p.flags = scene::kAlphaOnly | kQuadFlags;
    me.primitives.push_back(p);
    scene::Model m;
    m.name = "grazing";
    m.meshes.push_back(std::move(me));
    m.compute_bounds();
    return m;
}

// The reflection drawn out up and down, as a rough wet surface does: the mean of its picture moved by these shares of its height.
scene::Model smear_quads(int width) {
    constexpr float kMoves[] = {0, -0.008f, 0.008f, -0.018f, 0.018f, -0.031f, 0.031f, -0.049f, 0.049f, -0.072f, 0.072f};
    scene::Model m;
    m.name = "smear";
    for (size_t i = 0; i < std::size(kMoves); ++i) {
        const float du = (i & 1 ? 0.6f : -0.6f) / float(width), dv = kMoves[i];
        scene::Mesh me;
        me.name = "smear";
        const float xy[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (int k = 0; k < 4; ++k) {
            scene::Vertex v;
            v.pos[0] = xy[k][0], v.pos[1] = xy[k][1], v.uv[0] = uv[k][0] + du, v.uv[1] = uv[k][1] + dv;
            v.color = 0x00FFFFFFu | u32(std::lround(255.0f / float(i + 1))) << 24; // (the running mean)
            me.vertices.push_back(v);
        }
        me.indices = {0, 1, 2, 0, 2, 3};
        scene::Primitive p;
        p.index_count = 6, p.texture = -1, p.flags = scene::kAlphaBlend | kQuadFlags;
        me.primitives.push_back(p);
        m.meshes.push_back(std::move(me));
    }
    m.compute_bounds();
    return m;
}

} // namespace

bool WetRoad::load_made(render::GpuContext& ctx, const Vfs& vfs, ByteSpan course, ByteSpan env, const course::NightLook* night,
                        const std::vector<course::NightLamp>* lamps, bool dry_road) {
    if (dry_road) { // (a road that is dry in its file, and will be wet)
        ctx_ = &ctx;
        reflection_.reset(), mask_.reset(), streaks_.reset(), grazing_.reset(), smear_.reset(), damp_.reset(), line_.reset();
        for (FrameQuads& q : quads_) q = FrameQuads{};
        for (auto& q : blur_quad_) q.reset();
        level_ = 1, damp_level_ = line_level_ = 0;
        std::fill(std::begin(drawn_), std::end(drawn_), -1.0f);
        std::fill(std::begin(sky_), std::end(sky_), 0.0f);
    }
    const course::CourseFile file = course::CourseFile::parse(course);
    const ByteSpan gtrw = file.section(course, course::kSlotRoad);
    if (gtrw.empty()) return false;
    const course::Road road = course::Road::parse(gtrw);
    // The wet surfaces, on a grid of 4 m by where they lie.
    struct Tri {
        course::Vec3 a, b, c;
    };
    std::unordered_map<u64, std::vector<Tri>> wet;
    auto cell = [](float x, float z) { return u64(u32(s32(std::floor(x / 4)))) << 32 | u32(s32(std::floor(z / 4))); };
    size_t all = 0, count = 0;
    for (const course::RoadSegment& seg : road.segments)
        for (const course::RoadTriangle& t : seg.triangles) {
            ++all;
            // (Bit 1: the wet kind; the sealed ones: tarmac, curbs and materials 7 and 9, docs/formats/course.md.)
            if (!(dry_road || (t.flags & 2)) || !(t.material == 0 || t.material == 1 || t.material == 7 || t.material == 9)) continue;
            if (t.a >= seg.vertices.size() || t.b >= seg.vertices.size() || t.c >= seg.vertices.size()) continue;
            ++count;
            const Tri tri{seg.vertices[t.a], seg.vertices[t.b], seg.vertices[t.c]};
            const float x0 = std::min({tri.a.x, tri.b.x, tri.c.x}), x1 = std::max({tri.a.x, tri.b.x, tri.c.x});
            const float z0 = std::min({tri.a.z, tri.b.z, tri.c.z}), z1 = std::max({tri.a.z, tri.b.z, tri.c.z});
            if (x1 - x0 > 400 || z1 - z0 > 400) continue;
            for (float x = std::floor(x0 / 4) * 4; x <= x1; x += 4)
                for (float z = std::floor(z0 / 4) * 4; z <= z1; z += 4) wet[cell(x, z)].push_back(tri);
        }
    if (count * 3 < all) return false; // (a dry course)
    std::unordered_set<u64> ground16; // where the wet road is, by 16 m
    for (const auto& [key, tris] : wet) {
        const float x = float(s32(u32(key >> 32))) * 4 + 2, z = float(s32(u32(key))) * 4 + 2;
        ground16.insert(u64(u32(s32(std::floor(x / 16)))) << 32 | u32(s32(std::floor(z / 16))));
    }
    const u64 t0 = SDL_GetTicksNS();
    auto on_wet = [&](float x, float y, float z) {
        const auto it = wet.find(cell(x, z));
        if (it == wet.end()) return false;
        for (const Tri& t : it->second) {
            const float d = (t.b.z - t.c.z) * (t.a.x - t.c.x) + (t.c.x - t.b.x) * (t.a.z - t.c.z);
            if (std::fabs(d) < 1e-6f) continue;
            const float u = ((t.b.z - t.c.z) * (x - t.c.x) + (t.c.x - t.b.x) * (z - t.c.z)) / d;
            const float v = ((t.c.z - t.a.z) * (x - t.c.x) + (t.a.x - t.c.x) * (z - t.c.z)) / d, w = 1 - u - v;
            if (u < -0.01f || v < -0.01f || w < -0.01f) continue;
            if (std::fabs(u * t.a.y + v * t.b.y + w * t.c.y - y) < 0.12f) return true;
        }
        return false;
    };
    course::CourseModelOptions o;
    o.backdrop = o.sky = o.course_line = false;
    o.night = night, o.lamps_known = lamps;
    const scene::Model scenery = course::build_course_model(course, o, "scenery");
    // A surface of the scenery reflects when most of it lies on the wet road.
    std::vector<std::vector<GlbSurface>> surfaces(scenery.meshes.size());
    for (size_t mi = 0; mi < scenery.meshes.size(); ++mi) {
        const scene::Mesh& m = scenery.meshes[mi];
        surfaces[mi].resize(m.primitives.size());
        const render::Mat4 at = render::Mat4::from(m.transform);
        for (size_t pi = 0; pi < m.primitives.size(); ++pi) {
            const scene::Primitive& p = m.primitives[pi];
            float on = 0, area = 0;
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count && i + 2 < m.indices.size(); i += 3) {
                render::Vec3 q[3];
                for (u32 k = 0; k < 3; ++k) {
                    const float* v = m.vertices[m.indices[i + k]].pos;
                    q[k] = at.transform_point({v[0], v[1], v[2]});
                }
                const render::Vec3 c = (q[0] + q[1] + q[2]) * (1.0f / 3.0f);
                const float flat = 0.5f * std::fabs((q[1].x - q[0].x) * (q[2].z - q[0].z) - (q[2].x - q[0].x) * (q[1].z - q[0].z));
                area += flat;
                if (flat > 0 && on_wet(c.x, c.y, c.z)) on += flat;
            }
            if (area > 0 && on > 0.6f * area) surfaces[mi][pi].roughness = 0.5f * (1.0f - kMadeWeight);
        }
    }
    course::RoadReflectionModels made = course::make_road_reflection(scenery, surfaces);
    if (made.empty()) return false;
    // The flat ground beside the road does not show in it (it lies below what the road mirrors): left out.
    size_t ground = 0;
    for (scene::Mesh& m : made.mirror.meshes) {
        std::vector<u32> kept;
        kept.reserve(m.indices.size());
        for (scene::Primitive& p : m.primitives) {
            const u32 first = u32(kept.size());
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count && i + 2 < m.indices.size(); i += 3) {
                render::Vec3 q[3];
                for (u32 k = 0; k < 3; ++k) {
                    const float* v = m.vertices[m.indices[i + k]].pos;
                    q[k] = {v[0], v[1], v[2]};
                }
                const render::Vec3 n = render::cross(q[1] - q[0], q[2] - q[0]);
                const bool flat = std::fabs(n.y) > 0.94f * render::length(n);
                if (!flat) kept.insert(kept.end(), {m.indices[i], m.indices[i + 1], m.indices[i + 2]});
                else ++ground;
            }
            p.first_index = first, p.index_count = u32(kept.size()) - first;
        }
        m.indices = std::move(kept);
        std::erase_if(m.primitives, [](const scene::Primitive& p) { return p.index_count == 0; });
    }
    std::erase_if(made.mirror.meshes, [](const scene::Mesh& m) { return m.primitives.empty(); });
    // Where one road passes over another: what the lower one mirrors lies under both, and would show in the upper one, which
    // has nothing below it to hide it. So by 16 m blocks some 40 m round a bridge, what lies below the lower road is left out.
    std::unordered_map<u64, float> bridges;
    for (const auto& [key, tris] : wet) {
        float low = 1e9f, high = -1e9f;
        for (const Tri& t : tris) {
            const float y = (t.a.y + t.b.y + t.c.y) / 3;
            low = std::min(low, y), high = std::max(high, y);
        }
        if (high - low < 4) continue;
        const int cx = int(std::floor((float(s32(u32(key >> 32))) * 4 + 2) / 16)), cz = int(std::floor((float(s32(u32(key))) * 4 + 2) / 16));
        for (int dz = -2; dz <= 2; ++dz)
            for (int dx = -2; dx <= 2; ++dx) {
                const auto [it, fresh] = bridges.emplace(u64(u32(cx + dx)) << 32 | u32(cz + dz), low);
                if (!fresh) it->second = std::max(it->second, low);
            }
    }
    auto under_bridge = [&](float x, float y, float z) {
        if (bridges.empty()) return false;
        const auto it = bridges.find(u64(u32(s32(std::floor(x / 16)))) << 32 | u32(s32(std::floor(z / 16))));
        return it != bridges.end() && y < it->second + 0.5f;
    };
    auto near_road = [&](float x, float y, float z) { // (within some 45 m of the wet road)
        if (under_bridge(x, y, z)) return false;
        const int cx = int(std::floor(x / 16)), cz = int(std::floor(z / 16));
        for (int dz = -3; dz <= 3; ++dz)
            for (int dx = -3; dx <= 3; ++dx)
                if (ground16.count(u64(u32(cx + dx)) << 32 | u32(cz + dz))) return true;
        return false;
    };
    auto road_height = [&](float x, float z) -> std::optional<float> {
        for (int r = 0; r <= 4; ++r)
            for (int dz = -r; dz <= r; ++dz)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                    const auto it = wet.find(cell(x + 4 * float(dx), z + 4 * float(dz)));
                    if (it != wet.end() && !it->second.empty()) return (it->second[0].a.y + it->second[0].b.y + it->second[0].c.y) / 3;
                }
        return std::nullopt;
    };
    const scene::Model mirror = light_mirror(made.mirror, near_road, lamps, road_height, night ? night->glow : 1.0f), mask = light_mask(made.mask);
    if (mirror.meshes.empty() || mask.meshes.empty()) return false;
    reflection_ = std::make_unique<render::GpuModel>(ctx, mirror);
    mask_ = std::make_unique<render::GpuModel>(ctx, mask, true);
    cluts_ = {};
    reflection_vis_ = mask_vis_ = {};
    far_ = kMirrorFar;
    lights_ = night && !night->day();
    p_ = WetRoadParams::from_env0(env);
    p_.mode = 0x54; // (the reflection over the road's own colour)
    p_.width = 160, p_.height = 144;
    p_.gain *= 0.92f;
    grazing_ = std::make_unique<render::GpuModel>(ctx, grazing_dome());
    smear_ = std::make_unique<render::GpuModel>(ctx, smear_quads(p_.width));
    if (dry_road) {
        scene::Model damp = mask;
        damp.name = "road_damp", damp.textures[0] = film_picture(kDamp, 0);
        damp_ = std::make_unique<render::GpuModel>(ctx, damp, true);
        // The line the cars take, where the course's own file has one.
        std::vector<course::Vec3> way;
        try {
            const course::AiLines ai = course::AiLines::parse(file.section(course, course::kSlotAiLines));
            for (const size_t k : {size_t(5), size_t(0), size_t(1), size_t(2), size_t(6)}) // (5: the one the computer's drivers keep to)
                if (way.empty() && k < ai.lines.size() && ai.lines[k].points.size() > 2) way = ai.lines[k].sample(road, 3.0f);
        } catch (const std::exception& e) {
            LOG_WARN("Wet road: the cars' line: %s", e.what());
        }
        std::unordered_map<u64, std::vector<u32>> by8;
        const auto key8 = [](int x, int z) { return u64(u32(x)) << 32 | u32(z); };
        for (u32 i = 0; i < way.size(); ++i) by8[key8(int(std::floor(way[i].x / 8)), int(std::floor(way[i].z / 8)))].push_back(i);
        const auto near = [&](const float* p) {
            float best = 1e9f;
            const int cx = int(std::floor(p[0] / 8)), cz = int(std::floor(p[2] / 8));
            for (int r = 0; r <= 12 && best > float((r - 1) * 8); ++r)
                for (int dz = -r; dz <= r; ++dz)
                    for (int dx = -r; dx <= r; ++dx) {
                        if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                        const auto it = by8.find(key8(cx + dx, cz + dz));
                        if (it == by8.end()) continue;
                        for (const u32 i : it->second) {
                            const course::Vec3 &a = way[i], &b = way[(i + 1) % way.size()];
                            if (std::fabs(a.y - p[1]) > 4) continue; // (another road over or under this one)
                            const float ux = b.x - a.x, uz = b.z - a.z, l2 = ux * ux + uz * uz;
                            const float t = l2 > 0.01f && l2 < 100 ? std::clamp(((p[0] - a.x) * ux + (p[2] - a.z) * uz) / l2, 0.0f, 1.0f) : 0.0f;
                            best = std::min(best, std::hypot(p[0] - a.x - t * ux, p[2] - a.z - t * uz));
                        }
                    }
            return best;
        };
        if (!way.empty())
            if (const scene::Model line = line_mask(made.mask, near); !line.meshes.empty()) line_ = std::make_unique<render::GpuModel>(ctx, line, true);
        size_t n = 0;
        if (line_)
            for (const auto& me : line_->meshes()) for (const auto& p : me.primitives) n += p.index_count / 3;
        LOG_INFO("Wet road: it dries: the cars' line of %zu points, %zu triangles", way.size(), n);
    }
    // The sky's mean colour where nothing else stands above the road.
    course::CourseModelOptions so;
    so.scenery = so.backdrop = so.course_line = false;
    so.sky = true;
    const scene::Model sky = course::build_course_model(course, so, "sky");
    double sum[3] = {}, texels = 0;
    for (const scene::Texture& t : sky.textures)
        for (size_t i = 0; i < t.rgba.size(); i += 7, ++texels)
            for (int k = 0; k < 3; ++k) sum[k] += double((t.rgba[i] >> (8 * k)) & 0xFF) / 255.0;
    if (texels > 0)
        for (int k = 0; k < 3; ++k) sky_[k] = float(sum[k] / texels);
    if (night) { // (as it is drawn: a night sky's vertices darken its picture)
        double by[3] = {}, n = 0;
        for (const scene::Mesh& m : sky.meshes)
            for (const scene::Primitive& p : m.primitives)
                for (u32 i = p.first_index; i < p.first_index + p.index_count && i < m.indices.size(); ++i, ++n)
                    for (int k = 0; k < 3; ++k) by[k] += double((m.vertices[m.indices[i]].color >> (8 * k)) & 0xFF) / (p.flags & scene::kVertexColor2x ? 128.0 : 255.0);
        if (n > 0)
            for (int k = 0; k < 3; ++k) sky_[k] *= float(std::min(1.0, by[k] / n)) * 0.6f;
    }
    size_t tris[2] = {};
    for (const scene::Mesh& m : mirror.meshes) tris[0] += m.indices.size() / 3;
    for (const scene::Mesh& m : mask.meshes) tris[1] += m.indices.size() / 3;
    LOG_INFO("Wet road: reflection made from the scenery: %zu triangles mirrored in %zu meshes (%zu of flat ground left out), %zu of road in %zu, sky %.2f %.2f %.2f (%.0f ms)", tris[0], mirror.meshes.size(), ground, tris[1], mask.meshes.size(),
             double(sky_[0]), double(sky_[1]), double(sky_[2]), double(SDL_GetTicksNS() - t0) / 1e6);
    finish(ctx, vfs);
    return true;
}

void WetRoad::set_wet(float water, float damp, float line, const float rgb[3]) {
    level_ = std::clamp(water, 0.0f, 1.0f), damp_level_ = std::clamp(damp, 0.0f, 1.0f), line_level_ = std::clamp(line, 0.0f, 1.0f);
    if (rgb)
        for (int k = 0; k < 3; ++k) sky_[k] = rgb[k];
    if (!damp_ || !mask_) return;
    // One picture a call at most, the one furthest from what it should be.
    const float now[3] = {level_, damp_level_, line_level_};
    int most = -1;
    float by = 1.0f / 96;
    for (int k = 0; k < 3; ++k)
        if (const float d = drawn_[k] < 0 ? 9 : std::fabs(now[k] - drawn_[k]); d >= by && (k != 2 || line_)) by = d, most = k;
    const auto make = [&](int k) {
        drawn_[k] = now[k];
        const std::vector<u32> px = film_texels(Film(k), now[k], level_);
        (k == kWater ? mask_ : k == kDamp ? damp_ : line_)->update_textures({{0, &px}});
    };
    if (by > 0.2f) { // (a run's start, a replay put elsewhere)
        for (int k = 0; k < 3; ++k)
            if (k != 2 || line_) make(k);
    } else if (most >= 0) make(most);
}

void WetRoad::finish(render::GpuContext& ctx, const Vfs& vfs) {
    mask_spheres_.clear();
    if (mask_) {
        const auto& meshes = mask_->meshes();
        mask_spheres_.reserve(meshes.size());
        for (const auto& m : meshes) {
            const render::Vec3 c = m.transform.transform_point(m.center);
            const float sx = render::length({m.transform.at(0, 0), m.transform.at(1, 0), m.transform.at(2, 0)});
            const float sy = render::length({m.transform.at(0, 1), m.transform.at(1, 1), m.transform.at(2, 1)});
            const float sz = render::length({m.transform.at(0, 2), m.transform.at(1, 2), m.transform.at(2, 2)});
            mask_spheres_.push_back({c, m.radius * std::max({sx, sy, sz})});
        }
    }
    // Blur passes: the buffer onto itself through an NDC quad (identity view and projection),
    // source shifted by -0.5 / +0.5 texel (GT3's sprites: UV 0 / 1 at the GS's pixels).
    for (int k = 0; k < 2; ++k) {
        float du = (k == 0 ? -0.5f : 0.5f) / float(p_.width), dv = (k == 0 ? -0.5f : 0.5f) / float(p_.height);
        blur_quad_[k] = make_quad(ctx, {render::Vec3{-1, 1, 0}, {1, 1, 0}, {1, -1, 0}, {-1, -1, 0}},
                                  {{{du, dv}, {1 + du, dv}, {1 + du, 1 + dv}, {du, 1 + dv}}}, 0xFFFFFFFFu, kQuadFlags);
    }
    // Streaks: race/reflection.img; the blend ignores the alpha (Cs + Cd), so the texels' is 1.
    if (p_.streaks)
        if (std::optional<Bytes> img = vfs.read("race/reflection.img")) try {
                Tex1 t = Tex1::parse(*img);
                GsMemory gs;
                t.upload(*img, gs);
                Tex1::Image im = t.decode(gs, 0);
                texture_pack::replace_decoded(*img, 0, im);
                scene::Model m;
                scene::Texture st;
                st.name = "reflection";
                st.width = im.width, st.height = im.height;
                st.rgba = std::move(im.rgba);
                for (u32& c : st.rgba) c |= 0xFF000000u;
                st.clamp_u = st.clamp_v = true;
                m.textures.push_back(std::move(st));
                scene::Mesh mesh;
                mesh.name = "streaks";
                streak_verts_.assign(size_t(kMaxStreaks) * 4, scene::Vertex{});
                for (size_t i = 0; i < streak_verts_.size(); ++i) // spread: the bounds never cull the item
                    streak_verts_[i].pos[0] = (i & 1) ? 5000.0f : -5000.0f, streak_verts_[i].color = 0;
                mesh.vertices = streak_verts_;
                for (u32 q = 0; q < u32(kMaxStreaks); ++q)
                    for (u32 k : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(q * 4 + k);
                scene::Primitive pr;
                pr.index_count = u32(mesh.indices.size());
                pr.texture = 0;
                pr.flags = scene::kAdditive | kQuadFlags;
                mesh.primitives.push_back(pr);
                m.meshes.push_back(std::move(mesh));
                m.compute_bounds();
                streaks_ = std::make_unique<render::GpuModel>(ctx, m);
            } catch (const std::exception& e) {
                LOG_WARN("Wet road: race/reflection.img: %s", e.what());
            }
    LOG_INFO("Wet road: reflection pass, mode 0x%02X, %dx%d buffer, %d blur pass(es), mask %s, cars %s, streaks %s", p_.mode,
             p_.width, p_.height, p_.blur, mask_ ? "yes" : "no", p_.cars ? "yes" : "no", streaks_ ? "yes" : "no");
}

void WetRoad::add_buffer_items(std::vector<render::DrawItem>& items, const render::Mat4& view, const render::Vec3& eye,
                               const std::vector<Car>& cars) {
    if (!reflection_) return;
    render::DrawItem refl{reflection_.get(), {}, 0};
    refl.nodes = reflection_vis_.visible(eye.x, eye.y, eye.z);
    if (far_ > 0) refl.draw_distance = far_;
    items.push_back(refl);
    if (!streaks_) return;
    // Eye-space basis (view rows: right, up, back).
    render::Vec3 right{view.at(0, 0), view.at(0, 1), view.at(0, 2)}, up{view.at(1, 0), view.at(1, 1), view.at(1, 2)},
        back{view.at(2, 0), view.at(2, 1), view.at(2, 2)};
    auto to_eye = [&](const render::Vec3& p) { return view.transform_point(p); };
    auto to_world = [&](const render::Vec3& q) { return eye + right * q.x + up * q.y + back * q.z; };
    auto xdir = [](const render::Mat4& m, const render::Vec3& d) {
        return render::Vec3{m.at(0, 0) * d.x + m.at(0, 1) * d.y + m.at(0, 2) * d.z,
                            m.at(1, 0) * d.x + m.at(1, 1) * d.y + m.at(1, 2) * d.z,
                            m.at(2, 0) * d.x + m.at(2, 1) * d.y + m.at(2, 2) * d.z};
    };
    auto byte = [](float x) { return u32(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f); };
    size_t n = 0;
    auto streak = [&](const Car& car, const CarLampRecord& l, float I) {
        if (n >= size_t(kMaxStreaks) || I <= 0) return;
        render::Mat4 m = car.mirror * car.model;
        render::Vec3 img = m.transform_point(l.pos);
        render::Vec3 p = to_eye(img);
        if (p.z + 0.5f > 0) return; // behind (or at) the eye: the camera looks down -z
        float len = render::length(p);
        if (len < 1e-3f) return;
        render::Vec3 axis = render::normalize(xdir(m, l.view_axis));
        render::Vec3 ae = {render::dot(right, axis), render::dot(up, axis), render::dot(back, axis)};
        float c = render::dot(ae, p) / len;
        if (c < 0) return;
        render::Vec3 q = p * ((p.z + 0.5f) / p.z); // 0.5 m towards the eye along the view ray
        float w = (p_.width_side + (p_.width_head_on - p_.width_side) * c) * l.a;
        float top = q.y + std::min(p_.cap, l.pos.y), bottom = q.y - p_.length;
        const float f = I * c * p_.streak_gain;
        u32 col = byte(l.rgb[0] * p_.streak_rgb[0] * f) | byte(l.rgb[1] * p_.streak_rgb[1] * f) << 8 |
                  byte(l.rgb[2] * p_.streak_rgb[2] * f) << 16 | 0xFF000000u;
        const render::Vec3 corners[4] = {{q.x + w, top, q.z}, {q.x - w, top, q.z}, {q.x - w, bottom, q.z}, {q.x + w, bottom, q.z}};
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}}; // u = 0 on the +x side, v = 0 at the top
        for (int k = 0; k < 4; ++k) {
            scene::Vertex& v = streak_verts_[n * 4 + size_t(k)];
            render::Vec3 wp = to_world(corners[k]);
            v.pos[0] = wp.x, v.pos[1] = wp.y, v.pos[2] = wp.z;
            v.normal[0] = back.x, v.normal[1] = back.y, v.normal[2] = back.z;
            v.uv[0] = uv[k][0], v.uv[1] = uv[k][1];
            v.color = col;
        }
        ++n;
    };
    for (const Car& car : cars) {
        if (!car.lamps) continue;
        for (const CarLampRecord& l : car.lamps->head) streak(car, l, 1.0f);
        if (car.k > 0)
            for (const CarLampRecord& l : car.lamps->brake) streak(car, l, l.fade ? car.k : (car.brake_now ? 1.0f : 0.0f));
        for (const CarLampRecord& l : car.lamps->tail) streak(car, l, 0.3f);
    }
    for (size_t i = n * 4; i < streak_verts_.size(); ++i) streak_verts_[i].color = 0; // unused: black (added: nothing)
    if (n == 0) return;
    streaks_->update_vertices(streak_verts_);
    items.push_back({streaks_.get(), {}, 0});
}

render::DrawOptions WetRoad::buffer_options(const render::DrawOptions& main) const {
    render::DrawOptions o = main;
    for (int i = 0; i < 3; ++i) o.clear[i] = sky_[i];
    o.clear[3] = 0;
    o.fixed_width = o.fixed_height = 0;
    o.cull = render::CullMode::None; // pre-mirrored scenery and mirrored cars
    o.quantize_rgb5 = false;
    o.sample_cull = true; // (most parts of the cars further off)
    // The buffer's fog: Env0 +0xC40 (the +0x60 layout; b >= 1 = none).
    o.fog = p_.fog_b < 1.0f;
    o.fog_gt3 = true;
    for (int i = 0; i < 3; ++i) o.fog_color[i] = p_.fog_rgb[size_t(i)];
    o.fog_start = p_.fog_a, o.fog_max = 1.0f - p_.fog_b;
    return o;
}

SDL_GPUTexture* WetRoad::render(render::View3D& v, const render::Mat4& view, const render::Mat4& proj,
                                const render::Vec3& eye, const std::vector<render::DrawItem>& items,
                                const render::DrawOptions& main) {
    if (!reflection_) return nullptr;
    SDL_GPUTexture* t = v.render_offscreen(0, p_.width, p_.height, view, proj, eye, items, buffer_options(main));
    if (!t) return nullptr;
    render::DrawOptions bo;
    for (float& c : bo.clear) c = 0;
    bo.fog = false;
    bo.frustum_cull = false;
    bo.sort_blended = false;
    if (smear_) {
        render::DrawItem it{smear_.get(), {}, 0};
        it.texture = t;
        it.in_order = true;
        return v.render_offscreen(1, p_.width, p_.height, {}, {}, {0, 0, 0}, {it}, bo);
    }
    for (int k = 0; k < p_.blur; ++k) {
        render::DrawItem it{blur_quad_[k & 1].get(), {}, 0};
        it.texture = t;
        it.gs_bilinear = true;
        it.wheel_steps = {float(p_.width), float(p_.height), 0, 0};
        t = v.render_offscreen(1 + (k & 1), p_.width, p_.height, {}, {}, {0, 0, 0}, {it}, bo);
        if (!t) return nullptr;
    }
    return t;
}

WetRoad::FrameQuads& WetRoad::frame_quads(const render::Frustum& fr) {
    auto same = [&](const render::Frustum& a) {
        return std::fabs(a.left - fr.left) < 1e-5f && std::fabs(a.right - fr.right) < 1e-5f &&
               std::fabs(a.down - fr.down) < 1e-5f && std::fabs(a.up - fr.up) < 1e-5f;
    };
    FrameQuads* q = nullptr;
    for (FrameQuads& c : quads_)
        if (c.clear && same(c.fr)) q = &c;
    if (!q) { // the least recently used pair
        q = quads_[0].used <= quads_[1].used ? &quads_[0] : &quads_[1];
        q->fr = fr;
        // Camera space (x right, y up, looking down -z), just past the 0.1 m near plane.
        const float d = 0.105f * 1.01f;
        const float l = fr.left * d, r = fr.right * d, b = fr.down * d, t = fr.up * d;
        const std::array<render::Vec3, 4> pos = {render::Vec3{l, t, -0.105f}, {r, t, -0.105f}, {r, b, -0.105f},
                                                 {l, b, -0.105f}};
        // The composite's net -0.5 texel shift: a GS pixel samples the scene at its integer position
        // (the buffer's XYOFFSET is whole pixels), so GT3's texels hold it half a texel up and left
        // of ours.
        float du = -0.5f / float(p_.width), dv = -0.5f / float(p_.height);
        q->dark = make_quad(*ctx_, pos, {{{0, 0}, {1, 0}, {1, 1}, {0, 1}}}, 0xFF000000u, scene::kAlphaBlend | kQuadFlags);
        q->clear = make_quad(*ctx_, pos, {{{0, 0}, {1, 0}, {1, 1}, {0, 1}}}, 0x00FFFFFFu, scene::kAlphaOnly | kQuadFlags);
        // Its colour: the settings' tint x gain (1 on Gran Turismo 3's courses: the picture as it is).
        u32 color = 0xFF000000u;
        for (int k = 0; k < 3; ++k)
            color |= u32(std::lround(std::clamp(p_.tint[size_t(k)] * p_.gain, 0.0f, 1.0f) * 255.0f)) << (8 * k);
        q->frame = make_quad(*ctx_, pos, {{{du, dv}, {1 + du, dv}, {1 + du, 1 + dv}, {du, 1 + dv}}}, color,
                             scene::kAlphaBlend | kQuadFlags);
    }
    q->used = ++quad_uses_;
    return *q;
}

bool WetRoad::mask_visible(const render::Mat4& view, const render::Mat4& proj, const render::Vec3& eye) const {
    if (!reflection_) return false;
    if (!mask_ || !mask_->valid()) return true;
    const std::vector<u16>* nodes = mask_vis_.visible(eye.x, eye.y, eye.z);
    if (nodes && nodes->empty()) return false;
    const render::Mat4 vp = proj * view;
    float planes[6][4];
    for (int i = 0; i < 4; ++i) {
        const float r0 = vp.at(0, i), r1 = vp.at(1, i), r2 = vp.at(2, i), r3 = vp.at(3, i);
        planes[0][i] = r3 + r0, planes[1][i] = r3 - r0, planes[2][i] = r3 + r1;
        planes[3][i] = r3 - r1, planes[4][i] = r2, planes[5][i] = r3 - r2;
    }
    for (int k = 0; k < 6; ++k) {
        const float l = std::sqrt(planes[k][0] * planes[k][0] + planes[k][1] * planes[k][1] + planes[k][2] * planes[k][2]);
        if (l > 0)
            for (int i = 0; i < 4; ++i) planes[k][i] /= l;
    }
    auto in_frustum = [&](const MaskSphere& ms) {
        for (int k = 0; k < 6; ++k)
            if (planes[k][0] * ms.center.x + planes[k][1] * ms.center.y + planes[k][2] * ms.center.z + planes[k][3] <
                -ms.radius)
                return false;
        return true;
    };
    if (!nodes) {
        for (const MaskSphere& ms : mask_spheres_)
            if (in_frustum(ms)) return true;
        return false;
    }
    for (u16 n : *nodes)
        for (u32 mi : mask_->node_meshes(n))
            if (mi < mask_spheres_.size() && in_frustum(mask_spheres_[mi])) return true;
    return false;
}

void WetRoad::add_damp_items(std::vector<render::DrawItem>& items, const render::Mat4& view, const render::Frustum& fr) {
    if (!damp_ || damp_level_ < 0.004f || !ctx_) return;
    FrameQuads& q = frame_quads(fr);
    if (!q.clear || !q.dark) return;
    const render::Mat4 cam = render::inverse(view);
    render::DrawItem it{q.clear.get(), cam, 0};
    it.in_order = it.frame_alpha = true;
    it.wet_stencil = 1;
    items.push_back(it);
    it = {damp_.get(), {}, 0};
    it.in_order = it.frame_alpha = it.guard_band = true;
    it.wet_stencil = 2;
    items.push_back(it);
    if (line_ && line_level_ > 0.004f) {
        it = {line_.get(), {}, 0};
        it.in_order = it.frame_alpha = it.fade_frame_alpha = true;
        items.push_back(it);
    }
    it = {q.dark.get(), cam, 0};
    it.in_order = it.no_fog = true;
    it.dest_alpha_blend = 1;
    it.wet_stencil = 3;
    items.push_back(it);
}

void WetRoad::add_frame_items(std::vector<render::DrawItem>& items, const render::Mat4& view, const render::Frustum& fr,
                              SDL_GPUTexture* buffer) {
    if (!reflection_) return;
    FrameQuads& q = frame_quads(fr);
    render::Mat4 cam = render::inverse(view); // camera -> world
    if (damp_) add_damp_items(items, view, fr);
    if (mask_) { // (without slot 13 the frame alpha the scenery left is the weight)
        render::DrawItem clr{q.clear.get(), cam, 0};
        clr.in_order = clr.frame_alpha = true;
        clr.wet_stencil = 1;
        items.push_back(clr);
        if (!buffer) return;
        render::DrawItem mk{mask_.get(), {}, 0};
        mk.in_order = mk.frame_alpha = mk.guard_band = true;
        mk.wet_stencil = 2;
        mk.nodes = mask_vis_.visible(cam.at(0, 3), cam.at(1, 3), cam.at(2, 3)); // (the camera's position)
        items.push_back(mk);
        if (line_ && line_level_ > 0.004f) {
            render::DrawItem dry{line_.get(), {}, 0};
            dry.in_order = dry.frame_alpha = dry.fade_frame_alpha = true;
            items.push_back(dry);
        }
        if (grazing_) {
            render::Mat4 at;
            for (int i = 0; i < 3; ++i) at.at(i, 3) = cam.at(i, 3);
            render::DrawItem g{grazing_.get(), at, 0};
            g.in_order = g.frame_alpha = g.scale_frame_alpha = true;
            items.push_back(g);
        }
    }
    if (!buffer) return;
    render::DrawItem comp{q.frame.get(), cam, 0};
    comp.in_order = true;
    comp.texture = buffer;
    comp.gs_bilinear = true;
    comp.wheel_steps = {float(p_.width), float(p_.height), 0, 0};
    comp.no_fog = true;
    comp.dest_alpha_blend = p_.mode == 0x54 ? 1 : 2;
    if (mask_) comp.wet_stencil = 3;
    items.push_back(comp);
    if (lights_) {
        comp.dest_alpha_blend = 2;
        items.push_back(comp);
    }
}

} // namespace gt3r::race
