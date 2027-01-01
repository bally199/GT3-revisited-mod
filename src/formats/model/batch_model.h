// A model's primitives joined for a console or a phone, where each draw call costs the processor far more than its
// twenty triangles cost the GPU: GT3's cars are a hundred primitives, each with a small texture and a material of its own.
// The textures go on one sheet and the plain materials' colours into the vertices, and what then differs in nothing is one
// primitive. The picture stays the same.
#pragma once

#include "scene/model.h"

namespace gt3r::model {

struct BatchResult {
    size_t before = 0, after = 0; // primitives
    u32 sheet_width = 0, sheet_height = 0;
};

// Joins `m`'s primitives, level of detail by level. Not for models whose textures are changed or sampled beyond their own
// UVs later on (a wheel's spin blur, a CLUT animation).
// A mesh of level kOtherState + n is another state of level n (a car's body with its brake lamps lit), on the same sheet.
constexpr int kOtherState = 16;
BatchResult batch_model(scene::Model& m);

} // namespace gt3r::model
