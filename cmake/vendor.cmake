# SPDX-License-Identifier: GPL-3.0-or-later
# WSM_VENDOR_DEPS: the release packages' dependencies, built from fixed source versions and linked
# statically (docs/PORTING_PLAN.md D3, D6, M7). Defines SDL3::SDL3, freetype, wsm_avcodec,
# WSM_BUNDLED_FONTS and WSM_BUNDLED_LICENSES. Every version is pinned here and nowhere else.
include(FetchContent)
include(ExternalProject)

set(WSM_SDL_TAG release-3.4.22)
set(WSM_FREETYPE_TAG VER-2-14-3)
set(WSM_FFMPEG_TAG n9.0.3)
set(WSM_LIBERATION_URL https://github.com/liberationfonts/liberation-fonts/files/7261482/liberation-fonts-ttf-2.1.5.tar.gz)
set(WSM_LIBERATION_SHA256 7191c669bf38899f73a2094ed00f7b800553364f90e2637010a69c0e268f25d0)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# SDL3: static; on Linux it still loads X11/Wayland/PulseAudio/PipeWire/ALSA at run time.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
                     GIT_TAG ${WSM_SDL_TAG} GIT_SHALLOW TRUE EXCLUDE_FROM_ALL)

# FreeType: TrueType outlines only (the fonts are plain .ttf files).
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(freetype GIT_REPOSITORY https://github.com/freetype/freetype.git
                     GIT_TAG ${WSM_FREETYPE_TAG} GIT_SHALLOW TRUE EXCLUDE_FROM_ALL)

# The Liberation fonts (SIL OFL 1.1): the stand-ins for Arial and Times New Roman (D6).
FetchContent_Declare(liberation URL ${WSM_LIBERATION_URL} URL_HASH SHA256=${WSM_LIBERATION_SHA256})

FetchContent_MakeAvailable(SDL3 freetype liberation)

file(GLOB WSM_BUNDLED_FONTS ${liberation_SOURCE_DIR}/LiberationSans-*.ttf
     ${liberation_SOURCE_DIR}/LiberationSansNarrow-*.ttf ${liberation_SOURCE_DIR}/LiberationSerif-*.ttf)
if(NOT WSM_BUNDLED_FONTS)
    message(FATAL_ERROR "no Liberation fonts in ${liberation_SOURCE_DIR}")
endif()

# libavcodec: LGPL, the Indeo 3 decoder alone, no assembly, nothing detected from the host.
set(FF_PREFIX ${CMAKE_BINARY_DIR}/ffmpeg)
set(FF_ARGS --prefix=${FF_PREFIX} --cc=${CMAKE_C_COMPILER} --enable-static --disable-shared
    --disable-everything --enable-decoder=indeo3 --disable-programs --disable-doc
    --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample
    --disable-network --disable-autodetect --disable-x86asm --disable-debug --enable-pic)
if(CMAKE_CROSSCOMPILING)
    get_filename_component(FF_CC_NAME ${CMAKE_C_COMPILER} NAME)
    string(REGEX REPLACE "gcc$" "" FF_CROSS ${FF_CC_NAME})
    list(APPEND FF_ARGS --enable-cross-compile --cross-prefix=${FF_CROSS} --arch=${CMAKE_SYSTEM_PROCESSOR})
    if(WIN32)
        list(APPEND FF_ARGS --target-os=mingw32)
    endif()
endif()
cmake_host_system_information(RESULT FF_JOBS QUERY NUMBER_OF_LOGICAL_CORES)
ExternalProject_Add(ffmpeg
    GIT_REPOSITORY https://github.com/FFmpeg/FFmpeg.git
    GIT_TAG ${WSM_FFMPEG_TAG}
    GIT_SHALLOW TRUE
    PREFIX ${CMAKE_BINARY_DIR}/ffmpeg-build
    CONFIGURE_COMMAND <SOURCE_DIR>/configure ${FF_ARGS}
    BUILD_COMMAND make -j${FF_JOBS}
    INSTALL_COMMAND make install
    BUILD_BYPRODUCTS ${FF_PREFIX}/lib/libavcodec.a ${FF_PREFIX}/lib/libavutil.a
    UPDATE_DISCONNECTED TRUE)
ExternalProject_Get_Property(ffmpeg SOURCE_DIR)
set(FF_SOURCE_DIR ${SOURCE_DIR})
file(MAKE_DIRECTORY ${FF_PREFIX}/include)
add_library(wsm_avutil STATIC IMPORTED)
set_target_properties(wsm_avutil PROPERTIES IMPORTED_LOCATION ${FF_PREFIX}/lib/libavutil.a)
add_library(wsm_avcodec_lib STATIC IMPORTED)
set_target_properties(wsm_avcodec_lib PROPERTIES IMPORTED_LOCATION ${FF_PREFIX}/lib/libavcodec.a)
add_library(wsm_avcodec INTERFACE)
target_include_directories(wsm_avcodec INTERFACE ${FF_PREFIX}/include)
target_link_libraries(wsm_avcodec INTERFACE wsm_avcodec_lib wsm_avutil)
if(WIN32)
    target_link_libraries(wsm_avcodec INTERFACE bcrypt) # av_get_random_seed
else()
    find_package(Threads REQUIRED)
    target_link_libraries(wsm_avcodec INTERFACE m Threads::Threads)
endif()
add_dependencies(wsm_avcodec ffmpeg)

# The bundled components' licence texts, renamed after the component.
set(WSM_LIC ${CMAKE_BINARY_DIR}/licenses)
file(MAKE_DIRECTORY ${WSM_LIC})
configure_file(${sdl3_SOURCE_DIR}/LICENSE.txt ${WSM_LIC}/SDL3.txt COPYONLY)
configure_file(${freetype_SOURCE_DIR}/LICENSE.TXT ${WSM_LIC}/FreeType.txt COPYONLY)
configure_file(${freetype_SOURCE_DIR}/docs/FTL.TXT ${WSM_LIC}/FreeType-FTL.txt COPYONLY)
configure_file(${liberation_SOURCE_DIR}/LICENSE ${WSM_LIC}/Liberation-fonts.txt COPYONLY)
set(WSM_BUNDLED_LICENSES ${WSM_LIC}/SDL3.txt ${WSM_LIC}/FreeType.txt ${WSM_LIC}/FreeType-FTL.txt
    ${WSM_LIC}/Liberation-fonts.txt)
# FFmpeg's source is fetched at build time: its licence text is installed from there.
set(WSM_FFMPEG_LICENSE ${FF_SOURCE_DIR}/COPYING.LGPLv2.1)
