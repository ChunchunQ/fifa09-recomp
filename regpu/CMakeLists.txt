# rexgpu-regpu.dll for FIFA 09: ReGPU on Direct3D 12 (third_party\ReGPU) as a ReXGlue GPU
# plugin, loaded with --gpu_plugin=regpu --gpu_backend=d3d12 (Glue2GPU's approach, MIT).
# Built by tools\windows\build_regpu.ps1 against this project's .\sdk (same compiler: clang).
cmake_minimum_required(VERSION 3.25)
project(rexgpu_regpu CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The ReXGlue SDK source the game's .\sdk was built from (headers, SIMDe): third_party\rexglue-sdk, else the installed .\sdk.
set(FIFA_REXGLUE_SRC "" CACHE PATH "ReXGlue SDK source the game's .\\sdk was built from (empty: search)")
set(_fifa_rexglue "${FIFA_REXGLUE_SRC}")
if(NOT EXISTS "${_fifa_rexglue}/include/rex/ppc/context.h")
    foreach(_c "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/rexglue-sdk" "${CMAKE_CURRENT_SOURCE_DIR}/../sdk")
        if(EXISTS "${_c}/include/rex/ppc/context.h")
            set(_fifa_rexglue "${_c}")
            break()
        endif()
    endforeach()
endif()
message(STATUS "ReXGlue headers for ReGPU: ${_fifa_rexglue}")
set(FIFA_REGPU "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/ReGPU" CACHE PATH "ReGPU checkout (rexglue-driver branch)")
set(REGPU_FFX "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/FidelityFX/Kits/FidelityFX" CACHE PATH
    "FidelityFX SDK Kits/FidelityFX (FSR1 headers)")

find_package(rexglue CONFIG REQUIRED)

# ReGPU without its Vd* exports, against ReXGlue's PPCContext (regpu::driver).
set(REGPU_GUEST_ABI rexglue CACHE STRING "" FORCE)
set(REGPU_REXGLUE_DIR "${_fifa_rexglue}" CACHE PATH "" FORCE)
# [mk9] DLSS / DLAA (NVIDIA DLSS SDK, third_party/dlss) and FSR 3/4 (AMD FSR SDK 2.4's signed DLLs) in
# regpu-upscalers.dll beside the renderer (F1 > SETTINGS > Upscaling, cvar mk9_upscaler).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss/include/nvsdk_ngx.h" AND
   EXISTS "${REGPU_FFX}/signedbin/amd_fidelityfx_loader_dx12.lib")
    set(REGPU_UPSCALER_MODULE ON CACHE BOOL "" FORCE)
    set(REGPU_FSR3 ON CACHE BOOL "" FORCE)
    set(REGPU_DLSS ON CACHE BOOL "" FORCE)
    set(REGPU_DLSS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss" CACHE PATH "" FORCE)
    # [mk9] DLSS frame generation: NVIDIA Streamline SDK 2.14.16 (include\ from the release zip; bin\x64 DLLs shipped)
    set(REGPU_STREAMLINE "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/streamline" CACHE PATH "" FORCE)
endif()
# crash stacks (rexgpu-regpu.dll+offset -> function); sync / lwsync and std::atomic inline
add_compile_options(-mcx16 -g -gcodeview)
add_link_options("LINKER:/DEBUG")
add_subdirectory("${FIFA_REGPU}" regpu)
if(TARGET regpu-upscalers)
    set_target_properties(regpu-upscalers PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()
# [mk9] regpu-nr.dll: DLSS 5 neural rendering (src/nr_dlss5_plugin.cpp). Shipped; the runtime it drives,
# nvngx_dlssnr.dll, is not in this repository.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss/include/nvsdk_ngx.h")
    add_library(regpu-nr SHARED src/nr_dlss5_plugin.cpp)
    target_include_directories(regpu-nr PRIVATE "${FIFA_REGPU}/include" "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss/include")
    target_compile_definitions(regpu-nr PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(regpu-nr PRIVATE d3d12 "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dlss/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
    set_target_properties(regpu-nr PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()
# [mk9] DXC (third_party/dxc): ReGPU compiles the translated shaders with dxcompiler.dll (src/gpu/d3dcompiler.cpp).
target_include_directories(regpu PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dxc/inc")

# The shipped pipeline list (Host::pipelineSeed): pipeline states only (shader hashes and render
# state, no game data), merged from players' <cache_root>\regpu\pipelines.manifest files
# (tools\regpu_seed.py). With it, the pipelines of an arena are built as soon as the game loads its
# shaders instead of one by one while it is drawn. Empty file / missing: no seed.
set(FIFA_PIPELINE_SEED "${CMAKE_CURRENT_SOURCE_DIR}/seed/pipelines.manifest" CACHE FILEPATH "Pipeline seed manifest")
set(_seed_cpp "${CMAKE_CURRENT_BINARY_DIR}/fifa_pipeline_seed.cpp")
set(_seed_hex "")
if(EXISTS "${FIFA_PIPELINE_SEED}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FIFA_PIPELINE_SEED}")
    file(READ "${FIFA_PIPELINE_SEED}" _seed_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _seed_hex "${_seed_hex}")
endif()
file(WRITE "${_seed_cpp}.tmp" "extern const char kFifaPipelineSeed[] = {${_seed_hex}0};\n")
file(COPY_FILE "${_seed_cpp}.tmp" "${_seed_cpp}" ONLY_IF_DIFFERENT)

add_library(rexgpu-regpu SHARED
    src/plugin_main.cpp src/overlay.cpp
    src/regpu_graphics_system.cpp src/fifa09_button_icons.cpp src/fifa09_static_shaders.cpp src/fifa09_iso.cpp src/fifa09_boot_screen.cpp src/fifa09_shader_fixes.cpp
    src/stack_dump.cpp
    "${_seed_cpp}")
target_link_libraries(rexgpu-regpu PRIVATE regpu rex::runtime dbghelp shell32 gdi32 d3d12 d3dcompiler
    mfplat mfreadwrite mfuuid ole32 xaudio2) # [mk9bootart] first-start screen: picture + music from the game's movie
target_include_directories(rexgpu-regpu PRIVATE "${FIFA_REGPU}/src")

# [dxcworker] regpu-dxc.exe: the DXC worker the game compiles its shaders in (third_party/ReGPU/src/gpu/dxc_worker.cpp);
# beside mk9.exe with dxcompiler.dll + dxil.dll. A DXC crash then ends the worker, not the game.
add_executable(regpu-dxc "${FIFA_REGPU}/src/gpu/dxc_worker.cpp")
target_include_directories(regpu-dxc PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/dxc/inc")
target_compile_definitions(regpu-dxc PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
set_target_properties(regpu-dxc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# [pgo] Profile-guided build of ReGPU and this plugin (Glue2GPU's GLUE2GPU_PGO, 2 Nov: FH1 99 -> 105 fps):
#   PORT_PGO=generate  counting DLL; it resets its counters PORT_PGO_START s after start (default 70) and writes
#                      the profile PORT_PGO_SECONDS later (default 60) to LLVM_PROFILE_FILE (default.profraw);
#   PORT_PGO=<file.profdata>  the optimised DLL (llvm-profdata merge -o file.profdata *.profraw);
#   empty: an ordinary build. Record the profile again after large changes to ReGPU's draw path.
set(PORT_PGO "" CACHE STRING "Profile-guided build: generate, or a merged .profdata path")
if(PORT_PGO STREQUAL "generate")
    foreach(_t regpu rexgpu-regpu)
        target_compile_options(${_t} PRIVATE -fprofile-instr-generate)
    endforeach()
    target_link_options(rexgpu-regpu PRIVATE -fprofile-instr-generate)
    target_compile_definitions(rexgpu-regpu PRIVATE PORT_PGO_GENERATE)
elseif(PORT_PGO)
    foreach(_t regpu rexgpu-regpu)
        target_compile_options(${_t} PRIVATE "-fprofile-instr-use=${PORT_PGO}" -Wno-profile-instr-unprofiled
            -Wno-profile-instr-out-of-date)
    endforeach()
endif()
