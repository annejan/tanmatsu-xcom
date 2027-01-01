# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# OpenXcom as an ESP-IDF component.
#
# The game comes from the OpenXcom/ submodule, unchanged, and yaml-cpp from
# the yaml-cpp/ submodule (0.8.0). The source list is every .cpp file under
# upstream's src/, as upstream's own src/CMakeLists.txt lists them, less the
# parts the badge leaves out: OpenGL (no GPU), the hqx and xBRZ scalers
# (hqx's init.cpp has a 64 MB table; port/oxc_stubs.cpp has empty versions
# for Zoom.cpp) and the macOS files. A submodule bump picks up new files.
#
# shim/ has the SDL 1.2 headers (from sdl12-compat), SDL_mixer's, and the
# SDL_gfx declarations; port/ implements the part of SDL 1.2, SDL_mixer and
# SDL_gfx that the game uses on top of the badge.

set(OXC ${CMAKE_CURRENT_LIST_DIR}/OpenXcom)
set(SRC ${OXC}/src)
set(YAML ${CMAKE_CURRENT_LIST_DIR}/yaml-cpp)

if(NOT EXISTS ${SRC}/main.cpp OR NOT EXISTS ${YAML}/src/parser.cpp)
    message(FATAL_ERROR "OpenXcom or yaml-cpp is missing. Run: git submodule update --init")
endif()

