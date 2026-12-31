# Builds happyscreen as libhappyscreen.so for the Android app. The sources
# are the same ones the Makefile builds; only main.cpp is swapped for the JNI
# entry point in happy_android.cpp, which renders into the app's Surface.
cmake_minimum_required(VERSION 3.22.1)
project(happyscreen C CXX ASM)

if(NOT DEFINED HAPPY_ROOT)
    get_filename_component(HAPPY_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../.. ABSOLUTE)
endif()
if(NOT DEFINED GUPPYSCREEN_VERSION)
    set(GUPPYSCREEN_VERSION unknown)
endif()
if(NOT DEFINED GUPPYSCREEN_BRANCH)
    set(GUPPYSCREEN_BRANCH unknown)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

if(NOT CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "Debug")
    # LVGL software rendering is unusably slow unoptimised
    add_compile_options(-O2)
endif()

# --- libhv (websocket + http client) ---------------------------------------
# Same feature set as libhv/config.mk in the Makefile build.
set(BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC ON CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_UNITTEST OFF CACHE BOOL "" FORCE)
set(WITH_EVPP ON CACHE BOOL "" FORCE)
set(WITH_HTTP ON CACHE BOOL "" FORCE)
set(WITH_HTTP_SERVER ON CACHE BOOL "" FORCE)
set(WITH_HTTP_CLIENT ON CACHE BOOL "" FORCE)
# libhv's CMakeLists writes hconfig.h and include/hv back into its source
# tree. Build a private copy so the NDK's answers never reach the checkout the
# Makefile builds use, and each ABI gets its own.
set(LIBHV_COPY ${CMAKE_CURRENT_BINARY_DIR}/libhv-src)
file(COPY ${HAPPY_ROOT}/libhv/ DESTINATION ${LIBHV_COPY}
     PATTERN .git EXCLUDE PATTERN include EXCLUDE PATTERN lib EXCLUDE)
add_subdirectory(${LIBHV_COPY} ${CMAKE_CURRENT_BINARY_DIR}/libhv)

