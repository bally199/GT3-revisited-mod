#include "formats/sharp_art.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace gt3r {

namespace {

std::atomic<u32> g_times{1};

constexpr int kPad = 4; // (the filters' reach, in the disc's texels)

// A picture of N floats a pixel.
template <int N> struct Plane {
    int w = 0, h = 0;
    std::vector<std::array<float, N>> px;
    Plane(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * size_t(h_)) {}
    std::array<float, N>& at(int x, int y) { return px[size_t(y) * size_t(w) + size_t(x)]; }
    const std::array<float, N>& at(int x, int y) const { return px[size_t(y) * size_t(w) + size_t(x)]; }
    const std::array<float, N>& edge(int x, int y) const { return at(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1)); }
};

// Rows shared out over a few threads (a font is some millions of pixels).
template <class F> void rows(int h, F&& f) {
    const int n = h < 400 ? 1 : std::clamp(int(std::thread::hardware_concurrency()), 1, 4);
    std::vector<std::thread> t;
    for (int i = 1; i < n; ++i) t.emplace_back([&, i] { f(h * i / n, h * (i + 1) / n); });
    f(0, h / n);
    for (std::thread& x : t) x.join();
}

template <int N> Plane<N> blurred(const Plane<N>& in, float sigma) {
    const int r = std::max(1, int(std::ceil(sigma * 2.5f)));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[size_t(i + r)] = std::exp(-0.5f * float(i * i) / (sigma * sigma));
    for (float& v : k) v /= sum;
    Plane<N> mid(in.w, in.h), out(in.w, in.h);
    rows(in.h, [&](int from, int to) {
        for (int y = from; y < to; ++y)
            for (int x = 0; x < in.w; ++x) {
                std::array<float, N> s{};
                for (int i = -r; i <= r; ++i) {
                    const auto& p = in.at(std::clamp(x + i, 0, in.w - 1), y);
                    for (size_t c = 0; c < size_t(N); ++c) s[c] += k[size_t(i + r)] * p[c];
                }
                mid.at(x, y) = s;
            }
    });
    rows(in.h, [&](int from, int to) {
        for (int y = from; y < to; ++y)
            for (int x = 0; x < in.w; ++x) {
                std::array<float, N> s{};
                for (int i = -r; i <= r; ++i) {
                    const auto& p = mid.at(x, std::clamp(y + i, 0, in.h - 1));
                    for (size_t c = 0; c < size_t(N); ++c) s[c] += k[size_t(i + r)] * p[c];
                }
                out.at(x, y) = s;
            }
    });
    return out;
}

// Enlarged k times: with a cubic (Catmull-Rom) or straight between the texels.
Plane<4> enlarged(const Plane<4>& in, int k, bool cubic) {
    std::vector<std::array<float, 4>> weights(static_cast<size_t>(k));
    std::vector<int> first(static_cast<size_t>(k));
    for (int i = 0; i < k; ++i) {
        const float p = (float(i) + 0.5f) / float(k) - 0.5f, base = std::floor(p), t = p - base;
        first[size_t(i)] = int(base) - 1;
        if (cubic)
            weights[size_t(i)] = {((-0.5f * t + 1.0f) * t - 0.5f) * t, (1.5f * t - 2.5f) * t * t + 1, ((-1.5f * t + 2.0f) * t + 0.5f) * t, (0.5f * t - 0.5f) * t * t};
        else
            weights[size_t(i)] = {0, 1 - t, t, 0};
    }
    Plane<4> mid(in.w * k, in.h), out(in.w * k, in.h * k);
    rows(in.h, [&](int from, int to) {
        for (int y = from; y < to; ++y)
            for (int x = 0; x < mid.w; ++x) {
                const size_t i = size_t(x % k);
                std::array<float, 4> s{};
                for (int j = 0; j < 4; ++j) {
                    const auto& p = in.edge(x / k + first[i] + j, y);
                    for (size_t c = 0; c < 4; ++c) s[c] += weights[i][size_t(j)] * p[c];
                }
                mid.at(x, y) = s;
            }
    });
    rows(out.h, [&](int from, int to) {
        for (int y = from; y < to; ++y)
            for (int x = 0; x < out.w; ++x) {
                const size_t i = size_t(y % k);
                std::array<float, 4> s{};
                for (int j = 0; j < 4; ++j) {
                    const auto& p = mid.edge(x, y / k + first[i] + j);
                    for (size_t c = 0; c < 4; ++c) s[c] += weights[i][size_t(j)] * p[c];
                }
                out.at(x, y) = s;
            }
    });
    return out;
}

