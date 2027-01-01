#include "base/threads.h"
#include "menu/menu_renderer.h"

#include "menu/menu_canvas.h"
#include "menu/menu_text.h"
#include "base/log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <numeric>
#include <thread>
#include "text/game_font.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gt3r::menu {

namespace {

SDL_FColor fcolor(const Rgba& c) { return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f}; }

// Text colors use the GS convention where 0x80 means fully opaque.
SDL_FColor text_fcolor(const Rgba& c) {
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, std::min(1.0f, c.a / 128.0f)};
}

// The debug font only has ASCII. Game text encoding: {0x80+N, c} is char c
// of ISO-8859-N, 0xA1..0xFE start EUC-JP pairs (full width, two '?'); 0x7F is
// the game fonts' long dash.
std::string ascii_only(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = s[i];
        if (c >= 0x20 && c < 0x7F) {
            out += char(c);
        } else if (c == 0x7F) {
            out += '-';
        } else if (c >= 0xA1 && c <= 0xFE) {
            out += "??";
            ++i;
        } else if (c >= 0x80 && c < 0xA0) {
            out += '?';
            ++i;
        } else if (c != '\r') {
            out += '?';
        }
    }
    return out;
}

} // namespace

void draw_text_debug_font(SDL_Renderer* r, const TextDrawRequest& req) {
    const TextStyle& st = *req.style;
    if (st.text.empty()) return;
    FontSpec fs = FontSpec::parse(st.font);
    float gx = fs.size / 8.0f * fs.sx * req.scale_x;
    float gy = fs.size / 8.0f * fs.sy * req.scale_y;
    if (gx <= 0 || gy <= 0) return;
    std::vector<std::string> lines;
    {
        std::string_view s = st.text;
        size_t start = 0;
        for (;;) {
            size_t nl = s.find('\n', start);
            lines.push_back(ascii_only(s.substr(start, nl == std::string_view::npos ? nl : nl - start)));
            if (nl == std::string_view::npos) break;
            start = nl + 1;
        }
    }
    const auto [col, row] = text_anchor(st.align);
    float line_h = 8 * gy * 1.25f;
    float block_h = line_h * (lines.size() - 1) + 8 * gy;
    const SDL_FRect& b = req.box;
    float top = row == 0 ? b.y : row == 1 ? b.y + (b.h - block_h) / 2 : b.y + b.h - block_h;

    float osx, osy;
    SDL_GetRenderScale(r, &osx, &osy);
    SDL_SetRenderScale(r, gx * osx, gy * osy);
    SDL_SetRenderDrawColorFloat(r, req.color.r, req.color.g, req.color.b, req.color.a);
    // (font_inset: the name's pixel size stands in for the game font's size byte.)
    const float inset = req.font_inset && col != 1 ? fs.size * 0.5f * req.scale_x : 0.0f;
    for (size_t i = 0; i < lines.size(); ++i) {
        float w = lines[i].size() * 8 * gx;
        float left = col == 0 ? b.x + inset : col == 1 ? b.x + (b.w - w) / 2 : b.x + b.w - w - inset;
        float y = top + i * line_h;
        SDL_RenderDebugText(r, left / gx, y / gy, lines[i].c_str());
    }
    SDL_SetRenderScale(r, osx, osy);
}

namespace {
// Shared, so a loader thread keeps the hook it is calling while the App replaces or clears it.
struct ImagePackSlot {
    std::mutex mutex;
    std::shared_ptr<const MenuRenderer::ImagePack> pack = std::make_shared<MenuRenderer::ImagePack>();
};
ImagePackSlot& image_pack_slot() {
    static ImagePackSlot slot;
    return slot;
}
std::shared_ptr<const MenuRenderer::ImagePack> image_pack_ref() {
    std::lock_guard lock(image_pack_slot().mutex);
    return image_pack_slot().pack;
}
} // namespace

const MenuRenderer::ImagePack& MenuRenderer::image_pack() {
    // (The render thread's: it is the one that replaces the hook.)
    std::lock_guard lock(image_pack_slot().mutex);
    return *image_pack_slot().pack;
}

// Decodes replacements on worker threads, one pool for every renderer: the jobs for images about
// to be drawn first (request_art), their results picked up by apply_hd() on the render thread;
// then the head starts (warm), whose results stay in the pack's own cache of decoded pictures.
struct MenuRenderer::HdLoader {
    struct Job {
        u64 batch; // 0: a head start (no result wanted)
        u32 image;
        MenuImage original; // (a copy: the scene may go before the job runs)
        std::function<MenuImage()> decode; // a head start: what makes `original` (MenuScene::picture_job)
    };
    struct Done {
        u64 batch;
        u32 image;
        std::optional<MenuImage> hd;
    };
    std::mutex mutex;
    std::condition_variable wake, finished;
    std::deque<Job> jobs, warm_jobs;
    std::deque<Done> done;
    std::map<u64, int> outstanding; // per live batch: jobs queued or running
    std::vector<std::thread> threads;
    bool stop = false;
    int running = 0; // calls into the pack hook under way
    u64 next_batch = 1;

