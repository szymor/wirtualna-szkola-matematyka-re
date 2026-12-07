# Wirtualna Szkoła – Matematyka: reimplementation of the YDP "GraphBoard" player.
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(wsm VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic -Wshadow)
endif()

# Headless core: VFS, byte readers, format readers. No SDL, no window.
add_library(wsmcore STATIC
    src/util/bytes.c
    src/vfs/vfs.c
    src/formats/bdf.c
    src/formats/components.c
    src/util/dump.c
    src/formats/grp.c
    src/formats/bvf.c
    src/script/precompile.c
    src/script/interp.c
    src/script/bind.c
    src/media/avi.c
    src/media/indeo.c
    src/engine/engine.c
    src/engine/comp_sprite.c
    src/engine/comp_bitmap.c
    src/engine/comp_hotspot.c
    src/engine/comp_sound.c
    src/engine/comp_tvideo.c
    src/engine/mixer.c
    src/engine/storage.c
    src/engine/font.c
    src/engine/raster.c
    src/engine/comp_edit.c
    src/engine/comp_text.c
    src/engine/comp_multi.c
    src/engine/comp_region.c
    src/engine/comp_panorama.c
    src/engine/comp_synchro.c
    src/engine/comp_vr.c
    src/util/cp1250.c
)
target_include_directories(wsmcore PUBLIC src)
if(NOT MSVC)
    target_link_libraries(wsmcore PUBLIC m)
endif()

# Indeo 3 video (V1–V9.AVI) through libavcodec (LGPL), docs/PORTING_PLAN.md D3. Taken from the
# system for now; a minimal vendored build is planned for packaging (M7). Without it the movies
# play their sound over black.
option(WSM_WITH_AVCODEC "Decode Indeo 3 movies with libavcodec" ON)
if(WSM_WITH_AVCODEC)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(AVCODEC IMPORTED_TARGET libavcodec libavutil)
    endif()
    if(AVCODEC_FOUND)
        target_compile_definitions(wsmcore PRIVATE WSM_HAVE_AVCODEC)
        target_link_libraries(wsmcore PRIVATE PkgConfig::AVCODEC)
    else()
        message(WARNING "libavcodec not found: movies will play without picture")
    endif()
endif()

# Glyphs the pages lack (typed text in edit boxes) through FreeType (FTL / GPLv2), decision D6.
# Without it those glyphs are not drawn.
option(WSM_WITH_FREETYPE "Render missing glyphs with FreeType" ON)
if(WSM_WITH_FREETYPE)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(FREETYPE IMPORTED_TARGET freetype2)
    endif()
    if(FREETYPE_FOUND)
        target_compile_definitions(wsmcore PRIVATE WSM_HAVE_FREETYPE)
        target_link_libraries(wsmcore PRIVATE PkgConfig::FREETYPE)
    else()
        message(WARNING "FreeType not found: typed text will not be drawn")
    endif()
endif()

# Command-line tool: checks and canonical dumps (links only the core).
add_executable(wsm-tool src/tool/wsm_tool.c)
target_link_libraries(wsm-tool PRIVATE wsmcore)

# Player (engine front end) and the page viewer. SDL3 is taken from the system for M1; vendoring is decided at M7
# (docs/PORTING_PLAN.md, D3).
option(WSM_BUILD_PLAYER "Build the SDL3 player/viewer" ON)
if(WSM_BUILD_PLAYER)
    find_package(SDL3 REQUIRED CONFIG)
    add_executable(wsm src/player/main.c src/player/png.c)
    target_link_libraries(wsm PRIVATE wsmcore SDL3::SDL3)
    add_executable(wsm-view src/player/viewer.c)
    target_link_libraries(wsm-view PRIVATE wsmcore SDL3::SDL3)
endif()

# Unit tests (no disc needed).
enable_testing()
add_executable(interp_test tests/interp_test.c)
target_link_libraries(interp_test PRIVATE wsmcore)
add_test(NAME interp COMMAND interp_test)
add_executable(storage_test tests/storage_test.c)
target_link_libraries(storage_test PRIVATE wsmcore)
add_test(NAME storage COMMAND storage_test ${CMAKE_CURRENT_BINARY_DIR})
