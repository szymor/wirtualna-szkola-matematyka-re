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
)
target_include_directories(wsmcore PUBLIC src)

# Command-line tool: checks and canonical dumps (links only the core).
add_executable(wsm-tool src/tool/wsm_tool.c)
target_link_libraries(wsm-tool PRIVATE wsmcore)

# Player (for now: the viewer). SDL3 is taken from the system for M1; vendoring is decided at M7
# (docs/PORTING_PLAN.md, D3).
option(WSM_BUILD_PLAYER "Build the SDL3 player/viewer" ON)
if(WSM_BUILD_PLAYER)
    find_package(SDL3 REQUIRED CONFIG)
    add_executable(wsm src/player/main.c)
    target_link_libraries(wsm PRIVATE wsmcore SDL3::SDL3)
endif()

# Unit tests (no disc needed).
enable_testing()
add_executable(interp_test tests/interp_test.c)
target_link_libraries(interp_test PRIVATE wsmcore)
add_test(NAME interp COMMAND interp_test)
