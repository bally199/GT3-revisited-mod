#include "formats/course/night.h"

#include "base/bytes.h"
#include "formats/course/night_mounts.h"
#include "formats/model/gtm1.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <sstream>
#include <unordered_map>

namespace gt3r::course {

namespace {

u32 mix(u32 a, u32 b) {
    u32 h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15, h *= 0x7FEB352Du;
    h ^= h >> 14, h *= 0x846CA68Bu;
    return h ^ (h >> 16);
}
float unit(u32 h) { return float(h >> 8) / 16777216.0f; }

float number(const std::string& v, float lo, float hi, const char* what) {
    char* end = nullptr;
    const float f = std::strtof(v.c_str(), &end);
    if (v.empty() || *end || !(f >= lo && f <= hi)) throw FormatError(std::string("[light] ") + what + " is not '" + v + "'");
    return f;
}

std::array<float, 3> colour(const std::string& v, const char* what) {
    std::string s = v;
    std::replace(s.begin(), s.end(), ',', ' ');
    std::istringstream in(s);
    std::array<float, 3> c{};
    std::string word;
    for (float& x : c) {
        if (!(in >> word)) throw FormatError(std::string("[light] ") + what + " is three numbers");
        x = number(word, 0, 4, what);
    }
    if (in >> word) throw FormatError(std::string("[light] ") + what + " is three numbers");
    return c;
}

// The light on a place: the night's, and the lamps' near it.
class Light {
public:
    Light(const NightLook& look, const std::vector<NightLamp>& lamps) : look_(look) {
        for (const NightLamp& l : lamps) cells_[cell(l.pos[0], l.pos[2])].push_back(&l);
    }
    // The lamps' light at p (black where none reaches).
    std::array<float, 3> lamps(const float p[3]) const {
        std::array<float, 3> sum{};
        if (cells_.empty()) return sum;
        const int cx = int(std::floor(p[0] / kCell)), cz = int(std::floor(p[2] / kCell));
        for (int z = cz - 1; z <= cz + 1; ++z)
            for (int x = cx - 1; x <= cx + 1; ++x) {
                const auto it = cells_.find(key(x, z));
                if (it == cells_.end()) continue;
                for (const NightLamp* l : it->second) {
                    const float dx = l->pos[0] - p[0], dy = l->pos[1] - p[1], dz = l->pos[2] - p[2], d2 = dx * dx + dy * dy + dz * dz;
                    const float r2 = l->reach * l->reach;
                    if (d2 >= r2) continue;
                    const float fall = 1 - d2 / r2;
                    float f = fall * fall;
                    if (l->post) { // down and out: most below it, little beside and above its head
                        const float d = std::sqrt(d2) + 1e-3f;
                        f *= std::clamp(dy / d * 0.85f + 0.15f, 0.0f, 1.0f) * std::min(1.0f, 130.0f / (d2 + 20.0f) + 0.15f);
                    } else
                        f *= std::min(1.0f, 22.0f / (d2 + 8.0f)) * 0.8f;
                    for (int k = 0; k < 3; ++k) sum[size_t(k)] += f * l->rgb[k];
                }
            }
        for (float& c : sum) c = std::min(c * look_.lamp_light, 1.5f);
        return sum;
    }

private:
    static constexpr float kCell = 75; // (a lamp's farthest reach)
    static s64 key(int x, int z) { return s64(x) << 32 | u32(z); }
    static s64 cell(float x, float z) { return key(int(std::floor(x / kCell)), int(std::floor(z / kCell))); }
    const NightLook& look_;
    std::unordered_map<s64, std::vector<const NightLamp*>> cells_;
};

// A front's picture at night: its wall in the night's light, its panes lit or dark (`seed`: which). `glass`: a picture of
// panes alone, clear between them.
scene::Texture front(const scene::Texture& t, const NightLook& look, float threshold, u32 seed, bool glass) {
    scene::Texture out = t;
    out.name += "_night" + std::to_string(seed);
    const int w = int(t.width), h = int(t.height);
    const std::vector<u32>& in = t.rgba.vec();
    std::vector<u32> px = in;
    std::vector<int> part(in.size(), -1);
    auto rgb = [&](size_t i, int k) { return float((in[i] >> (8 * k)) & 0xFF) / 255.0f; };
    auto pane = [&](size_t i) {
        const float r = rgb(i, 0), g = rgb(i, 1), b = rgb(i, 2);
        if (glass) return (in[i] >> 24) > 5;
        if (threshold < 0) return b > r + 0.07f && b > 0.12f;
        return (r + g + b) / 3 < threshold;
    };
    std::vector<size_t> stack;
    int parts = 0;
    std::vector<int> size;
    for (size_t i = 0; i < in.size(); ++i) {
        if (part[i] >= 0 || !pane(i)) continue;
        part[i] = parts, stack.assign(1, i), size.push_back(0);
        while (!stack.empty()) {
            const size_t at = stack.back();
            stack.pop_back(), ++size.back();
            const int x = int(at) % w, y = int(at) / w;
            const int nx[4] = {x - 1, x + 1, x, x}, ny[4] = {y, y, y - 1, y + 1};
            for (int k = 0; k < 4; ++k) {
                if (nx[k] < 0 || ny[k] < 0 || nx[k] >= w || ny[k] >= h) continue;
                const size_t n = size_t(ny[k]) * size_t(w) + size_t(nx[k]);
                if (part[n] < 0 && pane(n)) part[n] = parts, stack.push_back(n);
            }
        }
        ++parts;
    }
    const int least = std::max(3, w * h / 400), large = w * h / 9;
    const int cell_w = std::max(4, w / 8), cell_h = std::max(4, h / 6);
    for (size_t i = 0; i < in.size(); ++i) {
        const int p = part[i], x = int(i) % w, y = int(i) / w;
        u32 alpha = in[i] & 0xFF000000u;
        float c[3];
        if (p >= 0 && size[size_t(p)] >= least) {
            // (A pane as big as the front is many: taken in cells.)
            const u32 id = size[size_t(p)] > large ? mix(seed * 977 + u32(p), u32(y / cell_h) * 64 + u32(x / cell_w)) : mix(seed * 977 + 5, u32(p));
            if (unit(id) < look.windows) {
                static constexpr float kinds[4][3] = {{1.0f, 0.86f, 0.60f}, {1.0f, 0.93f, 0.78f}, {0.86f, 0.95f, 1.0f}, {1.0f, 0.72f, 0.40f}};
                const float* k = kinds[mix(id, 3) & 3];
                const float grain = 0.80f + 0.35f * unit(mix(id, u32(y) * 131 + u32(x) / 2)), base = (0.45f + 0.5f * unit(mix(id, 7))) * look.glow;
                for (int q = 0; q < 3; ++q) c[q] = k[q] * base * grain;
                if (glass) alpha = 0xEB000000u;
            } else
                for (int q = 0; q < 3; ++q) c[q] = rgb(i, q) * look.ambient[size_t(q)] * 0.55f;
        } else
            for (int q = 0; q < 3; ++q) c[q] = rgb(i, q) * look.ambient[size_t(q)];
        u32 v = alpha;
        for (int q = 0; q < 3; ++q) v |= u32(std::clamp(c[q], 0.0f, 1.0f) * 255.0f + 0.5f) << (8 * q);
        px[i] = v;
    }
    out.rgba = std::move(px);
    return out;
}

// A night course's tower block by day: the rows and columns its lit windows are in are dark glass, the rest a pale wall.
scene::Texture day_front(const scene::Texture& t, bool far_off) {
    scene::Texture out = t;
    out.name += "_day";
    const size_t w = t.width, h = t.height;
    std::vector<u32> px = t.rgba.vec();
    std::vector<float> l(px.size());
    float most = 0;
    for (size_t i = 0; i < px.size(); ++i) {
        l[i] = float((px[i] & 0xFF) + ((px[i] >> 8) & 0xFF) + ((px[i] >> 16) & 0xFF)) / 765.0f;
        most = std::max(most, l[i]);
    }
    auto high = [](std::vector<float> v) {
        const size_t k = v.size() * 88 / 100;
        std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(k), v.end());
        return v[k];
    };
    // (Too dark for lit windows, or with holes for them: a wall alone.)
    size_t clear = 0;
    for (const u32 c : px) clear += (c >> 24) < 100;
    const float lit = most < 0.36f || clear * 12 > px.size() ? 2.0f : 0.26f * most;
    std::vector<bool> row(h), col(w);
    for (size_t y = 0; y < h; ++y) row[y] = high({l.begin() + std::ptrdiff_t(y * w), l.begin() + std::ptrdiff_t(y * w + w)}) > lit;
    for (size_t x = 0; x < w; ++x) {
        std::vector<float> c(h);
        for (size_t y = 0; y < h; ++y) c[y] = l[y * w + x];
        col[x] = high(std::move(c)) > lit;
    }
    static constexpr float walls[4][3] = {{0.60f, 0.60f, 0.60f}, {0.66f, 0.62f, 0.54f}, {0.52f, 0.55f, 0.59f}, {0.58f, 0.51f, 0.46f}};
    const float* wall = walls[picture_key(t) >> 7 & 3];
    static constexpr float glass[3] = {0.17f, 0.24f, 0.31f}, haze[3] = {0.47f, 0.53f, 0.60f};
    for (size_t i = 0; i < px.size(); ++i) {
        const bool pane = row[i / w] && col[i % w];
        const float* c = far_off ? haze : pane ? glass : wall;
        const float grain = far_off ? 0.86f + 0.5f * l[i] : pane ? 0.75f + 1.1f * l[i] : 0.82f + 0.9f * std::min(l[i], 0.3f);
        u32 v = px[i] & 0xFF000000u;
        for (int k = 0; k < 3; ++k) v |= u32(std::clamp(c[k] * grain, 0.0f, 1.0f) * 255.0f + 0.5f) << (8 * k);
        px[i] = v;
    }
    out.rgba = std::move(px);
    return out;
}

// Daylight for a course painted for the night. Its own light is that of the lamps that stood there, bright pools with the
// dark between them, which no brightness turns into a day: it goes, all but a trace, and the surfaces are lit by where they
// look and what stands over them. What is left of the paint is how bright each picture was meant to be.
class Daylight {
public:
    Daylight(const scene::Model& m, size_t pictures) : typical_(pictures + 1, 0.0f) {
        std::vector<std::vector<std::pair<float, float>>> seen(pictures + 1); // brightness, area
        for (const scene::Mesh& me : m.meshes)
            for (const scene::Primitive& p : me.primitives) {
                if (p.flags & (scene::kDestAlphaAdd | scene::kAlphaOnly | scene::kAdditive)) continue;
                const float one = p.flags & scene::kVertexColor2x ? 128.0f : 255.0f;
                for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count; i += 3) {
                    float w[3][3], light = 0;
                    for (u32 k = 0; k < 3; ++k) {
                        const scene::Vertex& v = me.vertices[me.indices[i + k]];
                        place(me, v.pos, w[k]);
                        light += brightness(v.color, one) / 3;
                    }
                    float n[3];
                    const float area = normal(w, n);
                    if (!(area > 1e-4f)) continue;
                    seen[slot(p.texture)].push_back({light, area});
                    if (std::fabs(n[1]) > 0.35f) roof(w);
                }
            }
        std::vector<std::pair<float, float>> all;
        for (auto& s : seen) all.insert(all.end(), s.begin(), s.end());
        const float whole = percentile(all);
        for (size_t i = 0; i < seen.size(); ++i) // (a picture only ever seen in the dark: near the rest's)
            typical_[i] = std::clamp(seen[i].empty() ? whole : percentile(seen[i]), 0.65f * whole, 1.5f * whole);
    }
    static void place(const scene::Mesh& me, const float p[3], float out[3]) {
        for (size_t k = 0; k < 3; ++k) out[k] = me.transform[k] * p[0] + me.transform[4 + k] * p[1] + me.transform[8 + k] * p[2] + me.transform[12 + k];
    }
    // The light on a vertex of a picture's (`p`, `n`: in the world; `was`: its paint).
    float at(int picture, const float p[3], const float n[3], float was) const {
        const float usual = typical_[slot(picture)];
        const float trace = 0.90f + 0.10f * std::min(was / std::max(usual, 0.02f), 1.5f);
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        float side = 1.0f;
        if (len > 0.1f) side = 0.80f + 0.12f * n[1] / len + 0.20f * std::max(0.0f, (kSun[0] * n[0] + kSun[1] * n[1] + kSun[2] * n[2]) / len);
        float q[3] = {p[0], p[1], p[2]};
        if (len > 0.1f) // (from in front of a wall: what is over the road beside it, not its own roof)
            for (int k = 0; k < 3; k += 2) q[k] += 3.0f * n[k] / len;
        return usual * trace * side * (1 - 0.58f * covered(q));
    }

private:
    static constexpr float kCell = 2.5f, kSun[3] = {0.46f, 0.76f, 0.46f};
    size_t slot(int picture) const { return picture >= 0 && size_t(picture) + 1 < typical_.size() ? size_t(picture) : typical_.size() - 1; }
    static float brightness(u32 c, float one) { return float((c & 0xFF) + ((c >> 8) & 0xFF) + ((c >> 16) & 0xFF)) / (3 * one); }
    static float normal(const float w[3][3], float n[3]) {
        const float a[3] = {w[1][0] - w[0][0], w[1][1] - w[0][1], w[1][2] - w[0][2]}, b[3] = {w[2][0] - w[0][0], w[2][1] - w[0][1], w[2][2] - w[0][2]};
        n[0] = a[1] * b[2] - a[2] * b[1], n[1] = a[2] * b[0] - a[0] * b[2], n[2] = a[0] * b[1] - a[1] * b[0];
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (int k = 0; k < 3; ++k) n[k] /= std::max(len, 1e-9f);
        return len / 2;
    }
    // The brightness that seven tenths of the area are below: that of its lit parts.
    static float percentile(std::vector<std::pair<float, float>> v) {
        if (v.empty()) return 0.5f;
        std::sort(v.begin(), v.end());
        float sum = 0, run = 0;
        for (const auto& [l, a] : v) sum += a;
        for (const auto& [l, a] : v)
            if ((run += a) >= 0.7f * sum) return l;
        return v.back().first;
    }
    static s64 key(int x, int z) { return s64(x) << 32 | u32(z); }
    void roof(const float w[3][3]) {
        const float lo_x = std::min({w[0][0], w[1][0], w[2][0]}), hi_x = std::max({w[0][0], w[1][0], w[2][0]});
        const float lo_z = std::min({w[0][2], w[1][2], w[2][2]}), hi_z = std::max({w[0][2], w[1][2], w[2][2]});
        if (hi_x - lo_x > 400 || hi_z - lo_z > 400) return; // (the ground far off)
        const float d = (w[1][2] - w[2][2]) * (w[0][0] - w[2][0]) + (w[2][0] - w[1][0]) * (w[0][2] - w[2][2]);
        if (std::fabs(d) < 1e-6f) return;
        for (int z = int(std::floor(lo_z / kCell)); z <= int(std::floor(hi_z / kCell)); ++z)
            for (int x = int(std::floor(lo_x / kCell)); x <= int(std::floor(hi_x / kCell)); ++x) {
                const float px = (float(x) + 0.5f) * kCell, pz = (float(z) + 0.5f) * kCell;
                const float s = ((w[1][2] - w[2][2]) * (px - w[2][0]) + (w[2][0] - w[1][0]) * (pz - w[2][2])) / d;
                const float t = ((w[2][2] - w[0][2]) * (px - w[2][0]) + (w[0][0] - w[2][0]) * (pz - w[2][2])) / d;
                if (s < 0 || t < 0 || s + t > 1) continue;
                roofs_[key(x, z)].push_back(s * w[0][1] + t * w[1][1] + (1 - s - t) * w[2][1]);
            }
    }
    // The share of the sky a bridge or a tunnel takes: 0 in the open, 1 well inside.
    float covered(const float p[3]) const {
        const int cx = int(std::floor(p[0] / kCell)), cz = int(std::floor(p[2] / kCell));
        int n = 0;
        for (int z = cz - 2; z <= cz + 2; ++z)
            for (int x = cx - 2; x <= cx + 2; ++x) {
                const auto it = roofs_.find(key(x, z));
                if (it == roofs_.end()) continue;
                n += std::any_of(it->second.begin(), it->second.end(), [&](float y) { return y > p[1] + 2.2f && y < p[1] + 14.0f; });
            }
        const float f = float(n) / 25;
        return f * f * (3 - 2 * f);
    }
    std::vector<float> typical_; // by picture, the last one for none
    std::unordered_map<s64, std::vector<float>> roofs_;
};