    static HdLoader& get() {
        static HdLoader loader;
        return loader;
    }
    ~HdLoader() { stop_threads(); }
    // The threads ended (the App shutting down: before what the pack hook refers to goes, and
    // not left to the statics' destruction). A later job starts them again.
    void stop_threads() {
        std::vector<std::thread> ending;
        {
            std::lock_guard lock(mutex);
            stop = true;
            jobs.clear();
            warm_jobs.clear();
            ending.swap(threads);
        }
        wake.notify_all();
        for (std::thread& t : ending) t.join();
        std::lock_guard lock(mutex);
        stop = false;
    }
    void start() { // (mutex held)
        if (!threads.empty() || stop) return;
        const unsigned n = std::clamp(cpu_threads(), 2u, 8u) - 1;
        for (unsigned k = 0; k < n; ++k)
            threads.emplace_back([this, k] {
                worker_thread_started(int(k));
                run();
            });
    }
    void run() {
        std::unique_lock lock(mutex);
        for (;;) {
            wake.wait(lock, [&] { return stop || !jobs.empty() || !warm_jobs.empty(); });
            if (stop) return;
            std::deque<Job>& from = jobs.empty() ? warm_jobs : jobs;
            Job job = std::move(from.front());
            from.pop_front();
            ++running;
            lock.unlock();
            std::optional<MenuImage> hd;
            try {
                if (std::shared_ptr<const ImagePack> pack = image_pack_ref(); *pack) {
                    if (job.decode) job.original = job.decode();
                    if (!job.original.rgba.empty()) hd = (*pack)(job.original);
                }
            } catch (...) {
            }
            lock.lock();
            --running;
            finished.notify_all();
            if (!job.batch) continue;
            auto live = outstanding.find(job.batch);
            if (live == outstanding.end()) continue; // (its scene's textures are gone)
            --live->second;
            done.push_back({job.batch, job.image, std::move(hd)});
            finished.notify_all();
        }
    }
    // The head starts dropped and the calls into the pack hook over (the hook is being replaced:
    // what the old one refers to may be going).
    void quiesce() {
        std::unique_lock lock(mutex);
        warm_jobs.clear();
        finished.wait(lock, [&] { return running == 0; });
    }
    // A batch's jobs and results dropped (its scene's textures go).
    void forget(u64 batch) {
        std::lock_guard lock(mutex);
        outstanding.erase(batch);
        jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [&](const Job& j) { return j.batch == batch; }), jobs.end());
        done.erase(std::remove_if(done.begin(), done.end(), [&](const Done& d) { return d.batch == batch; }), done.end());
    }
};

void MenuRenderer::set_image_pack(ImagePack pack) {
    auto next = std::make_shared<const ImagePack>(std::move(pack));
    {
        std::lock_guard lock(image_pack_slot().mutex);
        image_pack_slot().pack = std::move(next);
    }
    HdLoader::get().quiesce();
}
void MenuRenderer::stop_loader() { HdLoader::get().stop_threads(); }

void MenuRenderer::warm(const MenuScene& scene) {
    if (!image_pack()) return;
    // The largest first (a full-screen picture's replacement is the slowest to decode: ~150 ms
    // at 4x on an Xbox), by their size in the file. The loader's threads decode the originals too.
    std::vector<u32> order(scene.file().images.size());
    std::iota(order.begin(), order.end(), 0u);
    const auto bytes = [&](u32 k) { return scene.file().images[k].size; };
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return bytes(a) > bytes(b); });
    std::vector<HdLoader::Job> head;
    size_t total = 0;
    for (u32 i : order) {
        // (up to about 160 MB of replacements at 4x; a file's bytes a pixel are 1 with a palette, 4 without)
        if (head.size() == 16 || (total + bytes(i) > 1'250'000 && total)) break;
        try {
            if (std::function<MenuImage()> job = scene.picture_job(i)) total += bytes(i), head.push_back({0, i, {}, std::move(job)});
        } catch (const std::exception&) { // (said when it is drawn)
        }
    }
    if (head.empty()) return;
    HdLoader& L = HdLoader::get();
    {
        std::lock_guard lock(L.mutex);
        for (HdLoader::Job& j : head) L.warm_jobs.push_back(std::move(j));
        while (L.warm_jobs.size() > 128) L.warm_jobs.pop_front(); // (pages loaded and never shown)
        L.start();
    }
    L.wake.notify_all();
}

MenuRenderer::~MenuRenderer() {
    release();
    clear_cache();
}

static SDL_Texture* make_menu_texture(SDL_Renderer* r, const MenuImage& img) {
    SDL_Texture* t = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, int(img.width), int(img.height));
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, img.rgba.data(), int(img.width * 4));
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}

void MenuRenderer::release() {
    forget_art(scene_);
    for (SDL_Texture* t : textures_)
        if (t) {
            hd_.erase(t);
            SDL_DestroyTexture(t);
        }
    textures_.clear();
    scene_ = nullptr;
}

