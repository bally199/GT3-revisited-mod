#pragma once
// Nintendo Switch homebrew (libnx; docs/dev/SWITCH.md). Compiles to nothing elsewhere.
#if GT3R_SWITCH

#include <string>
#include <vector>

namespace gt3r::platform {

// The game's folder on the SD card: sdmc:/switch/gt3r/ (made if missing). Config, saves, mods,
// gt3r.log and the disc image live there.
const std::string& switch_data_dir();
// Once, at the start: the network (sockets), and what the log should say about the console
// (how the game was launched and how much memory it has).
void switch_start();
void switch_stop();
// Launched from the album (an applet): about 450 MB of memory, too little for the game.
bool switch_applet_mode();
// A line for the log: launch mode, memory, docked or handheld.
std::string switch_describe();
// Disc images (.iso, .chd) in the game's folder and the SD card's root.
std::vector<std::string> switch_find_discs();
// Puts back what an interrupted save left as "<file>.old" with no "<file>", in `dir` (ending in '/') and `depth` folders down.
void switch_recover(const std::string& dir, int depth);
// Called by a worker thread as it starts: lets it run on any of the cores the game may use
// (a new thread otherwise shares the main thread's core), preferring core `index` mod their count.
void switch_spread_thread(int index);
// Cores the game may run threads on.
int switch_cores();
// Memory in use, MB: the process's (the system's count) and the C heap's share of it: for gt3r.log (a leak).
unsigned switch_memory_used_mb();
unsigned switch_heap_used_mb();

} // namespace gt3r::platform

#endif // GT3R_SWITCH