// Splits the long edges near a lamp, by the edge alone, so that the faces at both its sides stay joined.
void refine(scene::Mesh& m, const Light& light, float kLong) {
    std::map<std::pair<u32, u32>, u32> middles;
    auto near_lamp = [&](u32 a, u32 b) {
        const float *p = m.vertices[a].pos, *q = m.vertices[b].pos;
        const float d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]}, len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len <= kLong || len > 400) return false;
        const int n = std::clamp(int(len / 8) + 1, 2, 40);
        for (int k = 0; k <= n; ++k) {
            const float t = float(k) / float(n), at[3] = {p[0] + d[0] * t, p[1] + d[1] * t, p[2] + d[2] * t};
            const std::array<float, 3> c = light.lamps(at);
            if (c[0] + c[1] + c[2] > 0.06f) return true;
        }
        return false;
    };
    auto middle = [&](u32 a, u32 b) {
        const auto key = std::minmax(a, b);
        const auto it = middles.find(key);
        if (it != middles.end()) return it->second;
        const scene::Vertex &p = m.vertices[key.first], &q = m.vertices[key.second];
        scene::Vertex v;
        for (int k = 0; k < 3; ++k) v.pos[k] = 0.5f * (p.pos[k] + q.pos[k]), v.normal[k] = 0.5f * (p.normal[k] + q.normal[k]);
        for (int k = 0; k < 2; ++k) v.uv[k] = 0.5f * (p.uv[k] + q.uv[k]);
        v.color = 0;
        for (int k = 0; k < 4; ++k) v.color |= ((((p.color >> (8 * k)) & 0xFF) + ((q.color >> (8 * k)) & 0xFF) + 1) / 2) << (8 * k);
        m.vertices.push_back(v);
        return middles[key] = u32(m.vertices.size() - 1);
    };
    for (int round = 0; round < 5; ++round) {
        std::vector<u32> out;
        out.reserve(m.indices.size());
        bool any = false;
        for (scene::Primitive& p : m.primitives) {
            const u32 first = u32(out.size());
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count; i += 3) {
                const u32 t[3] = {m.indices[i], m.indices[i + 1], m.indices[i + 2]};
                bool split[3];
                int n = 0;
                for (int k = 0; k < 3; ++k) n += split[k] = near_lamp(t[k], t[(k + 1) % 3]);
                if (n == 0) {
                    out.insert(out.end(), {t[0], t[1], t[2]});
                    continue;
                }
                any = true;
                u32 mid[3] = {};
                for (int k = 0; k < 3; ++k)
                    if (split[k]) mid[k] = middle(t[k], t[(k + 1) % 3]);
                if (n == 3) out.insert(out.end(), {t[0], mid[0], mid[2], mid[0], t[1], mid[1], mid[2], mid[1], t[2], mid[0], mid[1], mid[2]});
                else if (n == 1) {
                    const int k = split[0] ? 0 : split[1] ? 1 : 2;
                    out.insert(out.end(), {t[k], mid[k], t[(k + 2) % 3], mid[k], t[(k + 1) % 3], t[(k + 2) % 3]});
                } else { // (the edge from b to c whole: a the corner between the split ones)
                    const int whole = !split[0] ? 0 : !split[1] ? 1 : 2;
                    const u32 b = t[whole], c = t[(whole + 1) % 3], a = t[(whole + 2) % 3];
                    const u32 ca = mid[(whole + 1) % 3], ab = mid[(whole + 2) % 3];
                    out.insert(out.end(), {b, c, ca, b, ca, ab, ab, ca, a});
                }
            }
            p.first_index = first, p.index_count = u32(out.size()) - first;
        }
        m.indices = std::move(out);
        if (!any) break;
    }
}

} // namespace

