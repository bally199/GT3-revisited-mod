#include "base/threads.h"

#include "platform/switch_nx.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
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

namespace {
struct FrameWorkers {
    std::mutex mutex;
    std::condition_variable wake, done;
    std::vector<std::thread> threads;
    bool started = false, stop = false;
    // The work under way (null: none). A helper joins it under the mutex (`inside`), so the caller,
    // which takes the job away when no index is left, waits only for the helpers that did.
    void (*work)(void*, size_t) = nullptr;
    void* context = nullptr;
    size_t count = 0;
    std::atomic<unsigned> serial{0}, inside{0};
    std::atomic<size_t> next{0};
    std::atomic<bool> busy{false};

    static void rest() {
#if defined(__aarch64__) && !defined(_MSC_VER)
        __asm__ __volatile__("yield");
#elif defined(__x86_64__) && !defined(_MSC_VER)
        __builtin_ia32_pause();
#endif
    }
    // Waits awake for `ready`, a tenth of a millisecond at most: a sleeping thread takes about as long to wake.
    template <class Ready>
    static bool spin(const Ready& ready) {
        const auto start = std::chrono::steady_clock::now();
        do {
            for (int k = 0; k < 64; ++k) {
                if (ready()) return true;
                rest();
            }
        } while (std::chrono::steady_clock::now() - start < std::chrono::microseconds(100));
        return false;
    }

    void run(int index) {
        worker_thread_started(index);
        unsigned seen = 0;
        std::unique_lock lock(mutex);
        for (;;) {
            if (seen) {
                lock.unlock();
                spin([&] { return serial.load(std::memory_order_relaxed) != seen; });
                lock.lock();
            }
            wake.wait(lock, [&] { return stop || (work && serial != seen); });
            if (stop) return;
            seen = serial;
            const auto fn = work;
            void* const c = context;
            const size_t n = count;
            ++inside;
            lock.unlock();
            for (size_t k; (k = next.fetch_add(1)) < n;) fn(c, k);
            lock.lock();
            if (--inside == 0) done.notify_one();
        }
    }
};
FrameWorkers& frame_workers() {
    static FrameWorkers* w = new FrameWorkers; // (never destroyed: stop_frame_workers ends its threads)
    return *w;
}
} // namespace

void frame_parallel(size_t n, void (*work)(void*, size_t), void* context) {
    FrameWorkers& w = frame_workers();
    if (n < 2 || w.busy.exchange(true, std::memory_order_acquire)) {
        for (size_t k = 0; k < n; ++k) work(context, k);
        return;
    }
    struct Free {
        std::atomic<bool>& busy;
        ~Free() { busy.store(false, std::memory_order_release); }
    } const free{w.busy};
    if (!w.started) {
        w.started = true;
        const unsigned helpers = std::clamp(cpu_threads(), 1u, 4u) - 1;
        for (unsigned i = 0; i < helpers; ++i) {
            try {
                w.threads.emplace_back([&w, i] { w.run(int(i)); });
            } catch (const std::exception&) {
                break;
            }
        }
    }
    if (w.threads.empty()) {
        for (size_t k = 0; k < n; ++k) work(context, k);
        return;
    }
    {
        std::lock_guard lock(w.mutex);
        w.work = work, w.context = context, w.count = n;
        w.next = 0;
        ++w.serial;
    }
    w.wake.notify_all();
    for (size_t k; (k = w.next.fetch_add(1)) < n;) work(context, k);
    {
        std::lock_guard lock(w.mutex);
        w.work = nullptr; // (none joins any more)
    }
    if (FrameWorkers::spin([&] { return w.inside.load(std::memory_order_acquire) == 0; })) return;
    std::unique_lock lock(w.mutex);
    w.done.wait(lock, [&] { return w.inside == 0; });
}

void stop_frame_workers() {
    FrameWorkers& w = frame_workers();
    {
        std::lock_guard lock(w.mutex);
        w.stop = true;
    }
    w.wake.notify_all();
    for (std::thread& t : w.threads) t.join();
    w.threads.clear();
    w.started = w.stop = false;
}

} // namespace gt3r