void MenuRenderer::clear_cache() {
    for (auto& [scene, list] : cache_) {
        forget_art(scene);
        for (SDL_Texture* t : list)
            if (t) {
                hd_.erase(t);
                SDL_DestroyTexture(t);
            }
    }
    cache_.clear();
}

// Nothing is made here: a page's file can hold hundreds of pictures (every maker's logos and
// cars, 756 in the arcade menus) of which a screenful is drawn. Each texture is made when its
// picture is first drawn (texture_at), from its HD replacement when the packs have one
// (request_art).
std::vector<SDL_Texture*> MenuRenderer::upload(const MenuScene* scene) {
    forget_art(scene);
    std::vector<SDL_Texture*> out(scene->image_count(), nullptr);
    if (image_pack() && !out.empty()) {
        HdLoader& L = HdLoader::get();
        SceneArt art;
        art.state.assign(out.size(), kArtNew);
        {
            std::lock_guard lock(L.mutex);
            art.batch = L.next_batch++;
            L.outstanding[art.batch] = 0;
        }
        art_[scene] = std::move(art);
    }
    return out;
}

std::vector<SDL_Texture*>* MenuRenderer::textures_of(const MenuScene* scene) {
    if (scene && scene == scene_) return &textures_;
    auto it = cache_.find(scene);
    return it == cache_.end() ? nullptr : &it->second;
}

void MenuRenderer::forget_art(const MenuScene* scene) {
    if (!scene) return;
    for (auto it = art_failed_.lower_bound({scene, 0}); it != art_failed_.end() && it->first == scene;)
        it = art_failed_.erase(it);
    auto it = art_.find(scene);
    if (it == art_.end()) return;
    HdLoader::get().forget(it->second.batch);
    art_.erase(it);
}

SDL_Texture* MenuRenderer::texture_at(const MenuScene* scene, std::vector<SDL_Texture*>& list, u32 image) {
    if (image >= list.size()) return nullptr;
    if (list[image] || !scene) return list[image];
    if (art_failed_.count({scene, image})) return nullptr;
    const MenuImage img = scene->decode_image(image);
    // Its replacement asked for, if it has not been (an element drawn outside a draw list).
    if (auto a = art_.find(scene); !img.rgba.empty() && a != art_.end() && image < a->second.state.size() && a->second.state[image] == kArtNew) {
        a->second.state[image] = kArtAsked;
        HdLoader& L = HdLoader::get();
        {
            std::lock_guard lock(L.mutex);
            ++L.outstanding[a->second.batch];
            L.jobs.push_back({a->second.batch, image, img, {}});
            L.start();
        }
        L.wake.notify_one();
    }
    // The disc's picture meanwhile (and for good without a replacement).
    list[image] = img.rgba.empty() ? nullptr : make_menu_texture(r_, img);
    if (!list[image]) art_failed_.insert({scene, image});
    return list[image];
}

// Before a list is drawn: the replacements of its pictures not yet asked for go to the loader,
// with a short wait for them (longer the first time a page's file is drawn, when the screen
// is changing anyway; its pictures were given a head start when the file was loaded), so they
// are there from the frame they first show in.
void MenuRenderer::request_art(const std::vector<ElementDraw>& list, const RenderOptions& ro) {
    apply_hd(8.0);
    if (!ro.images) return;
    // The pictures without a texture yet: the scenes keep their files, and a picture is decoded here, when it is first shown.
    struct Shown {
        const MenuScene* scene;
        std::vector<SDL_Texture*>* textures;
        SceneArt* art; // (null: no image pack)
        u32 image;
        MenuImage picture;
    };
    std::vector<Shown> fresh;
    bool opened = false;
    const MenuScene* last = nullptr;
    std::vector<SDL_Texture*>* textures = nullptr;
    SceneArt* art = nullptr;
    for (const ElementDraw& d : list) {
        if (d.alpha <= 0.0f || d.hide_parts || d.kind != ElementDraw::Kind::Element || !d.element || !d.element->image) continue;
        const MenuScene* scene = d.scene ? d.scene : scene_;
        if (!scene) continue;
        if (scene != last) {
            last = scene;
            textures = &textures_for(d.scene); // (a scene first seen here gets its list, and its art_ entry)
            auto it = art_.find(scene);
            art = it == art_.end() ? nullptr : &it->second;
            if (art && !art->opened) art->opened = opened = true;
        }
        const u32 i = d.element->image->image;
        if (i >= textures->size() || (*textures)[i] || art_failed_.count({scene, i})) continue;
        if (std::any_of(fresh.begin(), fresh.end(), [&](const Shown& f) { return f.scene == scene && f.image == i; })) continue;
        fresh.push_back({scene, textures, art, i, {}});
    }
    if (fresh.empty()) return;
    const u64 t0 = SDL_GetTicksNS();
    frame_parallel(fresh.size(), [&](size_t k) { fresh[k].picture = fresh[k].scene->decode_image(fresh[k].image); });
    const u64 t1 = SDL_GetTicksNS();
    std::vector<u64> batches;
    size_t asked = 0;
    HdLoader& L = HdLoader::get();
    {
        std::unique_lock lock(L.mutex);
        for (Shown& f : fresh) {
            if (!f.art || f.image >= f.art->state.size() || f.art->state[f.image] != kArtNew) continue;
            f.art->state[f.image] = f.picture.rgba.empty() ? kArtDone : kArtAsked;
            if (f.picture.rgba.empty()) continue;
            if (batches.empty() || batches.back() != f.art->batch) batches.push_back(f.art->batch);
            ++L.outstanding[f.art->batch], ++asked;
            L.jobs.push_back({f.art->batch, f.image, f.picture, {}});
        }
        if (asked) {
            L.start();
            L.wake.notify_all();
            L.finished.wait_for(lock, std::chrono::milliseconds(opened ? 120 : 6), [&] {
                return std::all_of(batches.begin(), batches.end(), [&](u64 b) {
                    auto it = L.outstanding.find(b);
                    return it == L.outstanding.end() || it->second <= 0;
                });
            });
        }
    }
    const u64 t2 = SDL_GetTicksNS();
    const size_t hd_before = hd_.size();
    if (asked) apply_hd(opened ? 1000.0 : 8.0);
    // The disc's picture for the rest (for good, or until its replacement comes).
    for (const Shown& f : fresh) {
        SDL_Texture*& slot = (*f.textures)[f.image];
        if (slot) continue;
        if (!f.picture.rgba.empty()) slot = make_menu_texture(r_, f.picture);
        if (!slot) art_failed_.insert({f.scene, f.image});
    }
    if (opened || fresh.size() >= 16)
        LOG_INFO("menu art: %zu pictures, %zu HD (%.0f ms decoding, %.0f ms waiting, %.0f ms textures)", fresh.size(),
                 hd_.size() - hd_before, double(t1 - t0) / 1e6, double(t2 - t1) / 1e6, double(SDL_GetTicksNS() - t2) / 1e6);
}