u64 picture_key(const scene::Texture& t) {
    u64 h = 0xCBF29CE484222325ull;
    auto add = [&](u32 v) {
        for (int k = 0; k < 4; ++k) h = (h ^ ((v >> (8 * k)) & 0xFF)) * 0x100000001B3ull;
    };
    add(t.width), add(t.height);
    for (const u32 c : t.rgba.vec()) add(c);
    return h;
}

std::string night_list(const IniDocument& ini) {
    const IniDocument::Section* s = ini.find("light");
    if (!s) return {};
    const std::string v = ini.get("light", "pictures").value_or("");
    if (v.empty()) throw FormatError("[light] needs pictures = <its list>");
    return v;
}

std::string night_signs(const IniDocument& ini) { return ini.find("light") ? ini.get("light", "signs").value_or("") : std::string(); }

NightLook night_look(const IniDocument& ini, std::string_view list) {
    NightLook n;
    const IniDocument::Section* s = ini.find("light");
    if (!s) return n;
    for (const auto& [key, value] : s->entries) {
        if (key == "pictures" || key == "signs") continue;
        if (key == "ambient") n.ambient = colour(value, "ambient");
        else if (key == "lamp") n.lamp = colour(value, "lamp");
        else if (key == "lamp_light") n.lamp_light = number(value, 0, 4, "lamp_light");
        else if (key == "lamp_reach") n.lamp_reach = number(value, 4, 40, "lamp_reach");
        else if (key == "glow") n.glow = number(value, 0, 2, "glow");
        else if (key == "headlamps") n.headlamps = number(value, 0, 4, "headlamps");
        else if (key == "windows") n.windows = number(value, 0, 1, "windows");
        else throw FormatError("[light] has no key '" + key + "' (pictures, signs, ambient, lamp, lamp_light, lamp_reach, glow, windows, headlamps)");
    }
    std::istringstream in{std::string(list)};
    std::string line;
    for (int at = 1; std::getline(in, line); ++at) {
        line = line.substr(0, line.find(';'));
        std::istringstream words(line);
        std::string hex, kind, a, b;
        if (!(words >> hex)) continue;
        if (hex == "sign" || hex == "cell" || hex == "light") {
            float v[11] = {};
            const int want = hex == "cell" ? 7 : 8, most = hex == "cell" ? 7 : 11; // (a sign's or a light's mount: all of it or none)
            int n_read = 0;
            while (n_read < most && words >> v[n_read]) ++n_read;
            bool good = n_read == want || n_read == most;
            for (int k = 0; k < n_read; ++k) good = good && std::isfinite(v[k]) && std::fabs(v[k]) < 1e5f;
            if (!good) throw FormatError("[light] pictures: line " + std::to_string(at) + ": '" + line + "'");
            if (hex == "sign") n.signs.push_back({{v[0], v[1], v[2]}, v[3], v[4], v[5], int(v[6]), int(v[7]), v[8], v[9], v[10]});
            else if (hex == "light") {
                NightLook::Flood f{{v[0], v[1], v[2]}, {v[3], v[4], v[5]}, std::clamp(v[6], 4.0f, 75.0f), v[7]};
                if (n_read == most) {
                    f.yaw = v[8], f.arm = std::clamp(v[9], 0.0f, 12.0f);
                    f.style = v[10] == 1 ? NightLook::Flood::Street : v[10] == 2 ? NightLook::Flood::Wall : NightLook::Flood::Bank;
                }
                n.floods.push_back(f);
            } else n.cells.push_back({v[0], v[1], v[2], v[3], {v[4], v[5], v[6]}});
            continue;
        }
        words >> kind >> a >> b;
        auto fail = [&]() { return FormatError("[light] pictures: line " + std::to_string(at) + ": '" + line + "'"); };
        char* end = nullptr;
        const u64 key = std::strtoull(hex.c_str(), &end, 16);
        if (*end || hex.size() != 16) throw fail();
        auto value = [&](const std::string& v, float none) {
            if (v.empty()) return none;
            char* e = nullptr;
            const float f = std::strtof(v.c_str(), &e);
            if (*e || !(f >= -4 && f <= 4)) throw fail();
            return f;
        };
        NightLook::Rule r;
        if (kind == "glow") r = {NightLook::Rule::Glow, value(a, 1), 0};
        else if (kind == "interior") r = {NightLook::Rule::Interior, value(a, 1), 0};
        else if (kind == "windows") r = {NightLook::Rule::Windows, value(a, 0.4f), 0};
        else if (kind == "glass") r = {NightLook::Rule::Glass, value(a, 0.3f), 0};
        else if (kind == "day") r = {NightLook::Rule::Day, 1, 0};
        else if (kind == "haze") r = {NightLook::Rule::Haze, 1, 0};
        else if (kind == "panes") r = {NightLook::Rule::Panes, 1, 0};
        else if (kind == "lamp" && !b.empty()) r = {NightLook::Rule::Lamp, value(a, 0), value(b, 0)};
        else throw fail();
        n.rules[key] = r;
    }
    if (n.rules.empty()) throw FormatError("[light] pictures: the list is empty");
    for (const NightLook::Sign& q : n.signs)
        if (q.cell < 0 || size_t(q.cell) >= n.cells.size()) throw FormatError("[light] pictures: a sign of a cell there is not");
    return n;
}

