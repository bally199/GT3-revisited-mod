// A car's primitives joined for a console or a phone (formats/model/batch_model.h): fewer of them, each corner still on
// its own texel in its own paint, what lies on another's very points still after it.

#include "test_framework.h"

#include "formats/model/batch_model.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace gt3r;

namespace {

scene::Texture plain(u32 w, u32 h, u32 color, bool no_mips = true) {
    scene::Texture t;
    t.width = w, t.height = h, t.no_mips = no_mips;
    std::vector<u32> px;
    for (u32 i = 0; i < w * h; ++i) px.push_back(color ^ (i & 7));
    t.rgba = std::move(px);
    return t;
}

// A quad at height y from x to x + 1.
void quad(scene::Mesh& m, float x, float y, int texture, u32 flags, float paint) {
    const u32 v = u32(m.vertices.size());
    for (int k = 0; k < 4; ++k) {
        scene::Vertex c{};
        c.pos[0] = x + float(k & 1), c.pos[1] = y, c.pos[2] = float(k >> 1);
        c.normal[1] = 1, c.uv[0] = float(k & 1), c.uv[1] = float(k >> 1);
        m.vertices.push_back(c);
    }
    scene::Primitive p;
    p.first_index = u32(m.indices.size()), p.index_count = 6, p.texture = texture, p.flags = flags;
    for (const u32 i : {0u, 1u, 2u, 2u, 1u, 3u}) m.indices.push_back(v + i);
    if (!(flags & scene::kUnlit)) {
        p.material.valid = true;
        for (int k = 0; k < 3; ++k) p.material.ambient[k] = p.material.diffuse[k] = paint;
    }
    m.primitives.push_back(p);
}

// The texel in the middle of a primitive's triangle and the paint on it.
u32 texel(const scene::Model& m, const scene::Mesh& me, u32 at) {
    float u = 0, v = 0;
    for (u32 k = 0; k < 3; ++k) u += me.vertices[me.indices[at + k]].uv[0] / 3, v += me.vertices[me.indices[at + k]].uv[1] / 3;
    int texture = -1;
    for (const scene::Primitive& p : me.primitives)
        if (at >= p.first_index && at < p.first_index + p.index_count) texture = p.texture;
    const scene::Texture& t = m.textures[size_t(texture)];
    return t.rgba.vec()[size_t(v * float(t.height)) * t.width + size_t(u * float(t.width))];
}

} // namespace

TEST(batch_model_joins) {
    scene::Model m;
    m.textures = {plain(32, 16, 0xFF112233u), plain(16, 16, 0xFF445566u), plain(32, 16, 0xFF112233u), plain(64, 64, 0xFF778899u, false)};
    for (const int lod : {0, 1}) {
        scene::Mesh me;
        me.name = "body", me.lod = lod;
        quad(me, 0, 0, 0, 0, 1.0f);
        quad(me, 1, 0, 1, 0, 0.5f);
        quad(me, 2, 0, 2, 0, 0.25f);
        quad(me, 3, 0, 3, 0, 1.0f);              // drawn from smaller copies far off: by itself
        quad(me, 1, 0, 0, 0, 1.0f);              // on the second one's very points
        quad(me, 4, 0, -1, scene::kUnlit, 1.0f); // no texture, no light
        m.meshes.push_back(me);
    }
    const scene::Model before = m;
    const model::BatchResult r = model::batch_model(m);
    CHECK(r.before == 12);
    CHECK(r.after == 6); // (a level: the sheet's lit ones, the one by itself, the unlit)
    CHECK(m.meshes.size() == 2);
    CHECK(m.textures.size() == 2);
    for (size_t l = 0; l < m.meshes.size(); ++l) {
        const scene::Mesh &a = before.meshes[l], &b = m.meshes[l];
        CHECK(a.lod == b.lod);
        CHECK(a.indices.size() == b.indices.size());
        // Each of the first three quads: its texel and its paint, at its place.
        for (u32 q = 0; q < 3; ++q) {
            bool found = false;
            for (u32 i = 0; i + 2 < b.indices.size() && !found; i += 6) {
                if (b.vertices[b.indices[i]].pos[0] != float(q)) continue;
                found = true;
                CHECK(texel(m, b, i) == texel(before, a, q * 6));
                const u32 paint = b.vertices[b.indices[i]].color & 0xFF;
                CHECK(paint == (q == 0 ? 255u : q == 1 ? 128u : 64u));
            }
            CHECK(found);
        }
        // The last one on the second's points is still the one that shows.
        u32 first = ~0u, last = 0;
        for (u32 i = 0; i + 2 < b.indices.size(); i += 6)
            if (b.vertices[b.indices[i]].pos[0] == 1.0f) first = std::min(first, i), last = i;
        CHECK(first < last);
        CHECK((b.vertices[b.indices[last]].color & 0xFF) == 255u);
    }
}

// One in another state above one of the first state's: the first state's own, later ones do not go under it.
TEST(batch_model_keeps_layers) {
    scene::Model m;
    m.textures = {plain(16, 16, 0xFF102030u)};
    scene::Mesh me;
    me.lod = 2;
    quad(me, 0, 0, 0, 0, 1.0f);
    quad(me, 1, 0, 0, 0, 1.0f);
    quad(me, 0, 0, 0, 0, 1.0f);
    me.primitives[2].material.emission[0] = 1; // (its own state)
    quad(me, 0, 0, 0, 0, 0.5f);                // the first state's again, over it
    m.meshes.push_back(me);
    model::batch_model(m);
    CHECK(m.meshes.size() == 1);
    const scene::Mesh& b = m.meshes[0];
    CHECK(b.primitives.size() == 3);
    CHECK(b.primitives[0].index_count == 12 && b.primitives[1].index_count == 6 && b.primitives[2].index_count == 6);
    CHECK(b.primitives[1].material.emission[0] == 1);
}