void MenuRenderer::apply_hd(double budget_ms) {
    if (art_.empty()) return;
    HdLoader& L = HdLoader::get();
    const u64 t0 = SDL_GetTicksNS();
    for (auto& entry : art_) {
        const MenuScene* scene = entry.first;
        SceneArt& art = entry.second;
        const u64 batch = art.batch;
        for (;;) {
            HdLoader::Done d;
            {
                std::lock_guard lock(L.mutex);
                auto it = std::find_if(L.done.begin(), L.done.end(), [batch](const HdLoader::Done& x) { return x.batch == batch; });
                if (it == L.done.end()) break;
                d = std::move(*it);
                L.done.erase(it);
            }
            if (d.image < art.state.size()) art.state[d.image] = kArtDone;
            std::vector<SDL_Texture*>* list = textures_of(scene);
            if (list && d.image < list->size() && d.hd && d.hd->width && d.hd->height &&
                d.hd->rgba.size() >= size_t(d.hd->width) * d.hd->height)
                if (SDL_Texture* t = make_menu_texture(r_, *d.hd)) {
                    SDL_Texture*& slot = (*list)[d.image];
                    if (slot) hd_.erase(slot), SDL_DestroyTexture(slot);
                    slot = t;
                    hd_.insert(t);
                }
            if (double(SDL_GetTicksNS() - t0) / 1e6 >= budget_ms) return;
        }
    }
}

void MenuRenderer::set_scene(const MenuScene* scene) {
    // (The race's pause menu and replay options set theirs before each draw: the same scene
    // keeps its textures, unless it gained images.)
    const u64 load = scene ? scene->load_id() : 0;
    if (scene && scene == scene_ && load == scene_load_ && textures_.size() == scene->image_count()) return;
    release();
    scene_ = scene, scene_load_ = load;
    if (scene) textures_ = upload(scene);
}

std::vector<SDL_Texture*>& MenuRenderer::textures_for(const MenuScene* scene) {
    if (!scene || scene == scene_) return textures_;
    auto it = cache_.find(scene);
    if (it == cache_.end()) it = cache_.emplace(scene, upload(scene)).first;
    return it->second;
}

SDL_Rect destination_clip(const SDL_FRect& dst) {
    return {int(dst.x), int(dst.y), int(dst.w + 0.5f), int(dst.h + 0.5f)};
}

BesideClip beside_clip(const SDL_FRect& dst, float pixel_scale_x) {
    const SDL_Rect c = destination_clip(dst);
    const float s = pixel_scale_x > 0 ? pixel_scale_x : 1;
    const float x0 = std::floor(float(c.x) * s); // (as the renderer's pixel clip)
    const float x1 = x0 + std::ceil(float(c.w) * s);
    return {x0 / s, x1 / s};
}

float render_pixel_scale_x(SDL_Renderer* r) {
    float sx = 1, sy = 1;
    SDL_GetRenderScale(r, &sx, &sy);
    int lw = 0, lh = 0;
    SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_DISABLED;
    SDL_FRect rect{};
    if (SDL_GetRenderLogicalPresentation(r, &lw, &lh, &mode) && mode != SDL_LOGICAL_PRESENTATION_DISABLED && lw > 0 &&
        SDL_GetRenderLogicalPresentationRect(r, &rect) && rect.w > 0)
        sx *= rect.w / float(lw);
    return sx;
}

