#if GT3R_SWITCH
// libnx first, and none of the game's own headers after it but this file's: <switch.h> has
// global u8 .. u64 of its own.
#include <switch.h>

#include "platform/switch_nx.h"

#include <dirent.h>
#include <malloc.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace gt3r::platform {

namespace {

bool g_sockets = false;

u32 core_mask() {
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || !mask) mask = 0x7;
    return u32(mask & 0xF);
}

void find_in(const std::string& dir, std::vector<std::string>& out) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (const dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() < 5) continue;
        std::string ext = name.substr(name.size() - 4);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".iso" || ext == ".chd") out.push_back(dir + name);
    }
    closedir(d);
}

} // namespace

const std::string& switch_data_dir() {
    static const std::string dir = [] {
        mkdir("sdmc:/switch", 0777);
        mkdir("sdmc:/switch/gt3r", 0777);
        return std::string("sdmc:/switch/gt3r/");
    }();
    return dir;
}

void switch_start() {
    // Sockets (online play, the update check); without a network they fail when used.
    if (!g_sockets) g_sockets = R_SUCCEEDED(socketInitializeDefault());
}

void switch_stop() {
    if (g_sockets) socketExit();
    g_sockets = false;
}

bool switch_applet_mode() {
    const AppletType t = appletGetAppletType();
    return t != AppletType_Application && t != AppletType_SystemApplication;
}

std::string switch_describe() {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    char text[160];
    std::snprintf(text, sizeof text, "%s, %llu MB of memory (%llu MB used), %s, cores 0x%x, network %s",
                  switch_applet_mode() ? "applet mode (launched from the album)" : "application mode",
                  static_cast<unsigned long long>(total >> 20), static_cast<unsigned long long>(used >> 20),
                  appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld", unsigned(core_mask()),
                  g_sockets ? "ready" : "unavailable");
    return text;
}

std::vector<std::string> switch_find_discs() {
    std::vector<std::string> out;
    find_in(switch_data_dir(), out);
    find_in("sdmc:/", out);
    std::sort(out.begin(), out.end());
    return out;
}

unsigned switch_memory_used_mb() {
    u64 used = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    return unsigned(used >> 20);
}

unsigned switch_heap_used_mb() { return unsigned(size_t(mallinfo().uordblks) >> 20); }

unsigned long long switch_pad_buttons() {
    // (A pad state of its own, beside SDL's: reading one does not take from the other.)
    static PadState pad;
    static bool ready = false;
    if (!ready) padInitializeDefault(&pad), ready = true;
    padUpdate(&pad);
    return padGetButtons(&pad);
}

int switch_cores() {
    const u32 mask = core_mask();
    int n = 0;
    for (int c = 0; c < 4; ++c) n += (mask >> c) & 1;
    return n > 0 ? n : 1;
}

void switch_spread_thread(int index) {
    const u32 mask = core_mask();
    int cores[4], n = 0;
    for (int c = 0; c < 4; ++c)
        if ((mask >> c) & 1) cores[n++] = c;
    if (n <= 1) return;
    // (Core 0 has the main thread: workers start from the next.)
    const int preferred = cores[(1 + (index < 0 ? 0 : index)) % n];
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, preferred, mask);
}

} // namespace gt3r::platform

#endif // GT3R_SWITCH