# --- LVGL --------------------------------------------------------------------
# Everything under lvgl/src, with lv_conf.h at the repo root, as in the
# Makefile. fast_draw.c is written for GCC: here LVGL draws every pixel itself.
file(GLOB_RECURSE LVGL_SRC ${HAPPY_ROOT}/lvgl/src/*.c)
list(REMOVE_ITEM LVGL_SRC ${HAPPY_ROOT}/lvgl/src/draw/nanovg/lv_draw_nanovg.c)  # gpu_screen.c has it
add_library(lvgl STATIC ${LVGL_SRC})
target_include_directories(lvgl PUBLIC ${HAPPY_ROOT} ${HAPPY_ROOT}/lvgl)
target_compile_definitions(lvgl PUBLIC FAST_DRAW_OFF)

# --- FreeType -----------------------------------------------------------------
# Draws the text at whatever size the screen needs (happy_fonts.cpp). Only
# what that takes: TrueType and WOFF (zlib), no HarfBuzz, PNG, bzip2 or Brotli.
# Use the vendored upstream archive so clean builds need no FreeType download.
include(FetchContent)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
FetchContent_Declare(freetype
    URL "${CMAKE_CURRENT_SOURCE_DIR}/third_party/freetype-2.13.3.tar.xz"
    URL_HASH SHA256=0550350666d427c74daeb85d5ac7bb353acba5f76956395995311a9c6f063289)
FetchContent_MakeAvailable(freetype)

# Montserrat Medium, the face of LVGL's built-in fonts, and the FontAwesome
# file their LV_SYMBOL_* glyphs come from
set(HAPPY_FONT_TEXT ${HAPPY_ROOT}/lvgl/scripts/generators/built_in_font/Montserrat-Medium.ttf)
set(HAPPY_FONT_SYMBOLS ${HAPPY_ROOT}/lvgl/scripts/generators/built_in_font/FontAwesome5-Solid+Brands+Regular.woff)
set(FONTS_S ${CMAKE_CURRENT_BINARY_DIR}/happy_fonts_data.S)
configure_file(happy_fonts_data.S.in ${FONTS_S} @ONLY)
set_source_files_properties(${FONTS_S} PROPERTIES
    OBJECT_DEPENDS "${HAPPY_FONT_TEXT};${HAPPY_FONT_SYMBOLS}")

# --- happyscreen ------------------------------------------------------------
# Icons: instead of the fixed-size bitmaps in assets/material*, the SVGs in
# assets/material_svg, which happy_icons.c draws at the screen's size.
set(ICON_SVG_DIR ${HAPPY_ROOT}/assets/material_svg)
file(GLOB ICON_SVGS CONFIGURE_DEPENDS ${ICON_SVG_DIR}/*.svg)
set(ICONS_C ${CMAKE_CURRENT_BINARY_DIR}/happy_icons_data.c)
add_custom_command(
    OUTPUT ${ICONS_C}
    COMMAND ${CMAKE_COMMAND} -DSVG_DIR=${ICON_SVG_DIR}
            -DOUT=${ICONS_C}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/embed_assets.cmake
    DEPENDS ${ICON_SVGS} ${CMAKE_CURRENT_SOURCE_DIR}/embed_assets.cmake
    COMMENT "Embedding icons")

file(GLOB HAPPY_SRC CONFIGURE_DEPENDS
    ${HAPPY_ROOT}/src/*.cpp
    ${HAPPY_ROOT}/assets/*.c)
list(REMOVE_ITEM HAPPY_SRC
    ${HAPPY_ROOT}/src/main.cpp
    # Android manages the device's wifi: no wpa_supplicant or NetworkManager
    ${HAPPY_ROOT}/src/wifi_panel.cpp
    ${HAPPY_ROOT}/src/wpa_event.cpp
    ${HAPPY_ROOT}/src/network_manager.cpp
    # updates come as an APK; happy_android.cpp restarts the app
    ${HAPPY_ROOT}/src/self_update.cpp
    # the APK has languages/ as assets
    ${HAPPY_ROOT}/src/languages.cpp
    # COSMOS only, as in the Makefile
    ${HAPPY_ROOT}/src/update_manager_client.cpp)

# the console log's mono face in the sizes a phone needs (android/tools/console-fonts.py)
file(GLOB CONSOLE_FONTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/fonts/*.c)
# happyscreen.cfg as a string, as in the Makefile
file(READ ${HAPPY_ROOT}/happyscreen.cfg DEFAULT_CONFIG)
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/default_config.inc CONTENT "R\"CFG(${DEFAULT_CONFIG})CFG\"\n")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HAPPY_ROOT}/happyscreen.cfg)

add_library(happyscreen SHARED ${HAPPY_SRC} smooth_gradient.c gpu_screen.c happy_android.cpp happy_icons.c ${ICONS_C}
    ${CONSOLE_FONTS} happy_fonts.cpp ${FONTS_S})

target_include_directories(happyscreen PRIVATE
    # experimental/filesystem shim for the NDK's libc++
    ${CMAKE_CURRENT_SOURCE_DIR}/compat
    ${HAPPY_ROOT}
    ${HAPPY_ROOT}/src
    ${CMAKE_CURRENT_BINARY_DIR}/gen
    ${HAPPY_ROOT}/fmt/include
    ${LIBHV_COPY}/include)

target_compile_definitions(happyscreen PRIVATE
    _GNU_SOURCE
    MMU_BACKEND_AFC
    MMU_BACKEND_HH
    GUPPYSCREEN_VERSION="${GUPPYSCREEN_VERSION}"
    GUPPYSCREEN_BRANCH="${GUPPYSCREEN_BRANCH}"
    FACTORY_RESET_BUTTON_TEXT="Factory\\nReset"
    FACTORY_RESET_BUTTON_TITLE="Factory Reset"
    FACTORY_RESET_BUTTON_PROMPT="Are you sure you want to factory reset?"
    FACTORY_RESET_BUTTON_FAILURE="Failed to initiate factory reset!"
    FACTORY_RESET_BUTTON_SUCCESS="Your printer will restart shortly!")

target_compile_options(happyscreen PRIVATE
    # translates what the screens write, as in the Makefile
    $<$<COMPILE_LANGUAGE:CXX>:-include${HAPPY_ROOT}/src/i18n_hooks.h>
    -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated-declarations>)

target_link_libraries(happyscreen
    lvgl
    hv_static
    freetype
    android
    EGL
    GLESv3
    log
    m)
