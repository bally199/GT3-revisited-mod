#include "formats/course/night_mounts.h"

#include <algorithm>
#include <cmath>

namespace gt3r::course {

namespace {

struct P {
    float x = 0, y = 0, z = 0;
};
P operator+(P a, P b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
P operator-(P a, P b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
P operator*(P a, float k) { return {a.x * k, a.y * k, a.z * k}; }
P cross(P a, P b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dot(P a, P b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
P unit(P a) {
    const float l = std::sqrt(dot(a, a));
    return l > 1e-6f ? a * (1 / l) : P{0, 1, 0};
}
constexpr P kUp{0, 1, 0};

struct Colour {
    float night[3], day[3];
};

class Builder {
public:
    Builder(scene::Mesh& me, const MountLight& light) : me_(me), light_(light) {}
    // Steel, `own`: light from what it holds.
    float own[3] = {0, 0, 0};
    float shade = 1;

    // A box about `c`; x, y, z: from its middle to its faces. `lit`: the +z face shines in this colour.
    void box(P c, P x, P y, P z, const float* lit = nullptr) {
        const P axes[3] = {x, y, z};
        for (int f = 0; f < 6; ++f) {
            const P n = axes[f / 2] * (f % 2 ? -1.0f : 1.0f), a = axes[(f / 2 + 1) % 3], b = axes[(f / 2 + 2) % 3];
            const P at[4] = {c + n - a - b, c + n + a - b, c + n + a + b, c + n - a + b};
            face(at, unit(n), lit && f == 4 ? lit : nullptr);
        }
    }
    // A square bar from a to b, `t` thick.
    void bar(P a, P b, float t) {
        const P d = b - a, z = unit(d), x = unit(cross(std::fabs(z.y) > 0.9f ? P{1, 0, 0} : kUp, z)), y = cross(z, x);
        box((a + b) * 0.5f, x * (t / 2), y * (t / 2), d * 0.5f);
    }
    // A round pole from a up to b, narrower at its top; cut every few metres, for the light on it.
    void pole(P a, P b, float ra, float rb) {
        constexpr int kSides = 6;
        const int rings = std::clamp(int((b.y - a.y) / 3) + 1, 1, 8);
        const u32 base = u32(me_.vertices.size());
        for (int k = 0; k <= rings; ++k) {
            const float t = float(k) / float(rings), r = ra + (rb - ra) * t;
            for (int i = 0; i < kSides; ++i) {
                const float u = float(i) * 6.2831853f / kSides;
                const P n{std::cos(u), 0, std::sin(u)};
                vertex(a + (b - a) * t + n * r, n, nullptr);
            }
        }
        for (int k = 0; k < rings; ++k)
            for (int i = 0; i < kSides; ++i) {
                const u32 p = base + u32(k * kSides + i), q = base + u32(k * kSides + (i + 1) % kSides);
                me_.indices.insert(me_.indices.end(), {p, q, q + kSides, p, q + kSides, p + kSides});
            }
    }

private:
    void face(const P (&at)[4], P n, const float* lit) {
        const u32 base = u32(me_.vertices.size());
        for (const P& p : at) vertex(p, n, lit);
        me_.indices.insert(me_.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    void vertex(P p, P n, const float* lit) {
        scene::Vertex v;
        v.pos[0] = p.x, v.pos[1] = p.y, v.pos[2] = p.z, v.normal[0] = n.x, v.normal[1] = n.y, v.normal[2] = n.z;
        float night[3], day[3];
        if (lit) {
            for (int k = 0; k < 3; ++k) night[k] = lit[k], day[k] = 0.62f;
        } else {
            constexpr float kSteel[3] = {0.60f, 0.62f, 0.65f};
            const std::array<float, 3> l = light_.lamps(v.pos);
            const float side = 0.80f + 0.12f * n.x + 0.08f * n.z, up = side * (1 + 0.20f * n.y); // (so that its edges show)
            const float most = std::max({l[0], l[1], l[2]}), of = 0.5f / (1 + most); // (right beside a lamp: bright, not white)
            for (int k = 0; k < 3; ++k) {
                night[k] = kSteel[k] * shade * up * (light_.ambient[size_t(k)] * 1.1f + 0.04f + of * l[size_t(k)] + own[k]);
                day[k] = kSteel[k] * shade * up * 0.95f;
            }
        }
        v.color = pack(night);
        me_.vertices.push_back(v);
        if (light_.by_day) me_.by_day.push_back(pack(day));
    }
    static u32 pack(const float c[3]) {
        u32 out = 0xFF000000u;
        for (int k = 0; k < 3; ++k) out |= u32(std::clamp(c[k], 0.0f, 1.0f) * 255 + 0.5f) << (8 * k);
        return out;
    }
    scene::Mesh& me_;
    const MountLight& light_;
};

} // namespace

void mount_flood(scene::Mesh& me, const NightLook::Flood& q, const MountLight& light) {
    Builder b(me, light);
    const float yaw = q.yaw * 3.14159265f / 180;
    const P at{q.pos[0], q.pos[1], q.pos[2]}, f{std::sin(yaw), 0, std::cos(yaw)}, r{f.z, 0, -f.x};
    const float top = std::max({q.rgb[0], q.rgb[1], q.rgb[2], 1.0f});
    const float lit[3] = {q.rgb[0] / top, q.rgb[1] / top, q.rgb[2] / top};
    for (int k = 0; k < 3; ++k) b.own[k] = 0.04f * lit[k];
    if (q.mast <= 0) { // under a roof: a long fitting on two stems
        const float up = q.arm > 0 ? std::min(q.arm, 6.0f) : 0.35f;
        b.box(at, r * 0.17f, f * 0.75f, kUp * -0.09f, lit);
        for (float s : {-0.5f, 0.5f}) b.bar(at + f * s, at + f * s + kUp * up, 0.05f);
        return;
    }
    const P foot = at - f * q.arm - kUp * q.mast;
    if (q.style == NightLook::Flood::Street) { // a pole with an arm over the road
        const P head = at + kUp * 0.12f, bend = at - f * q.arm - kUp * 0.75f;
        b.pole(foot, bend, 0.13f, 0.08f);
        b.bar(bend, at - f * (q.arm * 0.72f) - kUp * 0.10f, 0.11f);
        b.bar(at - f * (q.arm * 0.72f) - kUp * 0.10f, head, 0.10f);
        b.box(foot + kUp * std::min(0.9f, q.mast / 2), r * 0.17f, kUp * 0.6f, f * 0.17f);
        b.box(at + f * 0.12f + kUp * 0.10f, r * 0.17f, f * 0.42f, kUp * -0.09f, lit);
        return;
    }
    const auto lamps = [&](P middle, int across, float dy) { // boxes looking down at the road
        const P z = unit(f - kUp * 0.75f), y = cross(z, r);
        for (int i = 0; i < across; ++i) {
            const P c = middle + r * ((float(i) - float(across - 1) / 2) * 0.74f) + kUp * dy;
            b.box(c, r * 0.32f, y * 0.23f, z * 0.13f, lit);
        }
    };
    if (q.style == NightLook::Flood::Wall) { // two lamps on a bracket
        const P wall = at - f * q.arm;
        b.box(wall, r * 0.5f, kUp * 0.3f, f * 0.05f);
        for (float s : {-0.35f, 0.35f}) b.bar(wall + r * s, at + r * s - f * 0.05f, 0.08f), b.bar(wall + r * s - kUp * 0.28f, at + r * s - f * 0.1f, 0.05f);
        lamps(at, 2, 0);
        return;
    }
    // A mast on its footing, with two rows of lamps across its head.
    const P head = at - f * q.arm;
    b.box(foot + kUp * 0.35f, r * 0.45f, kUp * 0.5f, f * 0.45f);
    b.pole(foot, head + kUp * 0.75f, 0.24f, 0.12f);
    for (float dy : {0.38f, -0.32f}) {
        b.bar(head + kUp * dy - r * 1.2f + f * 0.14f, head + kUp * dy + r * 1.2f + f * 0.14f, 0.11f);
        for (float s : {-0.74f, 0.0f, 0.74f}) b.bar(head + kUp * dy + r * s + f * 0.14f, at + kUp * dy + r * s - f * 0.06f, 0.07f);
        lamps(at, 3, dy);
    }
    for (float s : {-1.0f, 1.0f}) b.bar(head - kUp * 1.1f, head + r * (s * 0.95f) - kUp * 0.32f, 0.06f); // (its braces)
}

void mount_sign(scene::Mesh& me, const NightLook::Sign& q, const float rgb[3], const MountLight& light) {
    Builder b(me, light);
    for (int k = 0; k < 3; ++k) b.own[k] = 0.05f * rgb[k];
    const float yaw = q.yaw * 3.14159265f / 180;
    const P at{q.pos[0], q.pos[1], q.pos[2]}, n{std::sin(yaw), 0, std::cos(yaw)}, r{n.z, 0, -n.x};
    // Its case: the four sides around the boards.
    b.shade = 0.7f;
    const float t = 0.05f, d = kSignDepth + 0.03f;
    for (float s : {-1.0f, 1.0f}) {
        b.box(at + r * (s * (q.w / 2 + t)), r * t, kUp * (q.h / 2 + 2 * t), n * d);
        b.box(at + kUp * (s * (q.h / 2 + t)), r * (q.w / 2), kUp * t, n * d);
    }
    b.shade = 1;
    if (q.side != 0) { // arms from a wall beside it
        const float s = q.side < 0 ? -1.0f : 1.0f, reach = std::fabs(q.side) + 0.15f, thick = 0.09f + 0.03f * std::min(reach, 3.0f);
        const P edge = at + r * (s * q.w / 2);
        for (float up : {-0.34f, 0.34f}) b.bar(edge + kUp * (up * q.h), edge + kUp * (up * q.h) + r * (s * reach), thick);
        if (reach > 1.2f) b.bar(edge + kUp * (0.34f * q.h), edge - kUp * (0.34f * q.h) + r * (s * reach), 0.07f);
    } else if (q.back != 0) { // struts to the wall behind it
        const float s = q.back < 0 ? -1.0f : 1.0f, reach = std::fabs(q.back) + 0.15f;
        for (float x : {-0.36f, 0.36f})
            for (float y : {-0.36f, 0.36f}) b.bar(at + r * (x * q.w) + kUp * (y * q.h), at + r * (x * q.w) + kUp * (y * q.h) + n * (s * reach), 0.10f);
    } else if (q.foot > q.h / 2) { // a pole, two under a wide one
        const float from = -q.h / 2 - t, ra = 0.15f + 0.012f * q.h * std::max(q.w, 1.0f) / 2;
        const bool two = q.w > q.h * 1.2f;
        for (int i = 0; i < (two ? 2 : 1); ++i) {
            const float x = two ? (i ? 0.32f : -0.32f) : 0.0f;
            const P base = at + r * (x * q.w) - kUp * (q.foot + 0.3f);
            b.pole(base, at + r * (x * q.w) + kUp * from, ra * 1.15f, ra);
            b.box(at + r * (x * q.w) + kUp * (from - 0.06f), r * (ra + 0.14f), kUp * 0.06f, n * (ra + 0.1f));
        }
    }
}

} // namespace gt3r::course