std::vector<NightLamp> night_lamps(const scene::Model& m, const NightLook& look, const std::vector<gtm1::AnimatedNodes>* animated) {
    std::vector<NightLamp> lamps;
    std::vector<const NightLook::Rule*> rule(m.textures.size(), nullptr);
    bool any = false;
    for (size_t i = 0; i < m.textures.size(); ++i)
        if (const auto it = look.rules.find(picture_key(m.textures[i])); it != look.rules.end() && it->second.kind == NightLook::Rule::Lamp)
            rule[i] = &it->second, any = true;
    const auto find = [&](const scene::Mesh& me) {
        for (const scene::Primitive& p : me.primitives) {
            if (!any || p.texture < 0 || !rule[size_t(p.texture)]) continue;
            const float u = rule[size_t(p.texture)]->a, v = rule[size_t(p.texture)]->b;
            for (u32 i = p.first_index; i + 2 < p.first_index + p.index_count; i += 3) {
                const scene::Vertex *a = &me.vertices[me.indices[i]], *b = &me.vertices[me.indices[i + 1]], *c = &me.vertices[me.indices[i + 2]];
                const float d = (b->uv[1] - c->uv[1]) * (a->uv[0] - c->uv[0]) + (c->uv[0] - b->uv[0]) * (a->uv[1] - c->uv[1]);
                if (std::fabs(d) < 1e-9f) continue;
                const float s = ((b->uv[1] - c->uv[1]) * (u - c->uv[0]) + (c->uv[0] - b->uv[0]) * (v - c->uv[1])) / d;
                const float t = ((c->uv[1] - a->uv[1]) * (u - c->uv[0]) + (a->uv[0] - c->uv[0]) * (v - c->uv[1])) / d, r = 1 - s - t;
                if (s < -0.01f || t < -0.01f || r < -0.01f) continue;
                float q[3];
                for (int k = 0; k < 3; ++k) q[k] = s * a->pos[k] + t * b->pos[k] + r * c->pos[k];
                NightLamp l;
                for (int k = 0; k < 3; ++k)
                    l.pos[k] = me.transform[size_t(k)] * q[0] + me.transform[size_t(4 + k)] * q[1] + me.transform[size_t(8 + k)] * q[2] + me.transform[size_t(12 + k)];
                const bool known = std::any_of(lamps.begin(), lamps.end(), [&](const NightLamp& o) {
                    const float x = o.pos[0] - l.pos[0], y = o.pos[1] - l.pos[1], z = o.pos[2] - l.pos[2];
                    return x * x + y * y + z * z < 2.0f;
                });
                for (int k = 0; k < 3; ++k) l.rgb[k] = look.lamp[size_t(k)];
                l.reach = look.lamp_reach;
                if (!known) lamps.push_back(l);
            }
        }
    };
    for (const scene::Mesh& me : m.meshes) find(me);
    if (animated)
        for (const gtm1::AnimatedNodes& a : *animated)
            for (const scene::Mesh& me : a.meshes()) find(me);
    for (const NightLook::Flood& q : look.floods) {
        NightLamp l;
        l.reach = q.reach, l.flood = true;
        for (int k = 0; k < 3; ++k) l.pos[k] = q.pos[k], l.rgb[k] = q.rgb[k];
        lamps.push_back(l);
    }
    for (const NightLook::Sign& q : look.signs) {
        NightLamp l;
        l.post = false, l.reach = 9 + 1.6f * std::sqrt(q.w * q.h);
        for (int k = 0; k < 3; ++k) l.pos[k] = q.pos[k], l.rgb[k] = look.cells[size_t(q.cell)].rgb[k];
        lamps.push_back(l);
    }
    return lamps;
}

