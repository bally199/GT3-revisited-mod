#include "race/clut_animations.h"

#include "base/threads.h"
#include "render/gpu_context.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>

namespace gt3r::race {

void ClutAnimations::add(render::GpuModel* model, std::vector<gtm1::ClutSet>&& sets) {
    if (!model || sets.empty()) return;
    for (gtm1::ClutSet& s : sets) {
        const std::vector<u32> records = s.textures.records();
#if GT3R_UWP || GT3R_SWITCH || GT3R_CONSOLE_PATHS // (upload_drawn recolours them too)
        std::vector<std::vector<u8>> texels;
        for (const ClutTextures::Record& r : s.textures.record_list()) texels.push_back(r.texels);
#else
        std::vector<std::vector<u8>> texels = s.textures.take_texels();
#endif
        for (size_t i = 0; i < records.size(); ++i) model->index_texture(size_t(s.first) + records[i], std::move(texels[i]));
    }
    models_.push_back({model, std::move(sets)});
}

void ClutAnimations::restart(float countdown) {
    for (Model& m : models_)
        for (gtm1::ClutSet& s : m.sets) {
            s.textures.player().reset();
            s.textures.player().start_signal(countdown);
        }
}

void ClutAnimations::animate(float seconds) {
    for (Model& m : models_)
        for (gtm1::ClutSet& s : m.sets) s.textures.player().update(seconds);
}

std::vector<ClutPlayer> ClutAnimations::state() const {
    std::vector<ClutPlayer> s;
    for (const Model& m : models_)
        for (const gtm1::ClutSet& c : m.sets) s.push_back(c.textures.player());
    return s;
}

void ClutAnimations::set_state(const std::vector<ClutPlayer>& s) {
    size_t i = 0;
    for (Model& m : models_)
        for (gtm1::ClutSet& c : m.sets)
            if (i < s.size()) c.textures.player() = s[i++];
}

void ClutAnimations::upload() {
    for (Model& m : models_) {
        palettes_.clear();
        for (gtm1::ClutSet& s : m.sets)
            for (const ClutTextures::Record* r : s.textures.refresh_palettes()) {
                palettes_.push_back({size_t(s.first) + r->index, {}});
                s.textures.palette(*r, palettes_.back().colors);
            }
        if (!palettes_.empty()) m.gpu->update_palettes(palettes_);
    }
}

int ClutAnimations::upload_drawn(double budget_ms) {
    const Uint64 t0 = SDL_GetTicksNS();
    // The stale records that are in sight, in the order of their turns.
    size_t n = 0, place = 0;
    for (Model& m : models_)
        for (gtm1::ClutSet& s : m.sets) {
            s.textures.mark_changed();
            const std::vector<ClutTextures::Record>& records = s.textures.record_list();
            for (size_t k = 0; k < records.size(); ++k, ++place) {
                // (4 frames: the reflection map's faces and the wet road's buffer are not redrawn every frame)
                if (!records[k].stale || !m.gpu->texture_drawn(size_t(s.first) + records[k].index, 4)) continue;
                if (n == work_.size()) work_.emplace_back();
                Work& w = work_[n++];
                w.set = &s, w.gpu = m.gpu, w.record = k, w.place = place;
            }
        }
    if (n == 0) return 0;
    const auto first = std::partition_point(work_.begin(), work_.begin() + std::ptrdiff_t(n), [&](const Work& w) { return w.place < turn_; });
    std::rotate(work_.begin(), first, work_.begin() + std::ptrdiff_t(n));
    size_t done = 0;
    while (done < n) {
        // As many as make a piece of work worth its transfer.
        size_t count = 0, texels = 0;
        while (done + count < n && count < 32 && texels < 64 * 1024) {
            const Work& w = work_[done + count++];
            texels += w.set->textures.record_list()[w.record].texels.size();
        }
        auto make = [&](size_t i) {
            Work& w = work_[done + i];
            w.set->textures.recolour_record(w.record);
            const ClutTextures::Record& r = w.set->textures.record_list()[w.record];
            u32 lw = r.width, lh = r.height;
            w.levels.resize(render::mip_levels(lw, lh) - 1);
            const u32* above = r.rgba.data();
            for (std::vector<u32>& level : w.levels) {
                render::half_size_into(above, lw, lh, level);
                lw = std::max(1u, lw / 2), lh = std::max(1u, lh / 2), above = level.data();
            }
            u32 lo = 0xFFFFFFFFu;
            for (u32 c : r.rgba) lo = std::min(lo, c); // (alpha is the top byte)
            w.min_alpha = u8(lo >> 24);
        };
        // Waking the helpers takes longer than recolouring a course's signs (16 x 16 to 128 x 32 texels).
        if (texels >= 64 * 1024) frame_parallel(count, make);
        else
            for (size_t i = 0; i < count; ++i) make(i);
        auto update = [&](const Work& w) {
            const ClutTextures::Record& r = w.set->textures.record_list()[w.record];
            return render::GpuModel::TextureUpdate{size_t(w.set->first) + r.index, &r.rgba, &w.levels, w.min_alpha};
        };
        std::vector<size_t> alone; // to send by themselves
#if GT3R_GLES
        std::vector<render::gles::LevelUpdate> levels;
        for (size_t i = done; i < done + count; ++i)
            if (!render::gles::active() || !work_[i].gpu->add_levels(update(work_[i]), levels)) alone.push_back(i);
        if (!render::gles::update_levels(levels)) {
            alone.clear();
            for (size_t i = done; i < done + count; ++i) alone.push_back(i);
        }
#else
        for (size_t i = done; i < done + count; ++i) alone.push_back(i);
#endif
        for (size_t i : alone) work_[i].gpu->update_textures({update(work_[i])});
        done += count;
        turn_ = work_[done - 1].place + 1;
        if (double(SDL_GetTicksNS() - t0) / 1e6 >= budget_ms) break;
    }
    return int(done);
}

} // namespace gt3r::race
