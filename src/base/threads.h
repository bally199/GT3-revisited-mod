#pragma once
// Worker threads for decoding in bulk (a menu file's pictures, texture packs).

#include <cstddef>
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

// work(k) for every k < n, shared between this thread and a few helpers kept waiting for it (as many as
// cores may help, at most 3; started at the first use): for a few hundred microseconds of work every
// frame, where starting threads (base/parallel_for.h) would cost more than it saves. One caller at a
// time (the main thread; another one, and a call from inside `work`, does it all itself). `work` must not throw. The
// helpers stay awake a moment after a job: several in a row (a race step's) wake them once.
void frame_parallel(size_t n, void (*work)(void* context, size_t k), void* context);
template <class Work>
void frame_parallel(size_t n, const Work& work) {
    frame_parallel(n, [](void* c, size_t k) { (*static_cast<const Work*>(c))(k); }, const_cast<Work*>(&work));
}
// The same, or on this thread alone when not `shared`.
template <class Work>
void frame_parallel_if(bool shared, size_t n, const Work& work) {
    if (shared) return frame_parallel(n, work);
    for (size_t k = 0; k < n; ++k) work(k);
}
// Ends the helpers (before the program does; a later frame_parallel starts them again).
void stop_frame_workers();

} // namespace gt3r
