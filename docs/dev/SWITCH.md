# Nintendo Switch (homebrew)

GT3 Revisited as a homebrew application (`gt3r.nro`) for a Switch running custom firmware
(Atmosphère), built with the open devkitPro toolchain (devkitA64, libnx, switch-mesa). No
Nintendo SDK is involved, and no game data: you need your own disc image.

**Status: played.** It runs on a Mariko console (Atmosphère, emuMMC): 50 to 60 fps in races, replays
at 30. This page says how it is put together.

## Running it

1. Copy `gt3r.nro` to `sdmc:/switch/gt3r/gt3r.nro`.
2. Copy your disc image (`.iso` or `.chd`) into the same folder, `sdmc:/switch/gt3r/` (the SD
   card's root is looked in too). The card must take files over 4 GB: exFAT, or FAT32 with
   the image as a `.chd` under 4 GB.
3. Start the homebrew menu **with a game's memory**: hold R while starting any installed game
   (title override). From the album the homebrew menu is an applet with about 450 MB, which is
   too little; the log says which mode the game got.
4. Start GT3 Revisited. With no disc remembered it opens the first image it finds.

Everything the game writes is in `sdmc:/switch/gt3r/`: `config.ini`, `saves/`, `mods/`,
`shader_cache/` and **`gt3r.log`**, started afresh at each launch: the first thing to look at
(and send) when something fails. It names each startup step, the launch mode, the memory,
the OpenGL ES version and renderer.

## Build

GitHub Actions: the `switch-nx` workflow builds on each push to the `switch-nx` branch and by
hand; its artifact `gt3r-switch` holds `gt3r.nro`.

Locally, with devkitPro installed (`dkp-pacman -S switch-dev switch-mesa switch-zlib`) or in
its Docker image (`devkitpro/devkita64`):

```sh
cmake -S . -B build-switch -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-switch --target gt3r_nro      # build-switch/gt3r.nro
```

## How it works

- **SDL 3** has no backend for the open toolchain (its own Switch port is for licensed
  developers; devkitPro packages SDL 2). `cmake/patches/sdl-switch.patch` adds one to SDL 3.4:
  video (EGL on the console's default window: 1280 x 720 in the hand, 1920 x 1080 in the dock, made
  again when the console goes from one to the other), audio (audout, 48 kHz stereo), up to four
  controllers with rumble (the first the handheld's own or player 1's), threads and files on libnx's POSIX layer. It
  started from neomody77/sdl3-switch (zlib licence); ours asks for an OpenGL ES 3 context and
  lets SDL's threads run on every core.
- **3D** is the OpenGL ES 3 renderer written for PCs without Vulkan and used on the Xbox
  (`src/render/gpu_gles.cpp`, docs/dev/RENDERING.md), here on switch-mesa (nouveau). SDL_GPU
  has no backend on the console. The 2D renderer is SDL's `opengles2`, sharing the context.
- **Platform code** is `src/platform/switch_nx.*` (the only file that includes libnx): the
  data folder, sockets, the launch mode and memory for the log, finding disc images, and
  thread placement. `GT3R_SWITCH` marks the rest (as `GT3R_UWP` does for the Xbox).
- **Threads.** libnx starts a new thread on the main thread's core; the decoding pools
  (`base/threads.h`), the movie decoder and SDL's own threads move themselves to the cores the
  process may use.
- **Loading** runs at the system's loading speed (`platform/load_boost.h`: the processor at 1785 MHz while the disc, a
  menu's file or a race loads).
- **Saves**: the card's rename does not replace a file, so `host_rename` moves the old one aside as `<file>.old` first;
  the start puts back any that an interrupted save left (`switch_recover`).
- **Log**: lines from before `gt3r.log` opens are in `gt3r.start.log`. `args.txt` with `--env GT3R_PAD_LOG=1` logs every
  button and motor.
- **Defaults**: 720p in the hand, in the dock 1080p with the 3D at 85% (Settings has more), no web access, no MSAA, reflections at half size, replays at 30 fps,
  the program cache on. They are starting points, to be set from measurements on the console.

- **Big fields.** The processor is what runs out first, in two places. A draw call costs it far more than the twenty
  triangles in it cost the GPU, and GT3's cars are a hundred each: `formats/model/batch_model.h` puts a car's small
  textures on one sheet and joins what then draws alike, and a car far off is one model with its wheels
  (`CarVisual::far_model`). The physics shares the cars among the cores (`ExactRace::share_work`, `frame_parallel`): the
  same race, bit for bit. 32 cars at Laguna Seca: 2,700 draw calls a frame before, 920 after. `GT3R_LEAN=1` gives a PC
  the same settings, to measure it there. Phones have the joined cars too.

## Not there yet

- RetroAchievements, the mod browser and the update check's downloads (no HTTPS client yet).
- The touch screen, gyro, a single Joy-Con held sideways.
- The system keyboard (text is typed on the game's own pad keyboard).
- A file browser for the disc image (it is found in the game's folder or the card's root).
- The LAN address in the online lobby (libnx has no `getifaddrs`); online play is untested.
- Anything measured beyond the "Race perf" lines of `gt3r.log`.