namespace {

// While a page draws: the renderer clipped to its destination (destination_clip), alpha blending; the earlier clip back after.
struct DestinationClip {
    SDL_Renderer* r;
    SDL_Rect clip, old{};
    bool had;
    DestinationClip(SDL_Renderer* renderer, const SDL_FRect& dst)
        : r(renderer), clip(destination_clip(dst)), had(SDL_RenderClipEnabled(renderer)) {
        SDL_GetRenderClipRect(r, &old);
        SDL_SetRenderClipRect(r, &clip);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    }
    ~DestinationClip() { SDL_SetRenderClipRect(r, had ? &old : nullptr); }
};

} // namespace

void MenuRenderer::draw_elements(const std::vector<ElementDraw>& list, const RenderOptions& ro,
                                 const SDL_FRect& dst) {
    request_art(list, ro);
    const DestinationClip guard(r_, dst);
    const SDL_Rect& clip = guard.clip;
    // Sharp parts (set_canvas): runs of them go into the picture between the art, as models do.
    const bool can_sharp = canvas_ && canvas_->on();
    const SDL_FRect pic = can_sharp ? canvas_->picture_rect() : SDL_FRect{};
    const SDL_Rect pic_clip{0, 0, int(pic.w), int(pic.h)};
    bool in_sharp = false, art_since = true; // (art drawn into the page / layer since the last run)
    for (const ElementDraw& d : list) {
        if (d.alpha <= 0.0f) continue;
        const Sharp k = can_sharp ? sharp(d, ro) : Sharp::No;
        const bool s = k == Sharp::Yes || (k == Sharp::Either && in_sharp);
        if (s && !in_sharp) {
            canvas_->model_begin(r_, art_since);
            in_sharp = true;
        } else if (!s && in_sharp) {
            canvas_->model_end(r_);
            SDL_SetRenderClipRect(r_, &clip);
            in_sharp = false;
            art_since = false;
        }
        const SDL_FRect& to = s ? pic : dst;
        const SDL_Rect& base = s ? pic_clip : clip;
        if (d.has_clip) {
            const float sx = to.w / kMenuWidth, sy = to.h / kMenuHeight;
            SDL_Rect c{int(to.x + d.clip.x * sx), int(to.y + (kMenuHeight - d.clip.y - d.clip.h) * sy),
                       int(d.clip.w * sx + 0.5f), int(d.clip.h * sy + 0.5f)};
            SDL_Rect both;
            if (!SDL_GetRectIntersection(&c, &base, &both)) continue;
            SDL_SetRenderClipRect(r_, &both);
        }
        if (d.kind == ElementDraw::Kind::Blur) {
            if (blur_ && d.level > 0) {
                blur_(r_, d.level);
                SDL_SetRenderClipRect(r_, &clip); // (the target may have changed)
                SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
            }
            continue;
        }
        if (!s) art_since = true;
        if (d.kind != ElementDraw::Kind::Element) draw_effect(d, to, s);
        else if (d.element) {
            drawing_ = d.scene ? d.scene : scene_;
            draw_element(*d.element, textures_for(d.scene), d, ro, to);
            drawing_ = nullptr;
        }
        if (d.has_clip) SDL_SetRenderClipRect(r_, &base);
    }
    if (in_sharp) canvas_->model_end(r_);
}

MenuRenderer::Sharp MenuRenderer::sharp(const ElementDraw& d, const RenderOptions& ro) {
    if (d.kind == ElementDraw::Kind::Arc) return Sharp::Yes;
    if (d.kind != ElementDraw::Kind::Element || !d.element) return Sharp::Either; // (flat colour: as sharp either way)
    const Element& e = *d.element;
    // (Not those whose widget callbacks run: they can draw models of their own into the canvas.)
    if (d.overlay || (d.widget && e.widget_class && !e.widget_class->empty())) return Sharp::No;
    if (e.image && !d.hide_parts && ro.images) {
        const std::vector<SDL_Texture*>& textures = textures_for(d.scene);
        if (e.image->image < textures.size() && textures[e.image->image] && hd_.count(textures[e.image->image]))
            return Sharp::Yes;
    }
    if (e.text && ro.text && text_hd_ && text_hd_(*e.text)) return Sharp::Yes;
    // The disc's pixels look the same scaled up before or after: with the run around them.
    return Sharp::Either;
}

void MenuRenderer::draw(int page, const SceneOptions& so, const RenderOptions& ro, const SDL_FRect& dst) {
    if (!scene_) return;
    const std::vector<DrawItem> items = scene_->draw_list(page, so);
    {
        std::vector<ElementDraw> ask(items.size());
        for (size_t i = 0; i < items.size(); ++i) ask[i].element = items[i].element;
        request_art(ask, ro);
    }
    const DestinationClip guard(r_, dst);
    drawing_ = scene_;
    for (const DrawItem& it : items) draw_element(*it.element, it.widget, ro, dst);
    drawing_ = nullptr;
}