void apply_night(scene::Model& m, const NightLook& look, const std::vector<NightLamp>& lamps,
                 std::vector<gtm1::AnimatedNodes>* animated, bool signs, std::vector<NightPicture>* pictures) {
    using Rule = NightLook::Rule;
    const Light light(look, lamps);
    const size_t old = m.textures.size();
    std::vector<const Rule*> rule(old, nullptr);
    for (size_t i = 0; i < old; ++i)
        if (const auto it = look.rules.find(picture_key(m.textures[i])); it != look.rules.end()) rule[i] = &it->second;
    constexpr int kFronts = 3;
    std::optional<Daylight> daylight;
    if (std::max({look.ambient[0], look.ambient[1], look.ambient[2]}) > 1.0f) daylight.emplace(m, old);
    std::map<std::pair<int, int>, int> fronts; // (a front's picture, which) -> its night picture
    // (`from`: for a mesh that keeps its vertices, which one each of the new ones was.)
    const auto relight = [&](scene::Mesh& me, bool keep, std::vector<u32>* from, float cut) {
        if (!keep) refine(me, light, cut);
        // Each kind of surface has its own light: the vertices two of them share are made two.
        std::vector<scene::Vertex> vertices;
        std::vector<u32> by_day;
        std::map<std::pair<u32, int>, u32> made;
        for (scene::Primitive& p : me.primitives) {
            if (p.first_index + size_t(p.index_count) > me.indices.size()) continue;
            const Rule* r = p.texture >= 0 && size_t(p.texture) < old ? rule[size_t(p.texture)] : nullptr;
            const bool twice = p.flags & scene::kVertexColor2x;
            const bool sheen = p.flags & scene::kDestAlphaAdd, mask = p.flags & scene::kAlphaOnly;
            int kind = !r || r->kind == Rule::Lamp || sheen || mask ? 0 : 1 + int(r->kind);
            if ((kind == 1 + Rule::Day || kind == 1 + Rule::Haze) && p.index_count > 0) {
                const auto [it, fresh] = fronts.emplace(std::pair{p.texture, 0}, int(m.textures.size()));
                if (fresh) {
                    if (pictures) pictures->push_back({int(m.textures.size()), p.texture});
                    m.textures.push_back(day_front(m.textures[size_t(p.texture)], kind == 1 + Rule::Haze));
                }
                p.texture = it->second;
            }
            const bool panes = kind == 1 + Rule::Panes;
            if ((kind == 1 + Rule::Windows || panes) && p.index_count > 0) {
                const float* at = me.vertices[me.indices[p.first_index]].pos;
                const int which = int(mix(u32(s32(std::floor(at[0] / 9))), mix(u32(s32(std::floor(at[2] / 9))), u32(s32(std::floor(at[1] / 6))))) % kFronts);
                const auto [it, fresh] = fronts.emplace(std::pair{p.texture, which}, int(m.textures.size()));
                if (fresh) {
                    if (pictures) pictures->push_back({int(m.textures.size()), p.texture});
                    m.textures.push_back(front(m.textures[size_t(p.texture)], look, r->a, u32(which) + 1 + u32(p.texture) * 8, panes));
                }
                p.texture = it->second;
                p.flags |= scene::kVertexColor2x;
                if (panes) kind = 1 + Rule::Windows; // (lit the same way)
            }
            // (Daylight over a night course: brighter than its pictures alone can be.)
            const bool lifted = kind == 0 && !mask && !sheen && daylight;
            const bool glows = p.flags & scene::kAdditive; // (a pool of lamp light laid over the ground: faint by day)
            if (lifted) p.flags |= scene::kVertexColor2x;
            // (A brightness of its own: part of the key.)
            const int key = kind * 4096 + (r ? int(std::lround((r->a + 4) * 100)) : 0) + (twice ? 2048 * 4096 : 0) + (mask ? 4096 * 4096 : 0);
            for (u32 i = p.first_index; i < p.first_index + p.index_count; ++i) {
                const auto [it, fresh] = made.emplace(std::pair{me.indices[i], key}, u32(vertices.size()));
                if (fresh) {
                    scene::Vertex v = me.vertices[me.indices[i]];
                    float c[4];
                    const float one = twice ? 128.0f : 255.0f;
                    for (int k = 0; k < 4; ++k) c[k] = float((v.color >> (8 * k)) & 0xFF) / one;
                    float to = one;
                    const std::array<float, 4> was{c[0], c[1], c[2], c[3]};
                    if (mask) {
                    } else if (kind == 0 || kind == 1 + Rule::Glass) {
                        const std::array<float, 3> l = light.lamps(v.pos);
                        if (lifted && !glows) {
                            float at[3], n[3];
                            Daylight::place(me, v.pos, at);
                            for (size_t k = 0; k < 3; ++k) n[k] = me.transform[k] * v.normal[0] + me.transform[4 + k] * v.normal[1] + me.transform[8 + k] * v.normal[2];
                            const float day = daylight->at(p.texture, at, n, (c[0] + c[1] + c[2]) / 3);
                            c[0] = c[1] = c[2] = day;
                        } else if (lifted)
                            for (int k = 0; k < 3; ++k) c[k] *= 0.1f;
                        // (The day's shade evened out: its sun is gone.)
                        const float mean = (c[0] + c[1] + c[2]) / 3;
                        for (int k = 0; k < 3; ++k) c[k] = (0.6f * c[k] + 0.4f * mean) * (look.ambient[size_t(k)] + l[size_t(k)]);
                        if (kind) c[3] *= r->a;
                        if (lifted) to = 128.0f;
                    } else if (kind == 1 + Rule::Day || kind == 1 + Rule::Haze) { // (its light is in the picture now)
                        const float mean = std::clamp(0.78f + 0.3f * (c[0] + c[1] + c[2]) / 3, 0.0f, 1.0f);
                        for (int k = 0; k < 3; ++k) c[k] = mean;
                    } else if (kind == 1 + Rule::Windows) {
                        const std::array<float, 3> l = light.lamps(v.pos);
                        const float mean = std::clamp((c[0] + c[1] + c[2]) / 3 * 1.6f, 0.6f, 1.0f);
                        for (int k = 0; k < 3; ++k) c[k] = mean * (1 + 0.9f * l[size_t(k)]);
                        to = 128.0f;
                    } else {
                        const float b = r->a * look.glow;
                        const float warm[3] = {1.0f, 0.90f, 0.72f};
                        for (int k = 0; k < 3; ++k) c[k] = b * (kind == 1 + Rule::Interior ? warm[k] : 1.0f);
                    }
                    v.color = 0;
                    for (int k = 0; k < 4; ++k) {
                        const float scale = k == 3 ? one : to; // (windows: the alpha of a colour kept at 255 stays there)
                        v.color |= u32(std::clamp(c[k] * scale, 0.0f, 255.0f) + 0.5f) << (8 * k);
                    }
                    vertices.push_back(v);
                    if (pictures) {
                        u32 day = 0;
                        for (int k = 0; k < 4; ++k) day |= u32(std::clamp(was[size_t(k)] * (k == 3 ? one : to), 0.0f, 255.0f) + 0.5f) << (8 * k);
                        by_day.push_back(day);
                    }
                    if (from) from->push_back(me.indices[i]);
                }
                me.indices[i] = it->second;
            }
        }
        me.vertices = std::move(vertices), me.by_day = std::move(by_day);
    };
    for (scene::Mesh& me : m.meshes) relight(me, false, nullptr, 5.0f);
    // The nodes with something that moves: built again as it does, so cut less.
    if (animated)
        for (gtm1::AnimatedNodes& a : *animated)
            a.relight([&](scene::Mesh& part, bool morphs, std::vector<u32>& from) { relight(part, morphs, &from, 9.0f); });
    MountLight mounts;
    mounts.ambient = look.ambient, mounts.by_day = pictures != nullptr;
    mounts.lamps = [&light](const float p[3]) { return light.lamps(p); };
    const auto steel = [](scene::Mesh& me, u32 first) {
        scene::Primitive p;
        p.first_index = first, p.index_count = u32(me.indices.size()) - first, p.texture = -1, p.flags = scene::kUnlit | scene::kDoubleSided;
        if (p.index_count) me.primitives.push_back(p);
    };
    if (signs) // the floodlights, a few to a mesh (those out of sight are not drawn)
        for (size_t at = 0; at < look.floods.size();) {
            scene::Mesh me;
            me.name = kNightMasts;
            for (const size_t end = std::min(at + 6, look.floods.size()); at < end; ++at) mount_flood(me, look.floods[at], mounts);
            steel(me, 0);
            m.meshes.push_back(std::move(me));
        }
    if (!look.signs.empty() && look.sign_picture.width && signs) {
        const int picture = int(m.textures.size()), halo = picture + 1;
        m.textures.push_back(look.sign_picture);
        scene::Texture glow; // a soft round light
        glow.name = "night_halo";
        glow.width = glow.height = 32, glow.clamp_u = glow.clamp_v = true;
        std::vector<u32> px(32 * 32);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x) {
                const float dx = (float(x) - 15.5f) / 16, dy = (float(y) - 15.5f) / 16, d = std::clamp(1 - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                px[size_t(y) * 32 + size_t(x)] = 0xFF000000u | u32(d * d * 255) * 0x010101u;
            }
        glow.rgba = std::move(px);
        m.textures.push_back(std::move(glow));
        std::map<int, scene::Mesh> made;
        for (const NightLook::Sign& q : look.signs) {
            const NightLook::Cell& cell = look.cells[size_t(q.cell)];
            scene::Mesh& me = made[q.node];
            const float yaw = q.yaw * 3.14159265f / 180, n[3] = {std::sin(yaw), 0, std::cos(yaw)};
            // Facing it, +u is to the right: that is n x up.
            const float right[3] = {n[2], 0, -n[0]};
            auto quad = [&](float side, float w, float h, float off, float u0, float v0, float u1, float v1, u32 color, int texture, u32 flags) {
                const u32 base = u32(me.vertices.size()), first = u32(me.indices.size());
                const float c[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}, uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
                for (int i = 0; i < 4; ++i) {
                    scene::Vertex v;
                    for (int k = 0; k < 3; ++k) {
                        v.pos[k] = q.pos[k] + right[k] * side * c[i][0] * w / 2 + (k == 1 ? c[i][1] * h / 2 : 0) + n[k] * side * off;
                        v.normal[k] = n[k] * side;
                    }
                    v.uv[0] = uv[i][0], v.uv[1] = uv[i][1], v.color = color;
                    me.vertices.push_back(v);
                    if (pictures) me.by_day.push_back(0xFFA8A8A8u); // (not lit)
                }
                me.indices.insert(me.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
                scene::Primitive p;
                p.first_index = first, p.index_count = 6, p.texture = texture, p.flags = flags;
                if (!me.primitives.empty() && me.primitives.back().texture == texture && me.primitives.back().flags == flags) me.primitives.back().index_count += 6;
                else me.primitives.push_back(p);
            };
            const float tw = float(look.sign_picture.width), th = float(look.sign_picture.height), in = 0.75f;
            for (float side : {1.0f, -1.0f})
                quad(side, q.w, q.h, kSignDepth, (cell.x + in) / tw, (cell.y + in) / th, (cell.x + cell.w - in) / tw, (cell.y + cell.h - in) / th,
                     0xFFFFFFFFu, picture, scene::kUnlit | scene::kDoubleSided);
        }
        for (auto& [node, me] : made) { // their cases and what holds them
            const u32 first = u32(me.indices.size());
            for (const NightLook::Sign& q : look.signs)
                if (q.node == node) mount_sign(me, q, look.cells[size_t(q.cell)].rgb, mounts);
            steel(me, first);
        }
        for (const NightLook::Sign& q : look.signs) { // (the lights around them, over all the boards)
            const NightLook::Cell& cell = look.cells[size_t(q.cell)];
            scene::Mesh& me = made[q.node];
            const float yaw = q.yaw * 3.14159265f / 180, n[3] = {std::sin(yaw), 0, std::cos(yaw)}, right[3] = {n[2], 0, -n[0]};
            u32 color = 0xFF000000u;
            for (int k = 0; k < 3; ++k) color |= u32(std::clamp(cell.rgb[k] * 0.34f * look.glow, 0.0f, 1.0f) * 255) << (8 * k);
            const u32 base = u32(me.vertices.size()), first = u32(me.indices.size());
            const float c[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            const float w = q.w + 0.9f * std::max(q.w, 1.6f) + 1.2f, h = q.h * 1.35f + 1.6f;
            for (int i = 0; i < 4; ++i) {
                scene::Vertex v;
                for (int k = 0; k < 3; ++k) v.pos[k] = q.pos[k] + right[k] * c[i][0] * w / 2 + (k == 1 ? c[i][1] * h / 2 : 0), v.normal[k] = n[k];
                v.uv[0] = uv[i][0], v.uv[1] = uv[i][1], v.color = color;
                me.vertices.push_back(v);
                if (pictures) me.by_day.push_back(0xFF000000u);
            }
            me.indices.insert(me.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
            constexpr u32 kHalo = scene::kUnlit | scene::kDoubleSided | scene::kAdditive | scene::kNoDepthWrite | scene::kKeepAlpha;
            if (me.primitives.back().texture == halo) me.primitives.back().index_count += 6;
            else {
                scene::Primitive p;
                p.first_index = first, p.index_count = 6, p.texture = halo, p.flags = kHalo;
                me.primitives.push_back(p);
            }
        }
        for (auto& [node, me] : made) {
            me.name = "night_signs", me.node = node;
            m.meshes.push_back(std::move(me));
        }
    }
}

} // namespace gt3r::course
