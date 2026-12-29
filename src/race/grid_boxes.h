#pragma once

// The start boxes painted on the road for the places a course's own paint does not reach (ours: GT3 paints up to eight, for
// its six cars). In a bigger field each car past the course's grid table stands on a place made along the course's line
// (sim/exact/start.h made_grid_slot); this paints its box there as GT3's are: a bar ahead of the car and a tick back from
// each end, worn white. Drawn right after the scenery, on the road's own surface.

#include "render/gpu_model.h"
#include "render/view3d.h"
#include "scene/model.h"

#include <functional>
#include <memory>
#include <vector>

namespace gt3r::race {

class GridBoxes {
public:
    // A place: its middle on the road and the direction the car on it faces (world, y up).
    struct Place {
        render::Vec3 pos, forward;
    };
    // The road at (x, z) at or under y: its height, false off the road; `light` the light on the paint there (0..1 each).
    using Ground = std::function<bool(float x, float z, float y, float& height, render::Vec3& light)>;
    // The boxes as a model: one primitive over one texture. Pieces off the road are left out.
    static scene::Model build(const std::vector<Place>& places, const Ground& ground);
    void load(render::GpuContext& ctx, const std::vector<Place>& places, const Ground& ground);
    void clear() { gpu_.reset(); }
    bool active() const { return gpu_ != nullptr; }
    void add_items(std::vector<render::DrawItem>& items) const;

private:
    std::unique_ptr<render::GpuModel> gpu_;
};

} // namespace gt3r::race
