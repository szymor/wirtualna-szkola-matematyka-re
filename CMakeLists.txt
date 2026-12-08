# Wirtualna Szkoła – Matematyka: reimplementation of the YDP "GraphBoard" player.
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(wsm VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Release packages (docs/PORTING_PLAN.md M7): WSM_VENDOR_DEPS builds SDL3, FreeType and a minimal
# LGPL libavcodec (the Indeo 3 decoder only) from fixed source versions and links them statically,
# and bundles the Liberation fonts, so the packages run with nothing installed. Off by default:
# local builds use the system's libraries. Needs network access at configure/build time.
option(WSM_VENDOR_DEPS "Build SDL3, FreeType and libavcodec from source, link statically, bundle fonts" OFF)
if(WSM_VENDOR_DEPS)
    include(cmake/vendor.cmake)
endif()

# Warnings for our own code only (set after the vendored projects are added).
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
    if(NOT WSM_VENDOR_DEPS)
        find_package(PkgConfig)
        if(PkgConfig_FOUND)
            pkg_check_modules(AVCODEC IMPORTED_TARGET libavcodec libavutil)
        endif()
    endif()
    if(WSM_VENDOR_DEPS)
        target_compile_definitions(wsmcore PRIVATE WSM_HAVE_AVCODEC)
        target_link_libraries(wsmcore PRIVATE wsm_avcodec)
    elseif(AVCODEC_FOUND)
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
    if(NOT WSM_VENDOR_DEPS)
        find_package(PkgConfig)
        if(PkgConfig_FOUND)
            pkg_check_modules(FREETYPE IMPORTED_TARGET freetype2)
        endif()
    endif()
    if(WSM_VENDOR_DEPS)
        target_compile_definitions(wsmcore PRIVATE WSM_HAVE_FREETYPE)
        target_link_libraries(wsmcore PRIVATE freetype)
    elseif(FREETYPE_FOUND)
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
    if(NOT WSM_VENDOR_DEPS)
        find_package(SDL3 REQUIRED CONFIG)
    endif()
    set(WSM_SOURCES src/player/main.c src/player/png.c)
    if(WIN32)
        # The manifest sets the process code page to UTF-8, so fopen and FreeType take the UTF-8
        # paths SDL hands over (a user name with Polish letters in the user data path).
        list(APPEND WSM_SOURCES packaging/windows/wsm.rc)
    endif()
    add_executable(wsm ${WSM_SOURCES})
    target_link_libraries(wsm PRIVATE wsmcore SDL3::SDL3)
    add_executable(wsm-view src/player/viewer.c)
    target_link_libraries(wsm-view PRIVATE wsmcore SDL3::SDL3)
    if(WIN32 AND WSM_VENDOR_DEPS)
        set_target_properties(wsm PROPERTIES WIN32_EXECUTABLE ON) # no console window
        target_link_options(wsm PRIVATE -static)                  # no MinGW runtime DLLs to ship
    endif()
endif()

# Unit tests (no disc needed).
enable_testing()
add_executable(interp_test tests/interp_test.c)
target_link_libraries(interp_test PRIVATE wsmcore)
add_test(NAME interp COMMAND interp_test)
add_executable(storage_test tests/storage_test.c)
target_link_libraries(storage_test PRIVATE wsmcore)
add_test(NAME storage COMMAND storage_test ${CMAKE_CURRENT_BINARY_DIR})
if(WIN32 AND WSM_VENDOR_DEPS)
    # CI runs these on a Windows runner (no MinGW runtime DLLs there)
    target_link_options(interp_test PRIVATE -static)
    target_link_options(storage_test PRIVATE -static)
endif()

# Packages: cpack in the build directory makes wsm-<version>-linux-x86_64.tar.gz or
# wsm-<version>-windows-x86_64.zip. Only the player, its fonts and the documents; never game data.
if(WSM_BUILD_PLAYER)
    install(TARGETS wsm RUNTIME DESTINATION .)
    install(FILES COPYING packaging/README.txt DESTINATION .)
    install(DIRECTORY packaging/licenses/ DESTINATION licenses)
    if(NOT WIN32) # the icon and a menu entry (packaging/linux/install-desktop-entry.sh)
        install(FILES packaging/icon/wsm.png packaging/linux/wsm.desktop.in DESTINATION .)
        install(PROGRAMS packaging/linux/install-desktop-entry.sh DESTINATION .)
    endif()
    if(WSM_VENDOR_DEPS)
        install(FILES ${WSM_BUNDLED_FONTS} DESTINATION fonts)
        install(FILES ${WSM_BUNDLED_LICENSES} DESTINATION licenses)
        install(FILES ${WSM_FFMPEG_LICENSE} DESTINATION licenses RENAME FFmpeg-LGPL-2.1.txt)
    endif()
endif()
set(CPACK_PACKAGE_NAME wsm)
set(CPACK_PACKAGE_VENDOR "wsm port")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Player for the 1998 CD-ROM 'Wirtualna Szkoła – Matematyka', C/SDL3 port")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/COPYING")
set(CPACK_STRIP_FILES ON)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
if(WIN32)
    set(CPACK_GENERATOR ZIP)
    set(CPACK_SYSTEM_NAME windows-x86_64)
else()
    set(CPACK_GENERATOR TGZ)
    set(CPACK_SYSTEM_NAME linux-x86_64)
endif()
include(CPack)
