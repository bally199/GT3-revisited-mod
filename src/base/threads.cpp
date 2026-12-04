#include "base/threads.h"

#include "platform/switch_nx.h"

#include <mutex>
#include <thread>
#include <vector>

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

void detach_thread(std::thread&& thread) {
#if GT3R_SWITCH
    // (Never destroyed: a joinable std::thread's destructor ends the program.)
    static std::mutex* mutex = new std::mutex;
    static std::vector<std::thread>* kept = new std::vector<std::thread>;
    std::lock_guard lock(*mutex);
    kept->push_back(std::move(thread));
#else
    thread.detach();
#endif
}

} // namespace gt3r