std::array<float, 4> between(const Plane<4>& p, float x, float y) {
    const float fx = std::floor(x), fy = std::floor(y), tx = x - fx, ty = y - fy;
    const auto &a = p.edge(int(fx), int(fy)), &b = p.edge(int(fx) + 1, int(fy)), &c = p.edge(int(fx), int(fy) + 1), &d = p.edge(int(fx) + 1, int(fy) + 1);
    std::array<float, 4> o;
    for (size_t i = 0; i < 4; ++i) o[i] = (a[i] * (1 - tx) + b[i] * tx) * (1 - ty) + (c[i] * (1 - tx) + d[i] * tx) * ty;
    return o;
}

} // namespace

void set_sharp_art(u32 times) { g_times = std::clamp<u32>(times, 1, 6); }
u32 sharp_art_times() { return g_times; }
u32 sharp_art_times_for(int lines) { return lines < 560 ? 1 : u32(std::clamp(int(std::ceil(float(lines) / 480.0f)), 2, 5)); }

std::vector<u32> sharp_art(const std::vector<u32>& rgba, u32 w, u32 h, u32 times) {
    if (times < 2 || times > 6 || !w || !h || rgba.size() < size_t(w) * h) return rgba;
    const int k = int(times), W = int(w) + 2 * kPad, H = int(h) + 2 * kPad;
    // Colours times their alpha: what is clear has none, and bleeds none into an edge.
    Plane<4> in(W, H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const u32 c = rgba[size_t(std::clamp(y - kPad, 0, int(h) - 1)) * w + size_t(std::clamp(x - kPad, 0, int(w) - 1))];
            const float a = float(c >> 24) / 255.0f;
            in.at(x, y) = {float(c & 0xFF) / 255.0f * a, float((c >> 8) & 0xFF) / 255.0f * a, float((c >> 16) & 0xFF) / 255.0f * a, a};
        }
    // The darkest and the lightest around each texel: the two sides of an edge that passes there.
    Plane<4> low(W, H), high(W, H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            auto lo = in.at(x, y), hi = lo;
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) {
                    const auto& p = in.edge(x + i, y + j);
                    for (size_t c = 0; c < 4; ++c) lo[c] = std::min(lo[c], p[c]), hi[c] = std::max(hi[c], p[c]);
                }
            low.at(x, y) = lo, high.at(x, y) = hi;
        }
    const Plane<4> plain = enlarged(in, k, true), L = blurred(enlarged(low, k, false), 0.5f * float(k)), U = blurred(enlarged(high, k, false), 0.5f * float(k));
    const Plane<4> soft = enlarged(blurred(in, 0.5f), k, true);
    // Which way the edges run, from the slopes over a texel or so.
    Plane<3> slope(soft.w, soft.h);
    rows(soft.h, [&](int from, int to) {
        const auto grey = [&](int x, int y) { const auto& p = soft.edge(x, y); return p[0] + p[1] + p[2] + p[3]; };
        for (int y = from; y < to; ++y)
            for (int x = 0; x < soft.w; ++x) {
                const float gx = grey(x + 1, y) - grey(x - 1, y), gy = grey(x, y + 1) - grey(x, y - 1);
                slope.at(x, y) = {gx * gx, gy * gy, gx * gy};
            }
    });
    slope = blurred(slope, 0.75f * float(k));
    std::vector<u32> out(size_t(w) * times * h * times);
    const float soften = std::max(0.11f, 0.5f / (float(k) * 0.62f));
    rows(int(h) * k, [&](int from, int to) {
        for (int oy = from; oy < to; ++oy)
            for (int ox = 0; ox < int(w) * k; ++ox) {
                const int x = ox + kPad * k, y = oy + kPad * k;
                const auto &lo = L.at(x, y), &hi = U.at(x, y), &p = plain.at(x, y);
                float span = 0;
                for (size_t c = 0; c < 4; ++c) span = std::max(span, hi[c] - lo[c]);
                std::array<float, 4> v = p;
                if (span > 0.16f) {
                    const auto& s = slope.at(x, y);
                    const float d = s[0] - s[1], r = std::sqrt(d * d + 4 * s[2] * s[2]);
                    const float sure = std::clamp((r / (s[0] + s[1] + 1e-6f) - 0.5f) / 0.4f, 0.0f, 1.0f);
                    std::array<float, 4> u = soft.at(x, y);
                    if (sure > 0) {
                        const float th = 0.5f * std::atan2(2 * s[2], d), step = 1.7f * float(k) * sure / 4, tx = -std::sin(th) * step, ty = std::cos(th) * step;
                        static constexpr float kAlong[5] = {1, 0.882f, 0.607f, 0.325f, 0.135f};
                        float sum = 1;
                        for (int i = 1; i <= 4; ++i)
                            for (const float q : {float(i), float(-i)}) {
                                const auto a = between(soft, float(x) + tx * q, float(y) + ty * q);
                                for (size_t c = 0; c < 4; ++c) u[c] += kAlong[i] * a[c];
                                sum += kAlong[i];
                            }
                        for (float& c : u) c /= sum;
                    }
                    for (size_t c = 0; c < 4; ++c) {
                        const float range = hi[c] - lo[c];
                        if (range < 0.16f) continue;
                        float e = std::clamp(((u[c] - lo[c]) / range - 0.5f) / (2 * soften) + 0.5f, 0.0f, 1.0f);
                        e = e * e * (3 - 2 * e);
                        const float much = 0.85f * std::clamp((range - 0.16f) / 0.25f, 0.0f, 1.0f);
                        v[c] = p[c] * (1 - much) + (lo[c] + e * range) * much;
                    }
                }
                const float a = std::clamp(v[3], 0.0f, 1.0f);
                u32 o = u32(a * 255.0f + 0.5f) << 24;
                if (a > 1e-3f)
                    for (size_t c = 0; c < 3; ++c) o |= u32(std::clamp(v[c] / a, 0.0f, 1.0f) * 255.0f + 0.5f) << (8 * c);
                out[size_t(oy) * w * times + size_t(ox)] = o;
            }
    });
    return out;
}

