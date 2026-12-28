#pragma once

namespace gt3r::platform {

// While one lives (the main thread's, around work that holds the picture up: opening the disc, a menu's file, a race's
// course and cars) a Switch runs its processor at the system's loading speed, 1785 MHz in place of 1020, and its
// graphics at their slowest: not over anything that draws frames. Nothing elsewhere. They nest.
class LoadBoost {
public:
#if GT3R_SWITCH
    explicit LoadBoost(bool on = true);
    ~LoadBoost();

private:
    bool on_;
#else
    explicit LoadBoost(bool = true) {}
    ~LoadBoost() {} // (so an unused one is no warning)
#endif
public:
    LoadBoost(const LoadBoost&) = delete;
    LoadBoost& operator=(const LoadBoost&) = delete;
};

} // namespace gt3r::platform
