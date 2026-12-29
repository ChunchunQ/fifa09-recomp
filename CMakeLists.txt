# fifa09 - FIFA 09 (Xbox 360, Europe) on ReXGlue. SDK boilerplate lives in generated/rexglue.cmake.
# Public (offline) build. The ReGPU plugin
# (rexgpu-regpu.dll, Direct3D 12) is built from .\regpu by tools\windows\build_regpu.ps1.

cmake_minimum_required(VERSION 3.25)
project(fifa09 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(generated/rexglue.cmake)

# vpkd3d128 FLOAT16 sign fix (14 Dec 2026, UCL0607 player poses): the build re-runs codegen, so the generated
# code is fixed after every codegen run, before it compiles. Writes only files that still need it. tools/windows/fix_vpkd3d.ps1.
if(WIN32)
    add_custom_command(TARGET fifa09_codegen POST_BUILD
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/windows/fix_vpkd3d.ps1"
        VERBATIM)
endif()

set(FIFA09_SOURCES
    src/main.cpp
    src/fifa09_graphics_defaults.cpp
    src/fifa09_fps.cpp
    src/fifa09_sndqueue.cpp
    src/fifa09_handles.cpp
    src/fifa09_memory.cpp
    src/fifa09_names.cpp
    src/fifa09_usbcam.cpp
    src/fifa09_waits.cpp
    src/fifa09_wide.cpp
    # XMA decoder with Xenia Canary's state machine (menu sounds were distorted): fifa07-recomp, BSD (Xenia / ReXGlue)
    src/xma_fix/factory.cpp
    src/xma_fix/xma_context.cpp
    src/xma_fix/xma_decoder.cpp
    src/offline/offline_setup.cpp
)

if(WIN32)
    # The exe's icon (Explorer, the pre-game window, the game window, Steam): steam/icon.ico when it exists
    # (your own; not in the repository)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/steam/icon.ico")
        enable_language(RC)
        set(FIFA09_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/fifa09_icon.rc")
        file(WRITE "${FIFA09_ICON_RC}.tmp" "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/steam/icon.ico\"\n")
        file(COPY_FILE "${FIFA09_ICON_RC}.tmp" "${FIFA09_ICON_RC}" ONLY_IF_DIFFERENT)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/steam/icon.ico")
        list(APPEND FIFA09_SOURCES "${FIFA09_ICON_RC}")
    endif()
    add_executable(fifa09 WIN32 ${FIFA09_SOURCES})
else()
    add_executable(fifa09 ${FIFA09_SOURCES})
endif()

rexglue_setup_target(fifa09 GPU_PLUGINS xenos)
target_link_libraries(fifa09 PRIVATE rex::libavcodec rex::libavutil)
get_filename_component(REXGLUE_SDK_SRC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rexglue-sdk" ABSOLUTE)
target_include_directories(fifa09 SYSTEM PRIVATE "${REXGLUE_SDK_SRC}/thirdparty/FFmpeg")

if(WIN32)
    target_link_libraries(fifa09 PRIVATE ole32 uuid)
endif()
