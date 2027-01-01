// The disc's small flat art (the race HUD's pictures, the Latin fonts) enlarged for a screen of today: its edges
// followed and drawn as sharp as the larger picture can, its shades left smooth. For art with a few flat colours; a
// texture pack's own picture of it is better still and comes first.
#pragma once

#include "base/bytes.h"

#include <atomic>
#include <memory>
#include <vector>

namespace gt3r {

// `rgba`: w x h, straight alpha. The result is w * k x h * k (k 2 to 6; anything else gives the picture back).
std::vector<u32> sharp_art(const std::vector<u32>& rgba, u32 w, u32 h, u32 k);

// How many times larger the HUD's art is worth having on a screen `lines` high (1: as it is). 0 turns it off.
void set_sharp_art(u32 times);
u32 sharp_art_times();
u32 sharp_art_times_for(int lines);

// The same done on a thread of its own (a font at 4K takes most of a second) and kept, so that the next race has it at
// once: `rgba` is there once `ready` is. Null where the art stays as it is.
struct SharpPicture {
    std::atomic<bool> ready{false};
    u32 width = 0, height = 0;
    std::vector<u32> rgba;
};
std::shared_ptr<const SharpPicture> sharp_art_soon(const std::vector<u32>& rgba, u32 w, u32 h);

} // namespace gt3r
