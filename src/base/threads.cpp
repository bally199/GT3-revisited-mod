#include "base/threads.h"

#include "platform/switch_nx.h"

#include <thread>

namespace gt3r {

unsigned cpu_threads() {
#if GT3R_SWITCH
    return unsigned(platform::switch_cores());
#else
    const unsigned n = std::thread::hardware_concurrency();
    return n ? n : 1;
#endif
}

void worker_thread_started(int index) {
#if GT3R_SWITCH
    platform::switch_spread_thread(index);
#else
    (void)index;
#endif
}

} // namespace gt3r
