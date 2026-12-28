#include "base/log.h"

#include <SDL3/SDL_log.h>

#include <cstdio>

#if GT3R_SWITCH
#include "platform/switch_nx.h"
#endif
#if GT3R_UWP || GT3R_SWITCH
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

#include <mutex>
#include <string>
#endif

#if GT3R_UWP || GT3R_SWITCH
namespace {

// Xbox, Switch: no console, and SDL's log goes to the debugger only, so the lines from before the game's
// log file is open (base/log_file.h), SDL's own included (video, render: why a GL context failed), go to
// gt3r.start.log in the user data folder (LocalState; Device Portal's File explorer shows it), each written
// out at once. stop_start_log ends it: two files open on gt3r.log kept the buffered one from ever opening
// on the Switch, and every line of a race then waited for the SD card.
std::mutex g_start_mutex;
std::FILE* g_start_file = nullptr;
bool g_start_tried = false;
SDL_LogOutputFunction g_default_output = nullptr;
void* g_default_userdata = nullptr;

void SDLCALL uwp_log_output(void* userdata, int category, SDL_LogPriority priority, const char* message) {
    (void)userdata;
    if (g_default_output) g_default_output(g_default_userdata, category, priority, message);
    std::lock_guard<std::mutex> lock(g_start_mutex);
    std::FILE*& file = g_start_file;
    if (!g_start_tried) {
        g_start_tried = true;
#if GT3R_SWITCH
        // (The SD card: sdmc:/switch/gt3r/gt3r.start.log.)
        file = std::fopen((gt3r::platform::switch_data_dir() + "gt3r.start.log").c_str(), "w");
#else
        if (char* dir = SDL_GetPrefPath("GT3Revisited", "GT3Revisited")) {
            file = std::fopen((std::string(dir) + "gt3r.start.log").c_str(), "w");
            SDL_free(dir);
        }
#endif
    }
    if (!file) return;
    static const char* const kPriorities[] = {"", "TRACE", "VERBOSE", "DEBUG", "INFO", "WARN", "ERROR", "CRITICAL"};
    const char* p = priority > 0 && priority < int(SDL_arraysize(kPriorities)) ? kPriorities[priority] : "?";
    if (category == SDL_LOG_CATEGORY_APPLICATION) std::fprintf(file, "%s: %s\n", p, message);
    else std::fprintf(file, "%s: [SDL %d] %s\n", p, category, message);
    std::fflush(file);
}

struct UwpLogSetup {
    UwpLogSetup() {
        SDL_GetLogOutputFunction(&g_default_output, &g_default_userdata);
        SDL_SetLogOutputFunction(uwp_log_output, nullptr);
#if GT3R_UWP
        // SDL's own reports on video, rendering, audio, input and the system (EGL, ANGLE, the window).
        SDL_SetLogPriority(SDL_LOG_CATEGORY_VIDEO, SDL_LOG_PRIORITY_DEBUG);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_RENDER, SDL_LOG_PRIORITY_DEBUG);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_SYSTEM, SDL_LOG_PRIORITY_DEBUG);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_AUDIO, SDL_LOG_PRIORITY_DEBUG);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_INPUT, SDL_LOG_PRIORITY_DEBUG);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_ERROR, SDL_LOG_PRIORITY_DEBUG);
#endif
    }
};

} // namespace
#endif

namespace gt3r {

static LogLevel g_level = LogLevel::Info;

void log_set_level(LogLevel level) { g_level = level; }

void stop_start_log() {
#if GT3R_UWP || GT3R_SWITCH
    std::lock_guard<std::mutex> lock(g_start_mutex);
    g_start_tried = true;
    if (g_start_file) std::fclose(g_start_file);
    g_start_file = nullptr;
#endif
}

void log_message(LogLevel level, const char* fmt, ...) {
    if (level < g_level) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    // SDL_Log routes to logcat on Android and stderr/console elsewhere.
    SDL_LogPriority prio = SDL_LOG_PRIORITY_INFO;
    switch (level) {
    case LogLevel::Debug: prio = SDL_LOG_PRIORITY_DEBUG; break;
    case LogLevel::Info: prio = SDL_LOG_PRIORITY_INFO; break;
    case LogLevel::Warn: prio = SDL_LOG_PRIORITY_WARN; break;
    case LogLevel::Error: prio = SDL_LOG_PRIORITY_ERROR; break;
    }
#if GT3R_UWP || GT3R_SWITCH
    static UwpLogSetup setup; // the first log line installs the gt3r.start.log output
    (void)setup;
#endif
    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, prio, "%s", buf);
}

} // namespace gt3r