file(GLOB_RECURSE game_srcs ${SRC}/*.cpp)
list(FILTER game_srcs EXCLUDE REGEX "/src/apple/")
list(FILTER game_srcs EXCLUDE REGEX "/Engine/OpenGL\\.cpp$")
list(FILTER game_srcs EXCLUDE REGEX "/Engine/Scalers/(hq[234]x|init|xbrz)\\.cpp$")
if(NOT game_srcs)
    message(FATAL_ERROR "No sources found in ${SRC}")
endif()

file(GLOB yaml_srcs ${YAML}/src/*.cpp)

# The globe's shading without the surface cache (which would take about 7 MB
# of PSRAM) is in double, which the P4 does in software. A copy of Globe.cpp
# in the build folder has that one function body replaced by
# port/globe_shade.inc, in float. If upstream changes the two lines, the
# configure stops here: compare port/globe_shade.inc with the new code.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
set(globe_in ${SRC}/Geoscape/Globe.cpp)
set(globe_out ${CMAKE_CURRENT_BINARY_DIR}/patched/Geoscape/Globe.cpp)
file(READ ${globe_in} globe_text)
set(globe_old "\t\tCord earth = static_data.circle_norm(0., 0., radius, offset.x, offset.y);\n\t\tCreateShadow::func(dest, earth, sun, noise, 0);\n")
string(FIND "${globe_text}" "${globe_old}" globe_at)
if(globe_at EQUAL -1)
    message(FATAL_ERROR "Globe.cpp changed: CreateShadowWithoutCache::func not found. See port/globe_shade.inc.")
endif()
string(REPLACE "${globe_old}" "#include \"${CMAKE_CURRENT_LIST_DIR}/port/globe_shade.inc\"\n" globe_text "${globe_text}")
# Written only when it changes: no rebuild of Globe.cpp on every configure.
set(globe_now "")
if(EXISTS ${globe_out})
    file(READ ${globe_out} globe_now)
endif()
if(NOT globe_now STREQUAL globe_text)
    file(WRITE ${globe_out} "${globe_text}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${globe_in} ${CMAKE_CURRENT_LIST_DIR}/port/globe_shade.inc)
list(REMOVE_ITEM game_srcs ${globe_in})
list(APPEND game_srcs ${globe_out})
endif()

# The platform layer, and the pieces shared with the other Tanmatsu ports
# (display.c, panel_refresh.c, audio_out.c, sdlog.c, crashlog.c,
# usb_mouse.c, from tanmatsu-devilutionx).
set(port_srcs
    port/audio_out.c
    port/badge_script.c
    port/crashlog.c
    port/display.c
    port/img_lbm.c
    port/launcher_volume.c
    port/oxc_stubs.cpp
    port/oxc_tanmatsu.cpp
    port/panel_refresh.c
    port/profiler.c
    port/sdcache.c
    port/sdl12_audio.c
    port/sdl12_core.c
    port/sdl12_events.c
    port/sdl12_mixer.c
    port/sdl12_thread.c
    port/sdl12_video.c
    port/sdl_gfx.c
    port/sdlog.c
    port/usb_mouse.c
)

idf_component_register(
    SRCS ${game_srcs} ${yaml_srcs} ${port_srcs}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS shim ${YAML}/include
    PRIV_REQUIRES badge-bsp badge_hid esp_driver_i2s esp_driver_ppa esp_lcd esp_mm esp_pm esp_timer esp_app_format nvs_flash pthread sdmmc
    LDFRAGMENTS linker.lf
)

# Upstream includes its own headers by relative path only. Its src/ must not
# be on the include path: src/dirent.h (for Windows) would hide picolibc's.
set_property(SOURCE port/oxc_stubs.cpp APPEND PROPERTY COMPILE_OPTIONS -iquote${SRC})
# The patched Globe.cpp finds its neighbours from the build folder.
# -fno-math-errno: sqrtf becomes one fsqrt.s, not a library call.
set_property(SOURCE ${globe_out} APPEND PROPERTY COMPILE_OPTIONS -iquote${SRC}/Geoscape -fno-math-errno)

set(game_defs
    # No GPU: OpenXcom's OpenGL renderer is left out.
    __NO_OPENGL
)
set_property(SOURCE ${game_srcs} APPEND PROPERTY COMPILE_DEFINITIONS ${game_defs})
set_property(SOURCE ${yaml_srcs} APPEND PROPERTY COMPILE_DEFINITIONS YAML_CPP_STATIC_DEFINE)
set_property(SOURCE ${yaml_srcs} APPEND PROPERTY COMPILE_OPTIONS -iquote${YAML}/src)

# Declarations that picolibc lacks (popen, pclose).
set_property(SOURCE ${game_srcs} ${yaml_srcs} APPEND PROPERTY COMPILE_OPTIONS
    -include ${CMAKE_CURRENT_LIST_DIR}/port/oxc_prefix.h)

# Upstream's code is not ours to fix: no warnings for it.
set_property(SOURCE ${game_srcs} ${yaml_srcs} APPEND PROPERTY COMPILE_OPTIONS -w)

# C++17 for the game, yaml-cpp and the port's C++ files. OpenXcom throws and
# catches exceptions and uses dynamic_cast: the sdkconfig turns on
# CONFIG_COMPILER_CXX_EXCEPTIONS and CONFIG_COMPILER_CXX_RTTI.
foreach(src ${game_srcs} ${yaml_srcs} port/oxc_tanmatsu.cpp port/oxc_stubs.cpp)
    set_property(SOURCE ${src} APPEND PROPERTY COMPILE_OPTIONS -std=gnu++17)
endforeach()

# shared_ptr: this toolchain's libstdc++ is configured without the atomic
# lock policy, so every shared_ptr control block makes its own FreeRTOS mutex
# through pthread_mutex_init(), in internal RAM. yaml-cpp makes thousands; the
# init then fails without a word, and the destructor destroys a mutex that was
# never made: a crash in the loader on the first start (NOTES.md, build 1).
# The atomic policy uses the RISC-V atomics and no mutex. Every C++ file of
# this component uses it, so all its shared_ptr types agree.
target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-D_GLIBCXX_HAVE_ATOMIC_LOCK_POLICY>)

# Size: the app partition is 3200K. Most of the game is menus and rules,
# built for size. The drawing code (Engine: surfaces, fonts, palettes; the
# globe; the battlescape map) is built for speed.
set_property(SOURCE ${game_srcs} ${yaml_srcs} APPEND PROPERTY COMPILE_OPTIONS -Os)
set(hot_srcs ${game_srcs})
list(FILTER hot_srcs INCLUDE REGEX "/src/(Engine/[^/]*|Geoscape/Globe|Battlescape/Map|Battlescape/Camera|Battlescape/TileEngine|Battlescape/Pathfinding)\\.cpp$")
#set_property(SOURCE ${hot_srcs} APPEND PROPERTY COMPILE_OPTIONS -O2)
# The release build has about 210 KB more room than the debug build (no log
# strings, no crash record): there the code that the profile and the
# playtests found slow is built for speed. The yaml-cpp parser (16-22 s of
# rulesets at start-up, build 4), the alien turn (AI, line of sight,
# pathfinding) and the sprite drawing of the battlescape, and the surfaces.
# Measured cost before the linker drops unused code: about 135 KB. The emitter
# (saves) and the menus stay small.
if(OXC_RELEASE)
    set(fast_srcs ${game_srcs} ${yaml_srcs})
    list(FILTER fast_srcs INCLUDE REGEX "/yaml-cpp/src/(scanner|scantoken|scanscalar|scantag|singledocparser|nodebuilder|node_data|exp|parser|regex_yaml|convert|stream|tag|memory|simplekey|node|directives)\\.cpp$|/src/Battlescape/(AIModule|TileEngine|Pathfinding|UnitSprite|Map|ProjectileFlyBState|UnitWalkBState|Projectile|Camera)\\.cpp$|/src/Engine/(Surface|SurfaceSet|Screen|Palette|InteractiveSurface)\\.cpp$|/src/Interface/Text\\.cpp$")
    set_property(SOURCE ${fast_srcs} APPEND PROPERTY COMPILE_OPTIONS -O2)
endif()
set_property(SOURCE ${port_srcs} APPEND PROPERTY COMPILE_OPTIONS -O2)

# main() is upstream's entry; ESP-IDF's is app_main(). port/oxc_tanmatsu.cpp
# starts openxcom_main() on a task.
set_property(SOURCE ${SRC}/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS main=openxcom_main)

# exit() goes back to the launcher. The panel driver's callbacks go through
# port/panel_refresh.c, for the refresh signal.
# The SD card's sectors go through port/sdcache.c.
foreach(sym exit esp_lcd_dpi_panel_register_event_callbacks
        sdmmc_read_sectors sdmmc_write_sectors sdmmc_erase_sectors)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${sym}")
endforeach()
# Keep a crash report for the next run (port/crashlog.c)
if(NOT OXC_RELEASE)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
endif()
