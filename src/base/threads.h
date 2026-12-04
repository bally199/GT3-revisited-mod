#pragma once
// Worker threads for decoding in bulk (a menu file's pictures, texture packs).

#include <thread>

namespace gt3r {

// Hardware threads to plan for (at least 1). Switch: the cores the game may use, which
// std::thread::hardware_concurrency does not report there.
unsigned cpu_threads();
// Called first thing by worker number `index` (0, 1, ...) of a pool. Switch: a new thread
// otherwise shares the main thread's core; this lets it onto the others. Nothing elsewhere.
void worker_thread_started(int index);

// thread.detach(), where there is one. Switch: libnx has no pthread_detach (std::thread::detach
// throws there, which ended the game at its first start), so the thread is kept, unjoined,
// for the life of the process.
void detach_thread(std::thread&& thread);

} // namespace gt3r
