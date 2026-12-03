# Nintendo Switch homebrew (docs/dev/SWITCH.md): included by CMakeLists.txt when the toolchain
# is devkitPro's (NINTENDO_SWITCH). Building gt3r also writes gt3r.nro, the file that goes on
# the SD card (sdmc:/switch/gt3r/gt3r.nro).
#
#   cmake -S . -B build-switch -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
#         -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-switch --target gt3r_nro
#
# The 3D renderer is OpenGL ES 3 from switch-mesa (the console's open nouveau driver), which the
# SDL patch (cmake/patches/sdl-switch.patch) opens a context for; SDL_GPU has no backend here.

# switch-mesa, all static with references both ways (EGL holds the driver), then libnx, which
# the toolchain adds last.
# (Plain flags: CMake has no RESCAN link group for this toolchain. SDL is in the group: its video
# driver is what calls EGL, and CMake puts the game's own libraries after anything named here.)
target_link_libraries(gt3r PRIVATE -Wl,--start-group gt3r_engine SDL3::SDL3 EGL GLESv2 glapi drm_nouveau -Wl,--end-group)

nx_generate_nacp(
  OUTPUT ${CMAKE_BINARY_DIR}/gt3r.nacp
  NAME "GT3 Revisited"
  AUTHOR "GT3 Revisited contributors"
  VERSION "${GT3R_VERSION}")
nx_create_nro(gt3r
  OUTPUT ${CMAKE_BINARY_DIR}/gt3r.nro
  ICON ${CMAKE_SOURCE_DIR}/packaging/switch/icon.jpg
  NACP ${CMAKE_BINARY_DIR}/gt3r.nacp)
