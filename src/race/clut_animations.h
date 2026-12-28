#pragma once

// The CLUT animations of a race's course models (formats/clut_animation.h), played as the game
// plays them: every animation back to its first frame when a run starts, then the start signal
// for the run's countdown; advanced by 1/60 s per race step (not while paused); the new
// colours handed to the models once per drawn frame (GpuModel::update_palettes: only the textures
// something samples are uploaded). The game plays those of the scenery, the slot 5
// scenery, the wet-road reflection, the backdrop and the billboards.

#include "formats/model/gtm1.h"
#include "render/gpu_model.h"

#include <vector>

namespace gt3r::race {

class ClutAnimations {
public:
    // `sets`' `first` index `model`'s textures.
    void add(render::GpuModel* model, std::vector<gtm1::ClutSet>&& sets);
    bool empty() const { return models_.empty(); }

    // A run's start; `countdown` seconds of start hold (0 without one).
    void restart(float countdown);
    void animate(float seconds);
    // Hands the models the colours changed since the last call.
    void upload();
    // The same for the processors of the Xbox and the Switch: only the textures a draw has used in the last frames (the
    // others keep their old colours until they are seen again), for about `budget_ms`; the rest wait for the next frames,
    // each in its turn. Special Stage Route 5's signs fade all the time, 16 of them a frame; most are 16 x 16 or 32 x 32,
    // so what costs is not their texels but sending each level of each on its own (gles::update_levels). Returns how many.
    int upload_drawn(double budget_ms);
    // Every animation's state (ours: photo mode puts it back after drawing other times; the next
    // upload() recolours what differs).
    std::vector<ClutPlayer> state() const;
    void set_state(const std::vector<ClutPlayer>& s);

private:
    struct Model {
        render::GpuModel* gpu = nullptr;
        std::vector<gtm1::ClutSet> sets;
    };
    std::vector<Model> models_;
    size_t turn_ = 0; // upload_drawn: the record (counted over every set) to start from
    struct Work {
        gtm1::ClutSet* set = nullptr;
        render::GpuModel* gpu = nullptr;
        size_t record = 0, place = 0;
        std::vector<std::vector<u32>> levels;
        u8 min_alpha = 0;
    };
    std::vector<Work> work_; // (kept: its vectors)
    std::vector<render::GpuModel::PaletteUpdate> palettes_; // (upload()'s, reused)
};

} // namespace gt3r::race
