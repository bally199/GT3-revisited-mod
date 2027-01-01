// The HUD's flat art enlarged (formats/sharp_art.h).

#include "test_framework.h"

#include "formats/sharp_art.h"

using namespace gt3r;

TEST(sharp_art_flat_and_edges) {
    // A filled corner: its colours stay, its edge stays where it was, and no new colour but between the two.
    constexpr u32 kW = 16, kH = 16, kOn = 0xFF20A0F0u, kOff = 0x0020A0F0u;
    std::vector<u32> px;
    for (u32 y = 0; y < kH; ++y)
        for (u32 x = 0; x < kW; ++x) px.push_back(x + y < 16 ? kOn : kOff);
    const std::vector<u32> big = sharp_art(px, kW, kH, 4);
    CHECK(big.size() == size_t(kW * 4) * (kH * 4));
    if (big.size() != size_t(kW * 4) * (kH * 4)) return;
    CHECK(big[0] == kOn);
    CHECK((big.back() >> 24) == 0);
    size_t soft = 0;
    for (const u32 c : big) soft += (c >> 24) > 8 && (c >> 24) < 247;
    CHECK(soft < 64 * 5); // (a thin edge, not a blur)
    CHECK(sharp_art(px, kW, kH, 1) == px);
}

TEST(sharp_art_by_screen) {
    CHECK(sharp_art_times_for(448) == 1);
    CHECK(sharp_art_times_for(720) == 2);
    CHECK(sharp_art_times_for(1080) == 3);
    CHECK(sharp_art_times_for(2160) == 5);
    CHECK(sharp_art_times_for(4320) == 5);
}
