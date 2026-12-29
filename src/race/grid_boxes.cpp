#include "race/grid_boxes.h"

#include <algorithm>
#include <cmath>

namespace gt3r::race {

namespace {

// Measured on Trial Mountain's paint: the bar 3.3 m across, 2.6 m ahead of the place, the ticks 1 m back.
constexpr float kHalfWidth = 1.65f, kAhead = 2.6f, kBar = 0.16f, kTick = 1.0f, kTickWidth = 0.32f;
constexpr float kPiece = 0.4f;  // the paint follows the road in pieces of at most this
constexpr float kLift = 0.012f; // above it (metres)

// Worn white paint, 64 x 64 texels to 1.6 m: brighter and duller grains, some of the road showing through.
scene::Texture worn_paint() {
    scene::Texture t;
    t.name = "grid_paint";
    t.width = t.height = 64;
    std::vector<u32> px(64 * 64);
    u32 r = 0x2545F491u;
    auto next = [&] { return r ^= r << 13, r ^= r >> 17, r ^= r << 5; };
    std::vector<float> coarse(17 * 17);
    for (float& c : coarse) c = float(next() & 0xFFFF) / 65535.0f;
    for (int i = 0; i < 17; ++i) coarse[size_t(i * 17 + 16)] = coarse[size_t(i * 17)], coarse[size_t(16 * 17 + i)] = coarse[size_t(i)]; // (it repeats)
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const float fx = float(x & 3) / 4, fy = float(y & 3) / 4;
            const size_t c = size_t((y >> 2) * 17 + (x >> 2));
            const float soft = (coarse[c] * (1 - fx) + coarse[c + 1] * fx) * (1 - fy) + (coarse[c + 17] * (1 - fx) + coarse[c + 18] * fx) * fy;
            const float fine = float(next() & 0xFFFF) / 65535.0f;
            const float white = 0.80f + 0.14f * fine, worn = std::clamp(1.25f - 0.75f * soft - 0.25f * fine, 0.35f, 1.0f);
            const auto b = [](float v) { return u32(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
            px[size_t(y * 64 + x)] = b(white) | b(white * 0.985f) << 8 | b(white * 0.94f) << 16 | b(worn) << 24;
        }
    t.rgba = std::move(px);
    return t;
}

} // namespace

scene::Model GridBoxes::build(const std::vector<Place>& places, const Ground& ground) {
    scene::Model m;
    m.name = "grid_boxes";
    scene::Mesh mesh;
    mesh.name = "grid_boxes";
    // A strip of paint from `a` to `b` (metres ahead and to the right of the place), `width` wide, as pieces on the road.
    auto strip = [&](const Place& p, const float (&a)[2], const float (&b)[2], float width) {
        const render::Vec3 f = p.forward, right{-f.z, 0, f.x};
        const float dx = b[0] - a[0], dy = b[1] - a[1], length = std::sqrt(dx * dx + dy * dy);
        const int n = std::max(1, int(std::ceil(length / kPiece)));
        const float ux = dx / length, uy = dy / length; // along; across is (-uy, ux)
        for (int i = 0; i < n; ++i) {
            scene::Vertex v[4];
            bool on = true;
            for (int k = 0; k < 4 && on; ++k) {
                const float along = length * float(i + (k == 1 || k == 2)) / float(n), across = (k >= 2 ? 0.5f : -0.5f) * width;
                const float ahead = a[0] + ux * along - uy * across, side = a[1] + uy * along + ux * across;
                const float x = p.pos.x + f.x * ahead + right.x * side, z = p.pos.z + f.z * ahead + right.z * side;
                float h = 0;
                render::Vec3 light{1, 1, 1};
                on = ground(x, z, p.pos.y + 1.0f, h, light) && std::fabs(h - p.pos.y) < 1.0f;
                const auto c = [](float l) { return u32(std::lround(std::clamp(l, 0.0f, 1.0f) * 255)); };
                v[k].pos[0] = x, v[k].pos[1] = h + kLift, v[k].pos[2] = z;
                v[k].normal[1] = 1;
                v[k].uv[0] = x / 1.6f, v[k].uv[1] = z / 1.6f;
                v[k].color = c(light.x) | c(light.y) << 8 | c(light.z) << 16 | 0xFF000000u;
            }
            if (!on) continue;
            const u32 first = u32(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
            for (const u32 k : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(first + k);
        }
    };
    for (const Place& p : places) {
        strip(p, {kAhead, -kHalfWidth}, {kAhead, kHalfWidth}, kBar);
        for (const float side : {-1.0f, 1.0f}) {
            const float at = side * (kHalfWidth - kTickWidth / 2);
            strip(p, {kAhead - kBar / 2, at}, {kAhead - kBar / 2 - kTick, at}, kTickWidth);
        }
    }
    if (mesh.indices.empty()) return m;
    m.textures.push_back(worn_paint());
    scene::Primitive q;
    q.index_count = u32(mesh.indices.size());
    q.texture = 0;
    q.flags = scene::kAlphaBlend | scene::kUnlit | scene::kNoDepthWrite | scene::kDoubleSided | scene::kCoplanarOverlay | scene::kKeepAlpha;
    mesh.primitives.push_back(q);
    m.meshes.push_back(std::move(mesh));
    m.compute_bounds();
    return m;
}

void GridBoxes::load(render::GpuContext& ctx, const std::vector<Place>& places, const Ground& ground) {
    gpu_.reset();
    const scene::Model m = build(places, ground);
    if (!m.meshes.empty()) gpu_ = std::make_unique<render::GpuModel>(ctx, m);
}

void GridBoxes::add_items(std::vector<render::DrawItem>& items) const {
    if (!gpu_) return;
    items.push_back({gpu_.get(), {}, 0});
}

} // namespace gt3r::race
