#pragma once
// Worker threads for decoding in bulk (a menu file's pictures, texture packs).

namespace gt3r {

// Hardware threads to plan for (at least 1). Switch: the cores the game may use, which
// std::thread::hardware_concurrency does not report there.
unsigned cpu_threads();
// Called first thing by worker number `index` (0, 1, ...) of a pool. Switch: a new thread
// otherwise shares the main thread's core; this lets it onto the others. Nothing elsewhere.
void worker_thread_started(int index);

} // namespace gt3r