void MenuRenderer::draw_element(const Element& e, bool widget, const RenderOptions& ro, const SDL_FRect& dst) {
    ElementDraw t;
    t.widget = widget;
    draw_element(e, textures_, t, ro, dst);
}

void MenuRenderer::draw_element(const Element& e, std::vector<SDL_Texture*>& textures, const ElementDraw& t,
                                const RenderOptions& ro, const SDL_FRect& dst) {
    const bool widget = t.widget;
    const float sx = dst.w / kMenuWidth, sy = dst.h / kMenuHeight;
    // Menu space has y up; (x, y) is the bottom-left corner. The transform
    // scales about the box centre and then offsets it.
    const float bx = t.has_box ? t.box.x : e.x, by = t.has_box ? t.box.y : e.y;
    const float bw = t.has_box ? t.box.w : e.w, bh = t.has_box ? t.box.h : e.h;
    const float cx = bx + bw * 0.5f + t.dx, cy = by + bh * 0.5f + t.dy;
    const float hw = bw * 0.5f * t.scale, hh = bh * 0.5f * t.scale;
    const float left = dst.x + (cx - hw) * sx, right = dst.x + (cx + hw) * sx;
    const float top = dst.y + (kMenuHeight - cy - hh) * sy, bottom = dst.y + (kMenuHeight - cy + hh) * sy;
    const SDL_FPoint corner[4] = {{left, top}, {right, top}, {right, bottom}, {left, bottom}};
    auto modulate = [&](SDL_FColor c) {
        c.r *= t.brightness * t.tint.r;
        c.g *= t.brightness * t.tint.g;
        c.b *= t.brightness * t.tint.b;
        c.a *= t.alpha;
        return c;
    };

    if (widget && widget_ && e.widget_class && !e.widget_class->empty())
        widget_(r_, e, SDL_FRect{left, top, right - left, bottom - top}, t.alpha);

    SDL_Texture* tex = nullptr;
    if (e.image && ro.images) tex = t.hide_parts ? nullptr : texture_at(drawing_ ? drawing_ : scene_, textures, e.image->image);
    if ((e.colors || tex || t.has_colors) && !t.hide_parts) {
        SDL_Vertex v[4];
        for (int i = 0; i < 4; ++i) {
            v[i].position = corner[i];
            // The layout lists colours from the bottom-left (y up): corner i takes colour 3 - i.
            const int ci = 3 - i;
            v[i].color = modulate(t.has_colors ? t.colors[ci]
                                  : e.colors   ? fcolor((*e.colors)[size_t(ci)])
                                               : SDL_FColor{1, 1, 1, 1});
            v[i].color.a *= t.corner_alpha[i];
            v[i].tex_coord = e.image ? SDL_FPoint{e.image->uv[i * 2], e.image->uv[i * 2 + 1]} : SDL_FPoint{0, 0};
        }
        static const int idx[6] = {0, 1, 2, 0, 2, 3};
        SDL_BlendMode old_mode = SDL_BLENDMODE_BLEND;
        if (t.additive && tex) {
            SDL_GetTextureBlendMode(tex, &old_mode);
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_ADD);
        }
        SDL_RenderGeometry(r_, tex, v, 4, idx, 6);
        if (t.additive && tex) SDL_SetTextureBlendMode(tex, old_mode);
    }
    if (widget_overlay_ && ((widget && e.widget_class && !e.widget_class->empty()) || t.overlay))
        widget_overlay_(r_, e, SDL_FRect{left, top, right - left, bottom - top}, t.alpha);
    if (e.text && ro.text && text_) {
        TextDrawRequest req;
        TextStyle cut;
        req.style = &*e.text;
        if (t.text) {
            cut = *e.text;
            cut.text = *t.text;
            req.style = &cut;
        }
        if (t.text_bytes >= 0 && size_t(t.text_bytes) < req.style->text.size()) {
            if (req.style != &cut) cut = *e.text;
            cut.text.resize(size_t(t.text_bytes));
            req.style = &cut;
        }
        // A marquee runs along the middle of its box whatever row its anchor names: the dealers'
        // maker tickers (title_jpn2 ..., align 0x17: bottom centre) sit centred in their bars
        // on the PS2.
        if (t.text_clip) {
            if (req.style != &cut) cut = *req.style;
            const int a = cut.align & 0x0F;
            if (a <= 8) cut.align = u16((cut.align & ~0x0F) | (3 + a % 3));
            req.style = &cut;
        }
        SDL_Rect old_clip{};
        if (t.text_clip) {
            bool had = SDL_RenderClipEnabled(r_);
            SDL_GetRenderClipRect(r_, &old_clip);
            SDL_Rect c{int(left), int(top), int(right - left + 0.5f), int(bottom - top + 0.5f)};
            SDL_Rect both = c;
            if (had) SDL_GetRectIntersection(&c, &old_clip, &both);
            SDL_SetRenderClipRect(r_, &both);
            if (!had) old_clip = {0, 0, 0, 0};
        }
        req.box = {left + t.text_dx * sx, top, right - left, bottom - top};
        req.scale_x = sx * t.scale;
        req.scale_y = sy * t.scale;
        req.font_inset = t.font_inset;
        SDL_FColor tc = text_fcolor(e.text->color);
        if (t.has_text_color) tc = {t.text_color.r, t.text_color.g, t.text_color.b, tc.a};
        req.color = modulate(tc);
        text_(r_, req);
        if (t.text_clip) SDL_SetRenderClipRect(r_, old_clip.w ? &old_clip : nullptr);
    }
    if (ro.outlines || (widget && ro.widget_labels)) {
        SDL_FRect box{left, top, right - left, bottom - top};
        if (widget)
            SDL_SetRenderDrawColor(r_, 255, 0, 255, 200);
        else
            SDL_SetRenderDrawColor(r_, 0, 255, 128, 140);
        SDL_RenderRect(r_, &box);
        if (widget && ro.widget_labels) {
            std::string label = e.widget_class && !e.widget_class->empty() ? *e.widget_class : e.name;
            SDL_RenderDebugText(r_, left + 2, top + 2, label.c_str());
        }
    }
}

