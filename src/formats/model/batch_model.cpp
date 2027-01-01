#include "formats/model/batch_model.h"

#include <algorithm>
#include <cmath>
#include <bit>
#include <compare>
#include <map>
#include <numeric>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gt3r::model {

namespace {

constexpr u32 kReflects = scene::kAdditive | scene::kEnvironmentMap | scene::kUnlit | scene::kNoDepthWrite;
constexpr int kPad = 3;      // texels round each picture on the sheet, as its own sampler would read them
constexpr int kSide = 1024;  // the sheet's width
constexpr int kTallest = 2048;

// What a far car's primitive does with its texture's alpha, done on the sheet beforehand.
struct Alpha {
    bool solid = false;      // not tested: 255
    int under = -1, own = 0; // a reflection's: at or below `under`, `own` (scene::Primitive::under_ref, under_alpha)
    bool short_of_full = false; // nothing where it is full (kDestAlphaTest)
    auto operator<=>(const Alpha&) const = default;
    u32 of(u32 texel) const {
        int a = int(texel >> 24);
        if (solid) a = 255;
        if (a <= under) a = own;
        if (short_of_full && a == 255) a = 0;
        return (texel & 0xFFFFFFu) | u32(a) << 24;
    }
};

// The part of a texture its primitives read, in texels (past its edges: as its clamp or repeat goes on).
struct Piece {
    int texture = -1;
    bool clamp_u = false, clamp_v = false;
    Alpha alpha;
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    int at_x = 0, at_y = 0; // on the sheet
    bool packed = false;
    int w() const { return x1 - x0; }
    int h() const { return y1 - y0; }
};

int wrapped(int v, int n, bool clamp) { return clamp ? std::clamp(v, 0, n - 1) : ((v % n) + n) % n; }

// Drawn in any order among themselves: opaque, with depth.
bool solid(u32 f) {
    return !(f & (scene::kAlphaBlend | scene::kAdditive | scene::kMultiplyDest | scene::kAlphaFailBlend | scene::kNoDepthWrite |
                  scene::kAlphaOnly | scene::kDepthOnly | scene::kCoplanarOverlay | scene::kGlass | scene::kDestAlphaAdd | scene::kDestAlphaTest));
}
bool added(u32 f) { return (f & scene::kAdditive) && (f & scene::kNoDepthWrite) && !(f & (scene::kAlphaBlend | scene::kAlphaOnly | scene::kDepthOnly)); }

bool black(const float (&c)[3]) { return c[0] == 0 && c[1] == 0 && c[2] == 0; }

} // namespace