namespace {

class Worker {
public:
    ~Worker() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    std::shared_ptr<const SharpPicture> ask(const std::vector<u32>& rgba, u32 w, u32 h, u32 times) {
        u64 key = 0xCBF29CE484222325ull;
        const auto add = [&](u64 v) { key = (key ^ v) * 0x100000001B3ull, key ^= key >> 29; };
        add(w), add(h), add(times);
        for (size_t i = 0; i < size_t(w) * h; ++i) add(rgba[i]);
        std::lock_guard lock(mutex_);
        std::shared_ptr<SharpPicture>& p = made_[key];
        if (!p) {
            p = std::make_shared<SharpPicture>();
            p->width = w * times, p->height = h * times;
            jobs_.push_back({p, rgba, w, h, times});
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
            wake_.notify_one();
        }
        return p;
    }

private:
    struct Job {
        std::shared_ptr<SharpPicture> to;
        std::vector<u32> rgba;
        u32 w, h, times;
    };
    void run() {
        for (;;) {
            Job j;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                j = std::move(jobs_.front());
                jobs_.pop_front();
            }
            try {
                j.to->rgba = sharp_art(j.rgba, j.w, j.h, j.times);
                j.to->ready.store(true, std::memory_order_release);
            } catch (const std::exception&) { // (no memory for it: the disc's own stays)
            }
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::unordered_map<u64, std::shared_ptr<SharpPicture>> made_;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace

std::shared_ptr<const SharpPicture> sharp_art_soon(const std::vector<u32>& rgba, u32 w, u32 h) {
    const u32 times = sharp_art_times();
    if (times < 2 || !w || !h || rgba.size() < size_t(w) * h) return nullptr;
    static Worker worker;
    return worker.ask(rgba, w, h, times);
}

} // namespace gt3r