void MenuRenderer::draw_effect(const ElementDraw& t, const SDL_FRect& dst, bool fine) {
    const float sx = dst.w / kMenuWidth, sy = dst.h / kMenuHeight;
    // Geometry without a texture uses the renderer's draw blend mode: `mode` for it, the earlier one back after.
    auto untextured = [&](SDL_BlendMode mode, const SDL_Vertex* vs, int nv, const int* is, int ni) {
        SDL_BlendMode old;
        SDL_GetRenderDrawBlendMode(r_, &old);
        SDL_SetRenderDrawBlendMode(r_, mode);
        SDL_RenderGeometry(r_, nullptr, vs, nv, is, ni);
        SDL_SetRenderDrawBlendMode(r_, old);
    };
    if (t.kind == ElementDraw::Kind::Quad) {
        SDL_FColor col{t.fill.r, t.fill.g, t.fill.b, t.fill.a * t.alpha};
        SDL_Vertex qv[4];
        for (int i = 0; i < 4; ++i) {
            qv[i].position = {dst.x + (t.points[i].x + t.dx) * sx, dst.y + (kMenuHeight - t.points[i].y - t.dy) * sy};
            qv[i].color = col;
            qv[i].tex_coord = {0, 0};
        }
        static const int qi[6] = {0, 1, 2, 0, 2, 3};
        untextured(SDL_BLENDMODE_BLEND, qv, 4, qi, 6);
        return;
    }
    if (!t.has_box && !t.element) return;
    const float bx = t.has_box ? t.box.x : t.element->x, by = t.has_box ? t.box.y : t.element->y;
    const float bw = t.has_box ? t.box.w : t.element->w, bh = t.has_box ? t.box.h : t.element->h;
    const float cx = bx + bw * 0.5f + t.dx, cy = by + bh * 0.5f + t.dy;
    const float hw = bw * 0.5f * t.scale, hh = bh * 0.5f * t.scale;
    const float left = dst.x + (cx - hw) * sx, right = dst.x + (cx + hw) * sx;
    const float top = dst.y + (kMenuHeight - cy - hh) * sy, bottom = dst.y + (kMenuHeight - cy + hh) * sy;
    SDL_Vertex v[6];
    int n = 4;
    static const int quad[6] = {0, 1, 2, 0, 2, 3};
    static const int strip[12] = {0, 1, 4, 0, 4, 5, 1, 2, 3, 1, 3, 4};
    const int* idx = quad;
    int ni = 6;
    auto set = [](SDL_Vertex& vx, float x, float y, SDL_FColor c) {
        vx.position = {x, y};
        vx.color = c;
        vx.tex_coord = {0, 0};
    };
    if (t.kind == ElementDraw::Kind::Arc) {
        const float pcx = (left + right) * 0.5f, pcy = (top + bottom) * 0.5f;
        const float rx = (right - left) * 0.5f, ry = (bottom - top) * 0.5f, k = 1.0f - t.arc_thickness;
        SDL_FColor col{t.fill.r, t.fill.g, t.fill.b, t.fill.a * t.alpha};
        SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
        if (!fine) {
            // 32 vertex pairs from angle level to level2 (outer, inner).
            SDL_Vertex av[64];
            int ai[31 * 6];
            for (int i = 0; i < 32; ++i) {
                float a = (t.level + (t.level2 - t.level) * float(i) / 31.0f) * 3.14159265f / 180.0f;
                float ox = std::cos(a) * rx, oy = -std::sin(a) * ry;
                set(av[2 * i], pcx + ox, pcy + oy, col);
                set(av[2 * i + 1], pcx + ox * k, pcy + oy * k, col);
            }
            for (int i = 0; i < 31; ++i) {
                int* q = ai + i * 6;
                q[0] = 2 * i, q[1] = 2 * i + 1, q[2] = 2 * i + 2, q[3] = 2 * i + 1, q[4] = 2 * i + 3, q[5] = 2 * i + 2;
            }
            SDL_RenderGeometry(r_, nullptr, av, 64, ai, 31 * 6);
            return;
        }
        // At the screen's resolution (set_canvas): segments of about 4 pixels, and a one-pixel
        // fringe fading out past the outer and inner edges (the edges smooth, as the 640 x 448
        // picture scaled up was). Rings: outer fringe, outer, inner, inner fringe.
        const float sweep = std::abs(t.level2 - t.level) * 3.14159265f / 180.0f;
        const int n = std::clamp(int(sweep * std::max(rx, ry) / 4.0f), 8, 512) + 1;
        const float fx = rx > 1 ? 1.0f / rx : 0, fy = ry > 1 ? 1.0f / ry : 0; // a pixel, per radius
        const float kin = std::max(0.0f, k);
        SDL_FColor clear = col;
        clear.a = 0;
        std::vector<SDL_Vertex> av(size_t(n) * 4);
        std::vector<int> ai;
        ai.reserve(size_t(n - 1) * 18);
        for (int i = 0; i < n; ++i) {
            float a = (t.level + (t.level2 - t.level) * float(i) / float(n - 1)) * 3.14159265f / 180.0f;
            float c = std::cos(a), sn = -std::sin(a);
            SDL_Vertex* v4 = &av[size_t(i) * 4];
            set(v4[0], pcx + c * rx * (1 + fx), pcy + sn * ry * (1 + fy), clear);
            set(v4[1], pcx + c * rx, pcy + sn * ry, col);
            set(v4[2], pcx + c * rx * kin, pcy + sn * ry * kin, col);
            set(v4[3], pcx + c * rx * std::max(0.0f, kin - fx), pcy + sn * ry * std::max(0.0f, kin - fy), clear);
        }
        for (int i = 0; i + 1 < n; ++i)
            for (int b = 0; b < 3; ++b) {
                const int p0 = i * 4 + b, p1 = p0 + 1, q0 = p0 + 4, q1 = p1 + 4;
                for (int x : {p0, p1, q0, p1, q1, q0}) ai.push_back(x);
            }
        SDL_RenderGeometry(r_, nullptr, av.data(), int(av.size()), ai.data(), int(ai.size()));
        return;
    }
    SDL_BlendMode mode = SDL_BLENDMODE_ADD;
    if (t.kind == ElementDraw::Kind::Glow) {
        // Left edge, centre column, right edge; the centre is brighter.
        SDL_FColor e{1, 1, 1, std::clamp(t.level2 * t.alpha, 0.0f, 1.0f)};
        SDL_FColor c{1, 1, 1, std::clamp(t.level * t.alpha, 0.0f, 1.0f)};
        float mid = (left + right) * 0.5f;
        set(v[0], left, top, e);
        set(v[1], mid, top, c);
        set(v[2], right, top, e);
        set(v[3], right, bottom, e);
        set(v[4], mid, bottom, c);
        set(v[5], left, bottom, e);
        n = 6;
        idx = strip;
        ni = 12;
    } else {
        SDL_FColor c;
        if (t.kind == ElementDraw::Kind::AddQuad) {
            float g = std::clamp(t.level, 0.0f, 1.0f);
            c = {g, g, g, t.alpha};
        } else {
            c = t.fill;
            c.a *= t.alpha;
            mode = SDL_BLENDMODE_BLEND;
        }
        set(v[0], left, top, c);
        set(v[1], right, top, c);
        set(v[2], right, bottom, c);
        set(v[3], left, bottom, c);
    }
    untextured(mode, v, n, idx, ni);
}