BatchResult batch_model(scene::Model& m) {
    BatchResult r;
    for (const scene::Mesh& me : m.meshes) r.before += me.primitives.size();
    r.after = r.before;
    if (r.before < 4) return r;

    // What of each texture is read.
    std::vector<int> same(m.textures.size()); // (the first texture with the same picture: each level has its own copy)
    for (size_t i = 0; i < m.textures.size(); ++i) {
        same[i] = int(i);
        const scene::Texture& t = m.textures[i];
        for (size_t k = 0; k < i && same[i] == int(i); ++k) {
            const scene::Texture& o = m.textures[k];
            if (same[k] == int(k) && o.width == t.width && o.height == t.height && o.clamp_u == t.clamp_u && o.clamp_v == t.clamp_v &&
                o.no_mips == t.no_mips && o.nearest == t.nearest && o.rgba.vec() == t.rgba.vec())
                same[i] = int(k);
        }
    }
    std::map<std::tuple<int, bool, bool, Alpha>, size_t> index;
    std::vector<Piece> pieces;
    const auto reflects = [](const scene::Primitive& p) { return (p.flags & kReflects) == kReflects && !p.env_kind; };
    // Whether its alpha test can stop any of it.
    std::vector<int> least(m.textures.size(), -1);
    const auto tested = [&](const scene::Primitive& p) {
        if (!(p.flags & scene::kAlphaTest)) return false;
        if (p.texture < 0 || p.alpha_ref >= 0.75f) return true;
        int& a = least[size_t(p.texture)];
        if (a < 0) {
            a = 255;
            for (const u32 c : m.textures[size_t(p.texture)].rgba.vec()) a = std::min(a, int(c >> 24));
        }
        return a < 240;
    };
    // (Lower levels only: the nearest keeps every pass as it is.)
    const auto alpha_of = [&](const scene::Primitive& p, int lod) {
        Alpha a;
        if (lod % kOtherState <= 0 || (p.flags & scene::kFrameAlpha)) return a;
        if (solid(p.flags)) a.solid = !tested(p);
        else if (reflects(p)) {
            if (p.under_ref >= 0) a.under = int(p.under_ref * 255.0f + 0.01f), a.own = int(p.under_alpha * 255.0f + 0.5f);
            a.short_of_full = (p.flags & scene::kDestAlphaTest) != 0;
        }
        return a;
    };
    const auto piece_of = [&](const scene::Primitive& p, int lod) -> size_t {
        const int texture = same[size_t(p.texture)];
        const scene::Texture& t = m.textures[size_t(texture)];
        const Alpha alpha = alpha_of(p, lod);
        const bool cu = t.clamp_u || (p.flags & scene::kClampU), cv = t.clamp_v || (p.flags & scene::kClampV);
        const auto [it, fresh] = index.emplace(std::tuple{texture, cu, cv, alpha}, pieces.size());
        if (fresh) pieces.push_back({texture, cu, cv, alpha});
        return it->second;
    };
    // (One drawn from smaller copies of its picture far off stays by itself: on the sheet they would take in its neighbours.)
    const auto good = [&](const scene::Primitive& p) {
        if (p.texture < 0) return true;
        if (size_t(p.texture) >= m.textures.size()) return false;
        const scene::Texture& t = m.textures[size_t(p.texture)];
        return t.no_mips && !t.nearest && t.width && t.rgba.vec().size() >= size_t(t.width) * t.height;
    };
    for (const scene::Mesh& me : m.meshes)
        for (const scene::Primitive& p : me.primitives) {
            if (p.texture < 0 || !good(p) || p.env_kind) continue;
            Piece& q = pieces[piece_of(p, me.lod)];
            const scene::Texture& t = m.textures[size_t(p.texture)];
            for (u32 i = p.first_index; i < p.first_index + p.index_count && i < me.indices.size(); ++i) {
                const scene::Vertex& v = me.vertices[me.indices[i]];
                const float x = std::clamp(v.uv[0], -64.0f, 64.0f) * float(t.width), y = std::clamp(v.uv[1], -64.0f, 64.0f) * float(t.height);
                q.x0 = std::min(q.x0, int(std::floor(x))), q.x1 = std::max(q.x1, int(std::ceil(x)));
                q.y0 = std::min(q.y0, int(std::floor(y))), q.y1 = std::max(q.y1, int(std::ceil(y)));
            }
        }
    // Onto the sheet, the tallest first, in rows.
    std::vector<size_t> order(pieces.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return std::pair(pieces[b].h(), a) < std::pair(pieces[a].h(), b); });
    int x = 8 + kPad, y = 0, row = 8 + kPad; // (white for what has no texture: the first 8 x 8)
    for (const size_t i : order) {
        Piece& q = pieces[i];
        const scene::Texture& t = m.textures[size_t(q.texture)];
        q.x1 = std::max(q.x1, q.x0 + 1), q.y1 = std::max(q.y1, q.y0 + 1);
        const int w = q.w() + 2 * kPad, h = q.h() + 2 * kPad;
        if (w > kSide || s64(q.w()) * q.h() > 4 * s64(t.width) * t.height + 16384) continue; // (repeated many times over: as it is)
        if (x + w > kSide) y += row, x = 0, row = 0;
        if (y + h > kTallest) continue;
        q.at_x = x + kPad, q.at_y = y + kPad, q.packed = true;
        x += w, row = std::max(row, h);
    }
    const int tall = y + row;
    const int height = (tall + 15) & ~15;
    scene::Texture sheet;
    sheet.name = m.name + "_sheet";
    sheet.width = kSide, sheet.height = u32(height);
    sheet.clamp_u = sheet.clamp_v = true;
    std::vector<u32> px(size_t(kSide) * size_t(height), 0);
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) px[size_t(j) * kSide + size_t(i)] = 0xFFFFFFFFu;
    for (const Piece& q : pieces) {
        if (!q.packed) continue;
        const scene::Texture& t = m.textures[size_t(q.texture)];
        const std::vector<u32>& in = t.rgba.vec();
        const bool as_is = q.alpha == Alpha{};
        // Across: the texels in the picture at once, those past its edges one by one.
        const int from = std::clamp(-q.x0, -kPad, q.w() + kPad), to = std::clamp(int(t.width) - q.x0, from, q.w() + kPad);
        for (int j = -kPad; j < q.h() + kPad; ++j) {
            const u32* line = in.data() + size_t(wrapped(q.y0 + j, int(t.height), q.clamp_v)) * t.width;
            u32* out = px.data() + size_t(q.at_y + j) * kSide + size_t(q.at_x);
            const auto edge = [&](int i) { out[i] = line[wrapped(q.x0 + i, int(t.width), q.clamp_u)]; };
            for (int i = -kPad; i < from; ++i) edge(i);
            std::copy(line + q.x0 + from, line + q.x0 + to, out + from);
            for (int i = to; i < q.w() + kPad; ++i) edge(i);
            if (!as_is)
                for (int i = -kPad; i < q.w() + kPad; ++i) out[i] = q.alpha.of(out[i]);
        }
    }
    sheet.no_mips = true;
    sheet.rgba = std::move(px);
    const int sheet_index = int(m.textures.size());

    struct Group {
        scene::Primitive like; // what its primitives share (no indices)
        std::vector<u32> indices;
        int layer = 0; // (the solid ones: drawn in this order)
    };
    // The solid primitives (or a far car's blended ones) a level has so far, by the points they use. One that lies on another's very points (a plate's
    // letters on the plate) shows because it comes after it: it stays a layer above.
    struct Stacked {
        std::unordered_map<u64, std::vector<u32>> at;
        std::vector<std::pair<int, scene::Primitive>> made; // (layer, what it joined)
        int layer_of(const std::vector<u64>& points, const scene::Primitive& like) {
            int layer = 0;
            for (size_t i = 0; i + 2 < points.size(); i += 3) {
                const auto a = at.find(points[i]), b = at.find(points[i + 1]), c = at.find(points[i + 2]);
                if (a == at.end() || b == at.end() || c == at.end()) continue;
                for (const u32 k : a->second)
                    if (std::binary_search(b->second.begin(), b->second.end(), k) && std::binary_search(c->second.begin(), c->second.end(), k))
                        layer = std::max(layer, made[k].first + (made[k].second == like ? 0 : 1));
            }
            for (const u64 p : points)
                if (std::vector<u32>& v = at[p]; v.empty() || v.back() != u32(made.size())) v.push_back(u32(made.size()));
            made.push_back({layer, like});
            return layer;
        }
    };
    std::vector<scene::Mesh> made;
    std::vector<int> lods;
    for (const scene::Mesh& me : m.meshes)
        if (std::find(lods.begin(), lods.end(), me.lod) == lods.end()) lods.push_back(me.lod);
    for (const int lod : lods) {
        scene::Mesh out;
        out.lod = lod;
        std::vector<Group> first, then, last; // the solid ones, the rest in order; a far car's reflections, after its glass
        const bool far_off = lod % kOtherState > 0;
        Stacked stacked, stacked_then;
        for (const scene::Mesh& me : m.meshes) {
            if (me.lod != lod) continue;
            if (out.name.empty()) out.name = me.name, out.node = me.node;
            const auto& T = me.transform;
            std::map<std::tuple<u32, int, u32, bool>, u32> vertices; // (vertex, piece, colour, full alpha) -> its new one
            for (const scene::Primitive& p : me.primitives) {
                if (!p.index_count || p.first_index + size_t(p.index_count) > me.indices.size()) continue;
                scene::Primitive like = p;
                like.first_index = like.index_count = 0, like.recipe = -1;
                if (p.texture >= 0 && size_t(p.texture) < same.size()) like.texture = same[size_t(p.texture)];
                int piece = -2; // its texture as it is
                float colour[3] = {1, 1, 1};
                bool opaque = false; // its vertices' alpha: full
                if (good(p) && !p.env_kind) {
                    if (p.texture < 0) piece = -1;
                    else if (const size_t k = piece_of(p, lod); pieces[k].packed) piece = int(k);
                }
                if (piece >= -1) {
                    like.texture = sheet_index;
                    like.flags &= ~(scene::kClampU | scene::kClampV);
                    for (float& f : like.uv_region) f = 0;
                    if (far_off && !(p.flags & scene::kFrameAlpha)) {
                        if (solid(p.flags) && !tested(p)) like.flags &= ~scene::kAlphaTest, opaque = true;
                        if (reflects(p)) like.flags &= ~scene::kDestAlphaTest, like.under_ref = -1, like.under_alpha = 0;
                        else if ((p.flags & scene::kAlphaBlend) && !(p.flags & scene::kAdditive)) like.flags |= scene::kNoDepthWrite;
                        like.flags &= ~scene::kGlass;
                    }
                    if (reflects(p) && !(p.flags & scene::kVertexColor2x)) { // (its colours at the other scale: all alike)
                        like.flags |= scene::kVertexColor2x;
                        for (float& c : colour) c = 128.0f / 255.0f;
                    }
                    if (p.material.valid && !(p.flags & scene::kUnlit)) {
                        scene::Material& mt = like.material;
                        float scale = piece < 0 ? 128.0f / 255.0f : 1.0f; // (View3D: what has no texture shows its light at that)
                        // A matt one's colour: into the vertices, under a white material.
                        mt.shininess = black(mt.specular) ? 0.0f : mt.shininess < 6 ? 4.0f : mt.shininess < 12 ? 8.0f : 16.0f; // (View3D's put_material)
                        if (far_off && std::max({mt.specular[0], mt.specular[1], mt.specular[2]}) < 0.25f)
                            mt.specular[0] = mt.specular[1] = mt.specular[2] = mt.shininess = 0;
                        if (far_off && mt.shininess <= 0)
                            for (int k = 0; k < 3; ++k) mt.ambient[k] = mt.diffuse[k] = std::min(0.5f * (mt.ambient[k] + mt.diffuse[k]), 1.0f);
                        bool matt = black(mt.specular) && black(mt.emission) && black(mt.lamp_emission) && !mt.specular_local;
                        for (int k = 0; k < 3; ++k) matt = matt && mt.ambient[k] == mt.diffuse[k] && mt.diffuse[k] >= 0 && mt.diffuse[k] <= 1;
                        if (matt) {
                            for (int k = 0; k < 3; ++k) colour[k] = mt.diffuse[k], mt.ambient[k] = mt.diffuse[k] = 1;
                        }
                        for (float& c : colour) c *= scale;
                    } else if (p.flags & scene::kUnlit && !(p.flags & scene::kEnvironmentMap))
                        like.material = {};
                }
                std::vector<Group>& to = solid(p.flags) ? first : far_off && piece >= -1 && reflects(p) ? last : then;
                Group* g = nullptr;
                int layer = 0;
                if (&to == &first || (&to == &then && far_off)) {
                    std::vector<u64> points(p.index_count);
                    for (u32 i = 0; i < p.index_count; ++i) {
                        const float(&v)[3] = me.vertices[me.indices[p.first_index + i]].pos;
                        u64 h = 0;
                        for (size_t k = 0; k < 3; ++k)
                            h = (h ^ std::bit_cast<u32>(T[k] * v[0] + T[4 + k] * v[1] + T[8 + k] * v[2] + T[12 + k] + 0.0f)) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
                        points[i] = h;
                    }
                    layer = (&to == &first ? stacked : stacked_then).layer_of(points, like);
                }
                if (&to != &then || far_off) {
                    for (Group& q : to)
                        if (q.layer == layer && q.like == like) g = &q;
                } else
                    for (size_t i = to.size(); i-- > 0;) {
                        if (to[i].like == like) {
                            g = &to[i];
                            break;
                        }
                        if (!added(to[i].like.flags) || !added(like.flags)) break; // (added light in any order, the rest in its own)
                    }
                if (!g) to.push_back({like, {}, layer}), g = &to.back();
                u32 tint = 0;
                for (int k = 0; k < 3; ++k) tint |= u32(std::lround(colour[k] * 255.0f)) << (8 * k);
                for (u32 i = p.first_index; i < p.first_index + p.index_count; ++i) {
                    const u32 from = me.indices[i];
                    const auto [it, fresh] = vertices.emplace(std::tuple{from, piece, tint, opaque}, u32(out.vertices.size()));
                    if (fresh) {
                        scene::Vertex v = me.vertices[from];
                        const float a[3] = {v.pos[0], v.pos[1], v.pos[2]}, n[3] = {v.normal[0], v.normal[1], v.normal[2]};
                        for (size_t k = 0; k < 3; ++k) {
                            v.pos[k] = T[k] * a[0] + T[4 + k] * a[1] + T[8 + k] * a[2] + T[12 + k];
                            v.normal[k] = T[k] * n[0] + T[4 + k] * n[1] + T[8 + k] * n[2];
                        }
                        if (piece == -1) v.uv[0] = 4.0f / float(kSide), v.uv[1] = 4.0f / float(height);
                        else if (piece >= 0) {
                            const Piece& q = pieces[size_t(piece)];
                            const scene::Texture& t = m.textures[size_t(q.texture)];
                            v.uv[0] = (v.uv[0] * float(t.width) - float(q.x0) + float(q.at_x)) / float(kSide);
                            v.uv[1] = (v.uv[1] * float(t.height) - float(q.y0) + float(q.at_y)) / float(height);
                        }
                        u32 c = opaque ? 0xFF000000u : v.color & 0xFF000000u;
                        for (int k = 0; k < 3; ++k) c |= u32(std::lround(float((v.color >> (8 * k)) & 0xFF) * colour[k])) << (8 * k);
                        v.color = c;
                        out.vertices.push_back(v);
                    }
                    g->indices.push_back(it->second);
                }
            }
        }
        // A far car's solid ones without a test join those with one and the same paint (their alpha is full).
        if (far_off)
            for (size_t i = 0; i < first.size(); ++i) {
                if (!(first[i].like.flags & scene::kAlphaTest) || first[i].like.texture != sheet_index) continue;
                scene::Primitive plain = first[i].like;
                plain.flags &= ~scene::kAlphaTest;
                for (size_t k = 0; k < first.size(); ++k)
                    if (k != i && first[k].layer == first[i].layer && first[k].like == plain) {
                        first[i].indices.insert(first[i].indices.end(), first[k].indices.begin(), first[k].indices.end());
                        first.erase(first.begin() + ptrdiff_t(k));
                        if (k < i) --i;
                        break;
                    }
            }
        for (std::vector<Group>* part : {&first, &then})
            std::stable_sort(part->begin(), part->end(), [](const Group& a, const Group& b) { return a.layer < b.layer; });
        for (std::vector<Group>* part : {&first, &then, &last})
            for (Group& g : *part) {
                g.like.first_index = u32(out.indices.size()), g.like.index_count = u32(g.indices.size());
                out.indices.insert(out.indices.end(), g.indices.begin(), g.indices.end());
                out.primitives.push_back(g.like);
            }
        if (!out.primitives.empty()) made.push_back(std::move(out));
    }
    r.after = 0;
    for (const scene::Mesh& me : made) r.after += me.primitives.size();
    r.sheet_width = kSide, r.sheet_height = u32(height);
    m.meshes = std::move(made);
    // The textures on the sheet are not needed by themselves any more.
    std::vector<bool> used(m.textures.size() + 1, false);
    for (const scene::Mesh& me : m.meshes)
        for (const scene::Primitive& p : me.primitives)
            if (p.texture >= 0) used[size_t(p.texture)] = true;
    m.textures.push_back(std::move(sheet));
    std::vector<int> moved(m.textures.size(), -1);
    std::vector<scene::Texture> kept;
    for (size_t i = 0; i < m.textures.size(); ++i)
        if (used[i]) moved[i] = int(kept.size()), kept.push_back(std::move(m.textures[i]));
    for (scene::Mesh& me : m.meshes)
        for (scene::Primitive& p : me.primitives)
            if (p.texture >= 0) p.texture = moved[size_t(p.texture)];
    m.textures = std::move(kept);
    return r;
}

} // namespace gt3r::model