std::vector<u32> render_page_rgba(const MenuScene& scene, int page, const SceneOptions& so, const RenderOptions& ro,
                                  int width, int height, const Vfs* fonts_vfs) {
    std::vector<u32> out;
    SDL_Surface* surf = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return out;
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(surf);
    if (!r) {
        SDL_DestroySurface(surf);
        return out;
    }
    {
        text::GameFonts fonts;
        MenuRenderer mr(r);
        if (fonts_vfs && fonts.load(*fonts_vfs, r)) use_game_fonts(mr, fonts);
        mr.set_scene(&scene);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        mr.draw(page, so, ro, SDL_FRect{0, 0, float(width), float(height)});
        SDL_FlushRenderer(r);
    }
    out.resize(size_t(width) * height);
    for (int y = 0; y < height; ++y)
        std::memcpy(&out[size_t(y) * width], static_cast<const u8*>(surf->pixels) + size_t(y) * surf->pitch,
                    size_t(width) * 4);
    SDL_DestroyRenderer(r);
    SDL_DestroySurface(surf);
    return out;
}

void apply_text_inset(std::vector<ElementDraw>& list) {
    for (ElementDraw& d : list) {
        if (!d.element || !d.element->text || d.kind != ElementDraw::Kind::Element) continue;
        const int col = text_anchor(d.element->text->align).col;
        if (col == 0) d.text_dx += kTextInset;
        else if (col == 2) d.text_dx -= kTextInset;
    }
}

} // namespace gt3r::menu
