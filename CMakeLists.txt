cmake_minimum_required(VERSION 3.20)
project(ps2-native-recomp CXX)

# Only clang builds the project (Clang, AppleClang, llvm-mingw; emcc is clang too): the vector units use clang builtins such as
# __builtin_elementwise_min and __builtin_reduce_or (ps2/vu_ops.hpp) that GCC and MSVC lack. Stop here with a clear message
# instead of hundreds of compile errors later. scripts/cxx.sh finds a clang++.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "ps2-native-recomp needs clang++ (Clang, AppleClang, llvm-mingw or Emscripten's emcc), but the C++ compiler "
        "is ${CMAKE_CXX_COMPILER_ID} (${CMAKE_CXX_COMPILER}). The code uses clang builtins that other compilers lack. "
        "Install clang and configure again with -DCMAKE_CXX_COMPILER=clang++ in a new build folder (scripts/cxx.sh picks one).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build stamp (branch + short commit SHA) linked into every NFG program; host/build_stamp.hpp reads it.
# cmake/nocturne_build_stamp.cmake writes it on every build, so the stamp follows the commit actually built instead of the
# one the build folder was configured at. Pass -DNOCTURNE_BUILD_BRANCH=... -DNOCTURNE_BUILD_COMMIT=... for builds from a
# ZIP without .git. The file goes into every executable at the end of this file.
set(NOCTURNE_BUILD_BRANCH "" CACHE STRING "Build branch/channel embedded into binaries (empty: read from git at build time)")
set(NOCTURNE_BUILD_COMMIT "" CACHE STRING "Build short commit SHA embedded into binaries (empty: read from git at build time)")
find_package(Git QUIET)
set(NOCTURNE_STAMP_CPP "${CMAKE_BINARY_DIR}/nocturne_stamp/nocturne_build_stamp.cpp")
add_custom_target(nocturne_build_stamp ALL
    COMMAND "${CMAKE_COMMAND}"
            "-DOUT=${NOCTURNE_STAMP_CPP}" "-DSRC_DIR=${CMAKE_SOURCE_DIR}" "-DGIT=${GIT_EXECUTABLE}"
            "-DBRANCH_OVERRIDE=${NOCTURNE_BUILD_BRANCH}" "-DCOMMIT_OVERRIDE=${NOCTURNE_BUILD_COMMIT}"
            -P "${CMAKE_SOURCE_DIR}/cmake/nocturne_build_stamp.cmake"
    BYPRODUCTS "${NOCTURNE_STAMP_CPP}"
    COMMENT "Build stamp"
    VERBATIM)

if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/tests")
    set(NOCTURNE_HAS_TESTS ON)
else()
    set(NOCTURNE_HAS_TESTS OFF)
endif()

set(PS2_GENERATED "" CACHE PATH "Folder with the C++ generated for a game")
set(PS2_RUNTIME_LIB "" CACHE FILEPATH "libps2runtime.a built earlier from this source tree (scripts/runtime.sh); a game links it instead of compiling the runtime again")

# ps2run.exe with no DLL next to it (SDL2 and winpthread linked in): the single-file pack (scripts/extract_disc.py bundle). The normal Windows build
# keeps SDL2.dll beside the program.
option(PS2_WIN_STATIC "Link ps2run.exe fully static, for the single-file pack" OFF)
option(PS2_THIN_LTO "Enable ThinLTO (-flto=thin) on Release builds for cross-TU inlining" ON)
set(PS2_PGO_GENERATE "" CACHE PATH "Directory for Clang PGO instrumented profile output (-fprofile-generate=...)")
set(PS2_PGO_USE "" CACHE FILEPATH "Merged .profdata file for Clang PGO optimization (-fprofile-use=...)")

if(NOT EMSCRIPTEN)
    # 100% IEEE-754 bit-exact math flags: unlocks hardware sqrtss/roundss without errno branches
    add_compile_options($<$<CONFIG:Release>:-fno-math-errno> $<$<CONFIG:Release>:-fno-trapping-math>)
    if(PS2_PGO_GENERATE)
        add_compile_options($<$<CONFIG:Release>:-fprofile-generate=${PS2_PGO_GENERATE}>)
        add_link_options($<$<CONFIG:Release>:-fprofile-generate=${PS2_PGO_GENERATE}>)
    elseif(PS2_PGO_USE)
        add_compile_options(
            $<$<CONFIG:Release>:-fprofile-use=${PS2_PGO_USE}>
            $<$<CONFIG:Release>:-Wno-profile-instr-unprofiled>
            $<$<CONFIG:Release>:-Wno-profile-instr-out-of-date>)
        add_link_options($<$<CONFIG:Release>:-fprofile-use=${PS2_PGO_USE}>)
    endif()
endif()

# Embedded sandboxed Lua 5.4.7 static library (Layer 3 Mod Engine; compiled as C++20)
if(NOT EMSCRIPTEN AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/lua/nocturne_lua.cpp")
    add_library(nocturne_lua54 STATIC third_party/lua/nocturne_lua.cpp)
    target_include_directories(nocturne_lua54 PUBLIC "${CMAKE_SOURCE_DIR}/third_party/lua")
    target_compile_definitions(nocturne_lua54 PUBLIC NOCTURNE_MOD_ENGINE_WITH_LUA54=1)
    target_compile_options(nocturne_lua54 PRIVATE -w)
endif()

# rcheevos (RetroAchievements client library, MIT, third_party/rcheevos/NFG_VENDOR.md). It is C, the only C in the tree,
# so C is switched on here. With llvm-mingw only clang++ is named on the command line: its clang sits beside it.
if(NOT EMSCRIPTEN AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/rcheevos/src/rc_client.c")
    if(NOT CMAKE_C_COMPILER AND CMAKE_CXX_COMPILER MATCHES "clang\\+\\+(\\.exe)?$")
        string(REGEX REPLACE "clang\\+\\+(\\.exe)?$" "clang\\1" NOCTURNE_SIBLING_CC "${CMAKE_CXX_COMPILER}")
        if(EXISTS "${NOCTURNE_SIBLING_CC}")
            set(CMAKE_C_COMPILER "${NOCTURNE_SIBLING_CC}")
        endif()
    endif()
    enable_language(C)
    set(RC_DIR "${CMAKE_SOURCE_DIR}/third_party/rcheevos/src")
    add_library(nocturne_rcheevos STATIC
        ${RC_DIR}/rc_client.c ${RC_DIR}/rc_compat.c ${RC_DIR}/rc_util.c ${RC_DIR}/rc_version.c
        ${RC_DIR}/rapi/rc_api_common.c ${RC_DIR}/rapi/rc_api_info.c ${RC_DIR}/rapi/rc_api_runtime.c ${RC_DIR}/rapi/rc_api_user.c
        ${RC_DIR}/rcheevos/alloc.c ${RC_DIR}/rcheevos/condition.c ${RC_DIR}/rcheevos/condset.c ${RC_DIR}/rcheevos/consoleinfo.c
        ${RC_DIR}/rcheevos/format.c ${RC_DIR}/rcheevos/lboard.c ${RC_DIR}/rcheevos/memref.c ${RC_DIR}/rcheevos/operand.c
        ${RC_DIR}/rcheevos/rc_validate.c ${RC_DIR}/rcheevos/richpresence.c ${RC_DIR}/rcheevos/runtime.c
        ${RC_DIR}/rcheevos/runtime_progress.c ${RC_DIR}/rcheevos/trigger.c ${RC_DIR}/rcheevos/value.c
        ${RC_DIR}/rhash/aes.c ${RC_DIR}/rhash/cdreader.c ${RC_DIR}/rhash/hash.c ${RC_DIR}/rhash/hash_disc.c
        ${RC_DIR}/rhash/hash_encrypted.c ${RC_DIR}/rhash/hash_rom.c ${RC_DIR}/rhash/hash_zip.c ${RC_DIR}/rhash/md5.c)
    set_target_properties(nocturne_rcheevos PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    target_include_directories(nocturne_rcheevos PUBLIC "${CMAKE_SOURCE_DIR}/third_party/rcheevos/include")
    target_compile_options(nocturne_rcheevos PRIVATE -w)
    if(MINGW)
        # MinGW's time.h pulls in winpthread's clock_gettime, which would tie every program to libwinpthread-1.dll.
        # IN_WINPTHREAD stops that include (and nothing else here: rcheevos uses Win32 locks on _WIN32), so rc_client
        # takes its own _WIN32 clock path (QueryPerformanceCounter), the one MSVC builds use.
        target_compile_definitions(nocturne_rcheevos PRIVATE IN_WINPTHREAD)
    endif()
endif()

# RetroAchievements in the engines (casual only, see .agents/rules/retroachievements-compliance.md): the shared sources
# and libraries, added to every program that builds host/window.cpp or host/psx_main.cpp.
set(NOCTURNE_RA_SRC host/achievements.cpp host/achievements_cache.cpp host/ra_engine.cpp host/retro_achievements.cpp
    host/ra_http_win.cpp host/ra_credentials.cpp)
function(nocturne_link_ra target)
    target_link_libraries(${target} PRIVATE nocturne_rcheevos)
    if(WIN32)
        target_link_libraries(${target} PRIVATE winhttp crypt32)
    endif()
endfunction()

# Apply ThinLTO ONLY to core runtime & engine executables (NEVER to 300+ generated PS2 game.dll units,
# where ThinLTO causes massive RAM spikes / lld OOM crashes at the 99.5% final link step on fresh installs).
function(nocturne_enable_thin_lto target)
    if(PS2_THIN_LTO AND NOT EMSCRIPTEN AND TARGET ${target})
        get_target_property(_is_imported ${target} IMPORTED)
        if(NOT _is_imported)
            target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-flto=thin>)
            target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-flto=thin>)
        endif()
    endif()
endfunction()

if(WIN32)
    add_link_options(-static-libgcc -static-libstdc++)
    if(PS2_WIN_STATIC)
        add_link_options(-static)
    endif()
endif()

if(EMSCRIPTEN)
    add_compile_options(-msimd128 -mtail-call -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0 -pthread)
    add_link_options(-msimd128 -mtail-call -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0 -pthread)
endif()

if(NOT EMSCRIPTEN)
    add_executable(eerecomp
        recomp/main.cpp
        recomp/r5900.cpp
        recomp/elf.cpp
        recomp/analysis.cpp
        recomp/codegen.cpp
        recomp/eerecomp_gen.cpp
        recomp/snr2.cpp)
    target_include_directories(eerecomp PRIVATE runtime/include)
    target_compile_options(eerecomp PRIVATE -Wall -Wextra)

    add_executable(vujit_dump recomp/vujit_dump.cpp runtime/src/vu_jit.cpp)
    target_include_directories(vujit_dump PRIVATE runtime/include runtime/src)
    add_executable(vurecomp recomp/vurecomp.cpp recomp/vurecomp_gen.cpp)
    target_include_directories(vurecomp PRIVATE runtime/include)
    target_compile_options(vurecomp PRIVATE -Wall -Wextra)

    # chdunpack: unpacks a .chd disc image on all cores (recomp/chdunpack/). scripts/port.sh uses it when it is built and
    # falls back to scripts/chd.py when it is not. Plain C++20, no libraries; on Windows linked static so it needs no DLL of the compiler.
    find_package(Threads REQUIRED)
    add_executable(chdunpack recomp/chdunpack/chdunpack.cpp recomp/chdunpack/codecs.cpp recomp/chdunpack/flac.cpp recomp/chdunpack/zstd.cpp)
    target_compile_options(chdunpack PRIVATE -Wall -Wextra)
    target_link_libraries(chdunpack PRIVATE Threads::Threads)
    if(WIN32)
        target_link_options(chdunpack PRIVATE -static)
    endif()

    # nfg_psxrecomp: NFG-PSXRecomp PS1 (MIPS R3000A + GTE) static C++20 recompiler for Koudelka (SLUS-01051..01102).
    add_executable(nfg_psxrecomp
        recomp/nfg_psxrecomp/main.cpp
        recomp/nfg_psxrecomp/psx_exe.cpp
        recomp/nfg_psxrecomp/analysis.cpp
        recomp/nfg_psxrecomp/codegen.cpp)
    target_include_directories(nfg_psxrecomp PRIVATE nfg_psxruntime/include recomp/nfg_psxrecomp)
    target_compile_options(nfg_psxrecomp PRIVATE -Wall -Wextra)

    # nfg_psxruntime: NFG-PSXRuntime PlayStation 1 core runtime (2 MB RAM, Scratchpad, GTE, BIOS HLE, DMA 0-6, Timers, SIO0, 4-disc virtual CD-ROM, GPU, MDEC, SPU1, Save States).
    add_library(nfg_psxruntime STATIC
        nfg_psxruntime/src/gte.cpp
        nfg_psxruntime/src/memory.cpp
        nfg_psxruntime/src/cdrom.cpp
        nfg_psxruntime/src/hw.cpp
        nfg_psxruntime/src/bios.cpp
        nfg_psxruntime/src/heap_rescue.cpp
        nfg_psxruntime/src/interpreter.cpp
        nfg_psxruntime/src/system.cpp
        nfg_psxruntime/src/gpu.cpp
        nfg_psxruntime/src/gpu_thread.cpp
        nfg_psxruntime/src/clut_census.cpp
        nfg_psxruntime/src/gpu_hw_d3d11.cpp
        nfg_psxruntime/src/model_swap.cpp
        nfg_psxruntime/src/gpu_model_swap.cpp
        nfg_psxruntime/src/hats.cpp
        nfg_psxruntime/src/gpu_hats.cpp
        nfg_psxruntime/src/mdec.cpp
        nfg_psxruntime/src/spu.cpp
        nfg_psxruntime/src/state.cpp
        nfg_psxruntime/src/tex_dump.cpp)
    target_include_directories(nfg_psxruntime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/nfg_psxruntime/include")
    target_include_directories(nfg_psxruntime PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cgltf"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb")
    target_compile_options(nfg_psxruntime PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(nfg_psxruntime PUBLIC d3d11 dxgi d3dcompiler)
    endif()

    # NFG PS1 disc-free unit & regression tests: ninja nfg_psxgte_test nfg_psxrecomp_test nfg_psxdisc_test nfg_psxgpuspu_test nfg_psxtexdump_test
    if(NOCTURNE_HAS_TESTS)
        add_executable(nfg_psxgte_test EXCLUDE_FROM_ALL tests/psx_gte_test.cpp)
        target_link_libraries(nfg_psxgte_test PRIVATE nfg_psxruntime)
        target_compile_options(nfg_psxgte_test PRIVATE -Wall -Wextra)

        add_executable(nfg_psxrecomp_test EXCLUDE_FROM_ALL
            tests/psx_recomp_test.cpp
            recomp/nfg_psxrecomp/psx_exe.cpp
            recomp/nfg_psxrecomp/analysis.cpp
            recomp/nfg_psxrecomp/codegen.cpp)
        target_include_directories(nfg_psxrecomp_test PRIVATE recomp/nfg_psxrecomp)
        target_link_libraries(nfg_psxrecomp_test PRIVATE nfg_psxruntime)
        target_compile_options(nfg_psxrecomp_test PRIVATE -Wall -Wextra)

        add_executable(nfg_psxdisc_test EXCLUDE_FROM_ALL tests/psx_disc_test.cpp)
        target_link_libraries(nfg_psxdisc_test PRIVATE nfg_psxruntime)
        target_compile_options(nfg_psxdisc_test PRIVATE -Wall -Wextra)

        add_executable(nfg_psxgpuspu_test EXCLUDE_FROM_ALL tests/psx_gpu_spu_test.cpp)
        target_link_libraries(nfg_psxgpuspu_test PRIVATE nfg_psxruntime)
        target_compile_options(nfg_psxgpuspu_test PRIVATE -Wall -Wextra)

        add_executable(nfg_psxtexdump_test EXCLUDE_FROM_ALL tests/psx_tex_dump_test.cpp)
        target_link_libraries(nfg_psxtexdump_test PRIVATE nfg_psxruntime)
        target_compile_options(nfg_psxtexdump_test PRIVATE -Wall -Wextra)
    endif()
endif()

if(PS2_RUNTIME_LIB AND NOT EMSCRIPTEN)
    set(PS2_PREBUILT ON)
    set(PS2_API INTERFACE)
    add_library(ps2runtime STATIC IMPORTED)
    set_target_properties(ps2runtime PROPERTIES IMPORTED_LOCATION "${PS2_RUNTIME_LIB}")
else()
    set(PS2_PREBUILT OFF)
    set(PS2_API PUBLIC)
    add_library(ps2runtime STATIC
        runtime/src/memory.cpp
        runtime/src/os.cpp
        runtime/src/dispatch.cpp
        runtime/src/system.cpp
        runtime/src/kernel.cpp
        runtime/src/hw.cpp
        runtime/src/cop.cpp
        runtime/src/disc.cpp
        runtime/src/disc_folder.cpp
        runtime/src/disc_bundle.cpp
        runtime/src/disc_patches.cpp
        runtime/src/dmac.cpp
        runtime/src/vif.cpp
        runtime/src/vu_micro.cpp
        runtime/src/vu_jit.cpp
        runtime/src/vu_jit_web.cpp
        runtime/src/live_build.cpp
        runtime/src/vu_live.cpp
        runtime/src/ee_live.cpp
        runtime/src/ipu/idct.cpp
        runtime/src/ipu/ipu.cpp
        runtime/src/png_codec.cpp
        runtime/src/dds_codec.cpp
        runtime/src/gs/gs.cpp
        runtime/src/gs/gif.cpp
        runtime/src/gs/queue.cpp
        runtime/src/gs/raster.cpp
        runtime/src/iop/cpu.cpp
        runtime/src/iop/kernel.cpp
        runtime/src/iop/libs.cpp
        runtime/src/iop/hw.cpp
        runtime/src/iop/spu2.cpp
        runtime/src/iop/sio2.cpp
        runtime/src/iop/io.cpp
        runtime/src/iop/cdvd.cpp
        runtime/src/iop/sif.cpp
        runtime/src/iop/cdvdfsv.cpp)
    target_compile_options(ps2runtime PRIVATE -Wall -Wextra)
    if(NOT EMSCRIPTEN)
        # Vector programs the build does not know are compiled while the game runs (runtime/src/vu_live.cpp, docs/vu-live.md): the
        # generator is the one of the vurecomp tool, and the headers its output includes are embedded in the runner.
        target_sources(ps2runtime PRIVATE recomp/vurecomp_gen.cpp)
        # Main processor code that the build does not know is translated, compiled and loaded while the game runs too
        # (runtime/src/ee_live.cpp, docs/ee-live.md): the translator is the one of the eerecomp tool, and the headers its output includes
        # are embedded in the runner as well.
        target_sources(ps2runtime PRIVATE recomp/eerecomp_gen.cpp recomp/codegen.cpp recomp/analysis.cpp recomp/r5900.cpp recomp/elf.cpp recomp/snr2.cpp)
        target_include_directories(ps2runtime PRIVATE recomp)
        foreach(entry "cpu:Cpu" "fpu:Fpu" "vu:Vu" "vu_ops:VuOps" "memory:Memory" "mmi:Mmi" "generated:Generated" "ee_live_abi:EeLiveAbi")
            string(REPLACE ":" ";" pair "${entry}")
            list(GET pair 0 hdr)
            list(GET pair 1 sym)
            set(live_hdr "${CMAKE_BINARY_DIR}/live_hdr_${hdr}.cpp")
            add_custom_command(OUTPUT "${live_hdr}"
                COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/include/ps2/${hdr}.hpp -DOUT=${live_hdr} -DNAME=kLiveHdr${sym} -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
                DEPENDS runtime/include/ps2/${hdr}.hpp cmake/embed.cmake)
            target_sources(ps2runtime PRIVATE "${live_hdr}")
        endforeach()
        # the compiler this runner was built with is the last place vu_live.cpp looks for one
        set_property(SOURCE runtime/src/live_build.cpp APPEND PROPERTY COMPILE_DEFINITIONS "PS2_LIVE_DEFAULT_CXX=\"${CMAKE_CXX_COMPILER}\"")
    endif()
endif()
if(WIN32)
    target_link_libraries(ps2runtime ${PS2_API} synchronization)  # runtime/src/gs/queue.cpp uses WaitOnAddress/WakeByAddressAll even without wgpu
elseif(NOT EMSCRIPTEN)
    target_link_libraries(ps2runtime ${PS2_API} ${CMAKE_DL_LIBS})  # vu_live.cpp loads libraries with dlopen
endif()
target_include_directories(ps2runtime ${PS2_API} "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include")

if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS)
    # Rewritten EE instructions after FlushCache/iFlushCache, no game needed.
    add_executable(ps2icachetest EXCLUDE_FROM_ALL tests/ee_icache.cpp)
    target_link_libraries(ps2icachetest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2icachetest PRIVATE synchronization)
    endif()
endif()
# the IOP thread manager tested through a synthetic module, no game needed: ninja ps2thbasetest
if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS)
    add_executable(ps2thbasetest EXCLUDE_FROM_ALL tests/iop_thbase.cpp)
    target_include_directories(ps2thbasetest PRIVATE runtime/src)
    target_link_libraries(ps2thbasetest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2thbasetest PRIVATE synchronization)  # the GS queue's WaitOnAddress, which the wgpu line above adds only with wgpu
    endif()
    # the emulation thread's big stack (host/big_stack_thread.hpp), no game and no runtime needed: ninja ps2bigstacktest
    add_executable(ps2bigstacktest EXCLUDE_FROM_ALL tests/big_stack.cpp)
    target_link_libraries(ps2bigstacktest PRIVATE pthread)
    # the memory card file and save state writes, no game needed: ninja ps2savetest
    add_executable(ps2savetest EXCLUDE_FROM_ALL tests/save_files.cpp)
    target_include_directories(ps2savetest PRIVATE runtime/src)
    target_link_libraries(ps2savetest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2savetest PRIVATE synchronization)
    endif()
    # which graphics chips get the draw program without wgpu's run-time checks by default (no game, no graphics): ninja ps2trustedtest
    add_executable(ps2trustedtest EXCLUDE_FROM_ALL tests/trusted_shader.cpp)
    target_include_directories(ps2trustedtest PRIVATE runtime/src)
    # the picture pace's hold (runtime/include/ps2/pace.hpp) with made-up games, no game and no runtime needed: ninja ps2pacetest
    add_executable(ps2pacetest EXCLUDE_FROM_ALL tests/pace.cpp)
    target_include_directories(ps2pacetest PRIVATE runtime/include)
    # the foliage sway's breeze and its leaf list (runtime/src/gs/gpu/foliage.hpp), no game needed: ninja ps2foliagetest
    add_executable(ps2foliagetest EXCLUDE_FROM_ALL tests/foliage_sway.cpp runtime/src/gs/gpu/foliage.cpp)
    target_include_directories(ps2foliagetest PRIVATE runtime/src)
    # the lines of the picture each video mode shows (480p must not be cut like a TV picture): ninja ps2displaylinestest
    add_executable(ps2displaylinestest EXCLUDE_FROM_ALL tests/display_lines.cpp)
    target_include_directories(ps2displaylinestest PRIVATE runtime/src)
    target_link_libraries(ps2displaylinestest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2displaylinestest PRIVATE synchronization)
    endif()
    # a copy inside GS memory moves the picture whatever order TRXPOS DIR asks for, and never mirrors it: ninja ps2localcopytest
    add_executable(ps2localcopytest EXCLUDE_FROM_ALL tests/gs_local_copy.cpp)
    target_include_directories(ps2localcopytest PRIVATE runtime/src)
    target_link_libraries(ps2localcopytest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2localcopytest PRIVATE synchronization)
    endif()
    # the HUD Pillar-Anchor's narrowed scissor stays with the HUD shapes it moved, on the graphics card (skipped without one): ninja ps2hudscissortest
    add_executable(ps2hudscissortest EXCLUDE_FROM_ALL tests/gs_hud_scissor.cpp)
    target_include_directories(ps2hudscissortest PRIVATE runtime/src)
    target_link_libraries(ps2hudscissortest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2hudscissortest PRIVATE synchronization)
    endif()
endif()

set(PS2_WGPU_DIR "${CMAKE_SOURCE_DIR}/third_party/wgpu-native" CACHE PATH "wgpu-native release folder")
if(NOT EMSCRIPTEN AND NOT EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    message(WARNING "wgpu-native not found in ${PS2_WGPU_DIR}: the PS2 runner is built without a GPU renderer (software only, no Hardware GS). Run scripts/fetch_wgpu.sh first.")
endif()
if(EMSCRIPTEN OR EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    set(PS2_GS_WGSL "${CMAKE_BINARY_DIR}/gs_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_GS_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/gs.wgsl -DOUT=${PS2_GS_WGSL} -DNAME=kGsShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/gs.wgsl cmake/embed.cmake)
    set(PS2_BLIT_WGSL "${CMAKE_BINARY_DIR}/blit_wgsl.cpp")
    add_custom_command(OUTPUT "${PS2_BLIT_WGSL}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/blit.wgsl -DOUT=${PS2_BLIT_WGSL} -DNAME=kBlitShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS runtime/src/gs/gpu/blit.wgsl cmake/embed.cmake)
    # The experimental hardware drawing path (hwdraw*, hwcache*, hwstat*): off unless PS2_GPU_HW=1 is set. The browser build
    # compiles the three files as empty stubs and embeds none of its shaders.
    # NFG-HWGS (nfg_hwgs*): standalone [BETA] hardware GS path off unless NFG_HWGS=1 is set.
    set(PS2_HW_SOURCES runtime/src/gs/gpu/hwdraw.cpp runtime/src/gs/gpu/hwstat.cpp runtime/src/gs/gpu/hwcache.cpp runtime/src/gs/gpu/nfg_hwgs.cpp runtime/src/gs/gpu/nfg_hwgs_prof.cpp runtime/src/gs/gpu/nfg_hwgs_census.cpp runtime/src/gs/gpu/nfg_hwgs_depth.cpp)
    if(NOT EMSCRIPTEN)
        set(PS2_HW_WGSL "${CMAKE_BINARY_DIR}/hw_wgsl.cpp")
        add_custom_command(OUTPUT "${PS2_HW_WGSL}"
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/hwdraw.wgsl -DOUT=${PS2_HW_WGSL} -DNAME=kHwShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
            DEPENDS runtime/src/gs/gpu/hwdraw.wgsl cmake/embed.cmake)
        set(PS2_CACHE_WGSL "${CMAKE_BINARY_DIR}/cache_wgsl.cpp")
        add_custom_command(OUTPUT "${PS2_CACHE_WGSL}"
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/hwcache.wgsl -DOUT=${PS2_CACHE_WGSL} -DNAME=kCacheShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
            DEPENDS runtime/src/gs/gpu/hwcache.wgsl cmake/embed.cmake)
        set(PS2_HW_SYNC_WGSL "${CMAKE_BINARY_DIR}/hw_sync_wgsl.cpp")
        add_custom_command(OUTPUT "${PS2_HW_SYNC_WGSL}"
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/hwdraw_sync.wgsl -DOUT=${PS2_HW_SYNC_WGSL} -DNAME=kHwSyncShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
            DEPENDS runtime/src/gs/gpu/hwdraw_sync.wgsl cmake/embed.cmake)
        set(PS2_NFG_HWGS_WGSL "${CMAKE_BINARY_DIR}/nfg_hwgs_wgsl.cpp")
        add_custom_command(OUTPUT "${PS2_NFG_HWGS_WGSL}"
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/nfg_hwgs.wgsl -DOUT=${PS2_NFG_HWGS_WGSL} -DNAME=kNfgHwgsShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
            DEPENDS runtime/src/gs/gpu/nfg_hwgs.wgsl cmake/embed.cmake)
        set(PS2_NFG_HWGS_SYNC_WGSL "${CMAKE_BINARY_DIR}/nfg_hwgs_sync_wgsl.cpp")
        add_custom_command(OUTPUT "${PS2_NFG_HWGS_SYNC_WGSL}"
            COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/runtime/src/gs/gpu/nfg_hwgs_sync.wgsl -DOUT=${PS2_NFG_HWGS_SYNC_WGSL} -DNAME=kNfgHwgsSyncShader -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
            DEPENDS runtime/src/gs/gpu/nfg_hwgs_sync.wgsl cmake/embed.cmake)
        list(APPEND PS2_HW_SOURCES "${PS2_HW_WGSL}" "${PS2_HW_SYNC_WGSL}" "${PS2_CACHE_WGSL}" "${PS2_NFG_HWGS_WGSL}" "${PS2_NFG_HWGS_SYNC_WGSL}")
    endif()
    if(NOT PS2_PREBUILT)
        target_sources(ps2runtime PRIVATE runtime/src/gs/gpu/gpu.cpp runtime/src/gs/gpu/tex_pack.cpp runtime/src/gs/gpu/tex_census.cpp runtime/src/gs/gpu/arachno.cpp runtime/src/gs/gpu/foliage.cpp runtime/src/gs/gpu/native_scale.cpp runtime/src/gs/gpu/tiles.cpp "${PS2_GS_WGSL}" "${PS2_BLIT_WGSL}" ${PS2_HW_SOURCES})
    endif()
    target_compile_definitions(ps2runtime ${PS2_API} PS2_GPU)
    if(EMSCRIPTEN)
        target_compile_options(ps2runtime PUBLIC --use-port=emdawnwebgpu)
        target_link_options(ps2runtime PUBLIC --use-port=emdawnwebgpu)
    else()
        if(NOT PS2_PREBUILT)
            target_include_directories(ps2runtime PRIVATE "${PS2_WGPU_DIR}/include")
        endif()
        if(WIN32)
            target_link_libraries(ps2runtime ${PS2_API} "${PS2_WGPU_DIR}/lib/libwgpu_native.a" ws2_32 userenv ntdll synchronization pthread m)
        else()
            target_link_libraries(ps2runtime ${PS2_API} "${PS2_WGPU_DIR}/lib/libwgpu_native.a" dl pthread m)
        endif()
        if(APPLE)
            target_link_libraries(ps2runtime ${PS2_API} "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreFoundation" "-framework IOKit" "-framework IOSurface" objc)
        endif()
    endif()
    # the GS's mipmapping in the software reference and the draw program, no game data (docs/mipmap.md): ninja ps2mipmaptest
    if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS)
        add_executable(ps2mipmaptest EXCLUDE_FROM_ALL tests/mipmap.cpp)
        target_include_directories(ps2mipmaptest PRIVATE runtime/src)
        target_link_libraries(ps2mipmaptest PRIVATE ps2runtime)
    endif()
endif()

# Differential test of the experimental card path (hwdraw.cpp) against the painter: ninja ps2hwalpha. Links the runtime (the draw path is the game's own).
if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS AND EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    add_executable(ps2hwalpha EXCLUDE_FROM_ALL tests/hwalpha.cpp)
    target_include_directories(ps2hwalpha PRIVATE runtime/src "${PS2_WGPU_DIR}/include")
    target_link_libraries(ps2hwalpha PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2hwalpha PRIVATE synchronization)
    endif()
endif()

# Stand-alone measurements of what the card path asks of a graphics card: ninja ps2hwprobe. Uses wgpu only, not the runtime.
if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS AND EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
    add_executable(ps2hwprobe EXCLUDE_FROM_ALL tests/hwprobe.cpp)
    target_include_directories(ps2hwprobe PRIVATE "${PS2_WGPU_DIR}/include")
    if(WIN32)
        target_link_libraries(ps2hwprobe PRIVATE "${PS2_WGPU_DIR}/lib/libwgpu_native.a" ws2_32 userenv ntdll synchronization pthread m)
    else()
        target_link_libraries(ps2hwprobe PRIVATE "${PS2_WGPU_DIR}/lib/libwgpu_native.a" dl pthread m)
    endif()
    if(APPLE)
        target_link_libraries(ps2hwprobe PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreFoundation" "-framework IOKit" "-framework IOSurface" objc)
    endif()
endif()

if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS)
    add_executable(ps2sifcmdtest EXCLUDE_FROM_ALL tests/sif_cmd_intr.cpp)
    target_include_directories(ps2sifcmdtest PRIVATE runtime/src)
    target_link_libraries(ps2sifcmdtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2sifcmdtest PRIVATE synchronization)  # the GS queue's WaitOnAddress, which the wgpu line above adds only with wgpu
    endif()
    # the four-lane VU0 macro helpers the recompiler calls against the one-lane ones, and the flag liveness that goes with
    # them (headers and the decoder only, no game needed): ninja ps2vu0inlinetest && ./ps2vu0inlinetest [rounds]
    add_executable(ps2vu0inlinetest EXCLUDE_FROM_ALL tests/vu0_inline.cpp recomp/r5900.cpp)
    target_include_directories(ps2vu0inlinetest PRIVATE runtime/include recomp)
    # VU control-flow, E-bit return, and ILW/branch-register timing regression fixture: ninja ps2vuregtest
    add_executable(ps2vuregtest EXCLUDE_FROM_ALL tests/test_vu_regression.cpp runtime/src/vu_micro.cpp)
    target_include_directories(ps2vuregtest PRIVATE runtime/include runtime/src)
    if(WIN32)
        target_link_libraries(ps2vuregtest PRIVATE synchronization)
    endif()
    # the GS message ring between two threads (wrap, full ring, held batches, sleeps and wake-ups), no game needed: ninja ps2queuestresstest
    add_executable(ps2queuestresstest EXCLUDE_FROM_ALL tests/gs_queue_stress.cpp)
    target_include_directories(ps2queuestresstest PRIVATE runtime/src)
    target_link_libraries(ps2queuestresstest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2queuestresstest PRIVATE synchronization)
    endif()
    # the late float clean-up of the compiled VU1 programs against the old one, on every bit pattern and with the processor's
    # "denormals are zero" bit set (ps2/vu_ops.hpp), no game needed: ninja ps2vucleanuptest
    add_executable(ps2vucleanuptest EXCLUDE_FROM_ALL tests/test_vu_cleanup.cpp)
    target_include_directories(ps2vucleanuptest PRIVATE runtime/include)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
        target_compile_options(ps2vucleanuptest PRIVATE -msse4.1)
    endif()
    # the decode cache's blocks (runtime/src/gs/gpu/gpu.cpp, for_cells) against the drawing program's address tables, no game needed: ninja ps2decodecachetest
    add_executable(ps2decodecachetest EXCLUDE_FROM_ALL tests/decode_cache.cpp)
    target_link_libraries(ps2decodecachetest PRIVATE ps2runtime)
    # the triangle set-up of the drawing thread (vectors, runtime/src/gs/gpu/setup.hpp) against the scalar arithmetic, bit for bit,
    # no game needed: ninja ps2drawsetuptest
    add_executable(ps2drawsetuptest EXCLUDE_FROM_ALL tests/draw_setup.cpp)
    target_include_directories(ps2drawsetuptest PRIVATE runtime/include runtime/src)
    # the tile lists of a drawing batch (runtime/src/gs/gpu/tiles.cpp) against the way they were built before, word for word; also times
    # batches recorded from a game. No game needed: ninja ps2tilelisttest
    add_executable(ps2tilelisttest EXCLUDE_FROM_ALL tests/tile_lists.cpp)
    if(NOT EXISTS "${PS2_WGPU_DIR}/lib/libwgpu_native.a")
        target_sources(ps2tilelisttest PRIVATE runtime/src/gs/gpu/tiles.cpp)
    endif()
    target_include_directories(ps2tilelisttest PRIVATE runtime/include runtime/src)
    target_link_libraries(ps2tilelisttest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2tilelisttest PRIVATE synchronization)
    endif()
    # damaged disc images, IOP modules and boot ELFs refused cleanly, no game needed: ninja ps2discinputtest
    add_executable(ps2discinputtest EXCLUDE_FROM_ALL tests/disc_input.cpp)
    target_include_directories(ps2discinputtest PRIVATE runtime/src recomp)
    target_link_libraries(ps2discinputtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2discinputtest PRIVATE synchronization)
    endif()
    # bad guest pointers and sizes at the IOP's libraries and the SIF cut or refused, no game needed: ninja ps2iopboundstest
    add_executable(ps2iopboundstest EXCLUDE_FROM_ALL tests/iop_bounds.cpp)
    target_include_directories(ps2iopboundstest PRIVATE runtime/src)
    target_link_libraries(ps2iopboundstest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2iopboundstest PRIVATE synchronization)
    endif()
    # the IOP interpreter's decode table against the interpreter before it, and code that changes under it (no game needed): ninja ps2iopdecodetest
    add_executable(ps2iopdecodetest EXCLUDE_FROM_ALL tests/iop_decode.cpp)
    target_include_directories(ps2iopdecodetest PRIVATE runtime/src)
    target_link_libraries(ps2iopdecodetest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2iopdecodetest PRIVATE synchronization)
    endif()
    # modload #9 and cdvdman #44 (Tales of Destiny 2 / Director's Cut, no game needed): ninja ps2talestest
    add_executable(ps2talestest EXCLUDE_FROM_ALL tests/iop_tales.cpp)
    target_include_directories(ps2talestest PRIVATE runtime/src)
    target_link_libraries(ps2talestest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2talestest PRIVATE synchronization)
    endif()
    # the sound lines of the F9 problem report, no game needed: ninja ps2spu2summarytest
    add_executable(ps2spu2summarytest EXCLUDE_FROM_ALL tests/spu2_summary.cpp)
    target_include_directories(ps2spu2summarytest PRIVATE runtime/src)
    target_link_libraries(ps2spu2summarytest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2spu2summarytest PRIVATE synchronization)
    endif()
    # the thread lists of the F9 problem report, no game needed: ninja ps2threadreporttest
    add_executable(ps2threadreporttest EXCLUDE_FROM_ALL tests/thread_report.cpp)
    target_include_directories(ps2threadreporttest PRIVATE runtime/src)
    target_link_libraries(ps2threadreporttest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2threadreporttest PRIVATE synchronization)
    endif()
    # an EE sceSifSetDma whose transfer list or packet is in the scratchpad (issues 96 and 101, no game needed): ninja ps2sifsprtest
    add_executable(ps2sifsprtest EXCLUDE_FROM_ALL tests/sif_spr_dma.cpp)
    target_include_directories(ps2sifsprtest PRIVATE runtime/src)
    target_link_libraries(ps2sifsprtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2sifsprtest PRIVATE synchronization)
    endif()
    # an IOP reset with no image (SifIopReset("", 0), Need for Speed) and the waits after it, no game needed: ninja ps2iopresettest
    add_executable(ps2iopresettest EXCLUDE_FROM_ALL tests/iop_reboot_empty.cpp)
    target_include_directories(ps2iopresettest PRIVATE runtime/src)
    target_link_libraries(ps2iopresettest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2iopresettest PRIVATE synchronization)
    endif()
    # SMFLAG's SIFINIT, CMDINIT and BOOTEND while the IOP boots after a reset (public issue 61, no game needed): ninja ps2iopbootflagstest
    add_executable(ps2iopbootflagstest EXCLUDE_FROM_ALL tests/iop_boot_flags.cpp)
    target_include_directories(ps2iopbootflagstest PRIVATE runtime/src)
    target_link_libraries(ps2iopbootflagstest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2iopbootflagstest PRIVATE synchronization)
    endif()
    # a SIF command from the EE that no IOP module handles (public issue 70, Madagascar's 0x80000004), no game needed: ninja ps2sifunhandledtest
    add_executable(ps2sifunhandledtest EXCLUDE_FROM_ALL tests/sif_unhandled_cmd.cpp)
    target_include_directories(ps2sifunhandledtest PRIVATE runtime/src)
    target_link_libraries(ps2sifunhandledtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2sifunhandledtest PRIVATE synchronization)
    endif()
    # an interrupt pending at EI (or MTC0 Status, or a system call's return) is taken at once (issue 100, GTA Vice City, no game needed): ninja ps2eipendingtest
    add_executable(ps2eipendingtest EXCLUDE_FROM_ALL tests/ei_pending.cpp)
    target_include_directories(ps2eipendingtest PRIVATE runtime/src)
    target_link_libraries(ps2eipendingtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2eipendingtest PRIVATE synchronization)
    endif()
    # the IPU's inverse transform (BDEC) gives the same pixels bit for bit as the one it replaced, on millions of random blocks (no game needed): ninja ps2idctexacttest
    add_executable(ps2idctexacttest EXCLUDE_FROM_ALL tests/idct_exact.cpp)
    target_include_directories(ps2idctexacttest PRIVATE runtime/src)
    target_link_libraries(ps2idctexacttest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2idctexacttest PRIVATE synchronization)
    endif()
    # a sound stream sent by auto-DMA moves the IOP DMA channel's address on as the chip takes it in (issue 100, GTA Vice City, no game needed): ninja ps2admaprogresstest
    add_executable(ps2admaprogresstest EXCLUDE_FROM_ALL tests/adma_progress.cpp)
    target_include_directories(ps2admaprogresstest PRIVATE runtime/src)
    target_link_libraries(ps2admaprogresstest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2admaprogresstest PRIVATE synchronization)
    endif()
    # an IOP sceSifSetDma with SIF_DMA_INT_O raises the EE's SIF0 interrupt, channel 5 (public report 71, no game needed): ninja ps2sifdmatest
    add_executable(ps2sifdmatest EXCLUDE_FROM_ALL tests/sif_dma_intr.cpp)
    target_include_directories(ps2sifdmatest PRIVATE runtime/src)
    target_link_libraries(ps2sifdmatest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2sifdmatest PRIVATE synchronization)
    endif()
    # the SIF log names the server of an EE call and the run's summary counts the calls per server (public report 71, no game needed): ninja ps2sifcalllogtest
    add_executable(ps2sifcalllogtest EXCLUDE_FROM_ALL tests/sif_call_log.cpp)
    target_include_directories(ps2sifcalllogtest PRIVATE runtime/src)
    target_link_libraries(ps2sifcalllogtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2sifcalllogtest PRIVATE synchronization)
    endif()
    # cdvdman's sceCdSC (#50) and sceCdRC (#51) answer like a drive with a disc (issue 57, no game needed): ninja ps2cdvdsctest
    add_executable(ps2cdvdsctest EXCLUDE_FROM_ALL tests/cdvd_sc_rc.cpp)
    target_include_directories(ps2cdvdsctest PRIVATE runtime/src)
    target_link_libraries(ps2cdvdsctest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2cdvdsctest PRIVATE synchronization)
    endif()
    # a two-layer disc's plain search reads layer 0, cdvdman sceCdRM (#64), the i.LINK link chip with no cable (issues 57 and 91, no game needed): ninja ps2disclayerstest
    add_executable(ps2disclayerstest EXCLUDE_FROM_ALL tests/disc_layers_ilink.cpp)
    target_include_directories(ps2disclayerstest PRIVATE runtime/src)
    target_link_libraries(ps2disclayerstest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2disclayerstest PRIVATE synchronization)
    endif()
    # the EE's FILEIO calls in the old and the newer packet layout, rom0:ROMVER (issue 78, no game needed): ninja ps2fileiolayoutstest
    add_executable(ps2fileiolayoutstest EXCLUDE_FROM_ALL tests/fileio_layouts.cpp)
    target_include_directories(ps2fileiolayoutstest PRIVATE runtime/src)
    target_link_libraries(ps2fileiolayoutstest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2fileiolayoutstest PRIVATE synchronization)
    endif()
    # LOADFILE call 1 (sceSifLoadElf) copies an EE program from the disc into the EE's memory (issue 98, no game needed): ninja ps2loadfileelftest
    add_executable(ps2loadfileelftest EXCLUDE_FROM_ALL tests/loadfile_elf.cpp)
    target_include_directories(ps2loadfileelftest PRIVATE runtime/src)
    target_link_libraries(ps2loadfileelftest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2loadfileelftest PRIVATE synchronization)
    endif()
    # the stream command sceCdStStat answers the sectors in the stream buffer (issue 44, no game needed): ninja ps2cdvdstreamstattest
    add_executable(ps2cdvdstreamstattest EXCLUDE_FROM_ALL tests/cdvd_stream_stat.cpp)
    target_include_directories(ps2cdvdstreamstattest PRIVATE runtime/src)
    target_link_libraries(ps2cdvdstreamstattest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2cdvdstreamstattest PRIVATE synchronization)
    endif()
    # two RPC calls on one EE client before the first ended: each end wakes its own caller (issue 106, no game needed): ninja ps2sifcalloverlaptest
    add_executable(ps2sifcalloverlaptest EXCLUDE_FROM_ALL tests/sif_call_overlap.cpp)
    target_include_directories(ps2sifcalloverlaptest PRIVATE runtime/src)
    target_link_libraries(ps2sifcalloverlaptest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2sifcalloverlaptest PRIVATE synchronization)
    endif()
    # ioman AddDrv and DelDrv call the driver's init and deinit and keep a table of its devices (no game needed): ninja ps2iomandrvtest
    add_executable(ps2iomandrvtest EXCLUDE_FROM_ALL tests/ioman_drivers.cpp)
    target_include_directories(ps2iomandrvtest PRIVATE runtime/src)
    target_link_libraries(ps2iomandrvtest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2iomandrvtest PRIVATE synchronization)
    endif()
    # an UNPACK with CL 0 (or before any STCYCL) takes its data and the stream stays in step, no game needed: ninja ps2viftest
    add_executable(ps2viftest EXCLUDE_FROM_ALL tests/vif_cycle.cpp)
    target_include_directories(ps2viftest PRIVATE runtime/src)
    target_link_libraries(ps2viftest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2viftest PRIVATE synchronization)
    endif()
    # every UNPACK form under every STMOD, mask and write cycle equals the lane-by-lane rules, no game needed: ninja ps2vifunpacktest
    add_executable(ps2vifunpacktest EXCLUDE_FROM_ALL tests/vif_unpack_modes.cpp)
    target_include_directories(ps2vifunpacktest PRIVATE runtime/src)
    target_link_libraries(ps2vifunpacktest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2vifunpacktest PRIVATE synchronization)
    endif()
    # an XGKICK packet without an end does not swallow the next kick's packet (public issue 69), no game needed: ninja ps2gifrunawaytest
    add_executable(ps2gifrunawaytest EXCLUDE_FROM_ALL tests/gif_runaway.cpp)
    target_include_directories(ps2gifrunawaytest PRIVATE runtime/src)
    target_link_libraries(ps2gifrunawaytest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2gifrunawaytest PRIVATE synchronization)
    endif()
    # VIF1 holds a program started by MSCAL until the UNPACKs behind it are done, and PS2_VIF_DEFER=0 starts it at the MSCAL (public issue 69), no game
    # needed: ninja ps2vifdefertest, run it twice (once with the argument off)
    add_executable(ps2vifdefertest EXCLUDE_FROM_ALL tests/vif_defer.cpp)
    target_include_directories(ps2vifdefertest PRIVATE runtime/src)
    target_link_libraries(ps2vifdefertest PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(ps2vifdefertest PRIVATE synchronization)
    endif()
endif()

if(PS2_GENERATED)
    file(GLOB PS2_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
    add_library(ps2game STATIC ${PS2_UNITS})
    # a unit that crashed the compiler is built with lower optimisation (scripts/build_units.sh); no list, no change
    if(EXISTS "${CMAKE_SOURCE_DIR}/cmake/lowopt.cmake")
        include("${CMAKE_SOURCE_DIR}/cmake/lowopt.cmake")
    else()
        function(ps2_lowopt_apply tgt)
        endfunction()
    endif()
    ps2_lowopt_apply(ps2game)
    target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
    target_link_libraries(ps2game PUBLIC ps2runtime)
    target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable)
    if(EXISTS "${PS2_GENERATED}/units.hpp")
        target_precompile_headers(ps2game PRIVATE "${PS2_GENERATED}/units.hpp")
    endif()

    if(EMSCRIPTEN)
        set(PS2_WEB_ELF "" CACHE FILEPATH "Game executable preloaded as /game/core.elf")
        set(PS2_WEB_BOOT_FILE "" CACHE FILEPATH "Text file holding the argv[0] the game sees, preloaded as /game/boot.txt")
        set(PS2_WEB_PATCHES "" CACHE FILEPATH "Patch list the runtime writes into memory, preloaded as /game/patches.txt")
        add_executable(ps2web host/web.cpp)
        if(PS2_WEB_BOOT_FILE)
            target_link_options(ps2web PRIVATE "SHELL:--preload-file \"${PS2_WEB_BOOT_FILE}@/game/boot.txt\"")
        endif()
        if(PS2_WEB_PATCHES)
            target_link_options(ps2web PRIVATE "SHELL:--preload-file \"${PS2_WEB_PATCHES}@/game/patches.txt\"")
        endif()
        target_link_libraries(ps2web PRIVATE ps2game ps2runtime)
        target_link_options(ps2web PRIVATE --profiling-funcs -sJSPI -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456 -sPTHREAD_POOL_SIZE=2 -sALLOW_TABLE_GROWTH=1 -lidbfs.js -sSTACK_SIZE=16777216 -sENVIRONMENT=web
            -sEXPORTED_FUNCTIONS=_main,_ps2web_pad,_ps2web_pad_connected,_ps2web_resize,_ps2web_gpu_ms,_ps2web_frames,_ps2web_primitives,_ps2web_audio_ring,_ps2web_audio_queued_ms,_ps2web_idle_ms,_ps2web_vu_interpreted,_ps2web_quick_state,_ps2web_video_options,_ps2web_stream
            -sEXPORTED_RUNTIME_METHODS=callMain,addRunDependency,removeRunDependency,HEAPU8,ENV
            --shell-file ${CMAKE_SOURCE_DIR}/web/shell.html --preload-file ${PS2_WEB_ELF}@/game/core.elf)
        set_target_properties(ps2web PROPERTIES SUFFIX ".html" LINK_DEPENDS ${CMAKE_SOURCE_DIR}/web/shell.html)
        return()
    endif()

    add_executable(ps2run host/main.cpp host/crash.cpp)  # crash.cpp: the lines a crash writes to the log
    target_link_libraries(ps2run PRIVATE ps2game ps2runtime)
    if(TARGET nocturne_lua54)
        target_link_libraries(ps2run PRIVATE nocturne_lua54)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE host/profile.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
    elseif(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        target_sources(ps2run PRIVATE host/profile_win.cpp)
        target_compile_definitions(ps2run PRIVATE PS2_PROFILE)
        target_link_libraries(ps2run PRIVATE winmm)
    endif()
    if(WIN32)
        # The main thread of a headless run (and the window thread) get 1 MB on Windows, 8 MB on Linux; the emulation thread's own
        # size is set in host/big_stack_thread.hpp. Untested on Windows (no Windows build on the Linux PC): the llvm-mingw linker
        # (lld) takes --stack,<bytes> as the stack reserve of the executable.
        # PS2_WIN_SMALL_STACK=ON (scripts/wine-bench.sh build --small-stack) builds the old way, with Windows' default 1 MB stacks, to
        # check that the test bench still sees the stack overflow of public issue 42 (docs/wine-bench.md).
        option(PS2_WIN_SMALL_STACK "Windows: no big stacks (the behaviour before lane boot-stack), only for the test bench" OFF)
        if(PS2_WIN_SMALL_STACK)
            target_compile_definitions(ps2run PRIVATE PS2_SMALL_STACK)
        else()
            target_link_options(ps2run PRIVATE -Wl,--stack,16777216)
        endif()
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/sdl2")
        set(SDL2_NO_MWINDOWS ON)
    endif()
    find_package(SDL2 QUIET)
    if(SDL2_FOUND AND NOT EMSCRIPTEN)
        if(WIN32)
            set(PS2_FMV_PLAYER_SRC host/fmv_player_win.cpp)
        else()
            set(PS2_FMV_PLAYER_SRC host/fmv_player_stub.cpp)
        endif()
        target_sources(ps2run PRIVATE host/window.cpp host/window_pad_script.cpp host/mod_engine.cpp host/mod_runtime.cpp host/coop_net.cpp host/coop_session.cpp host/keymap.cpp host/quickmenu.cpp host/stretch.cpp host/stutter_log.cpp host/screenshot.cpp ${NOCTURNE_RA_SRC} host/ui_draw.cpp host/debug_hud.cpp ${PS2_FMV_PLAYER_SRC})
        nocturne_link_ra(ps2run)
        set(PS2_GAME_ID "sh2" CACHE STRING "Active game profile id (sh1, sh2, sh3)")
        target_compile_definitions(ps2run PRIVATE PS2_WINDOW)
        if(PS2_GAME_ID STREQUAL "sh1")
            target_compile_definitions(ps2run PRIVATE PS2_GAME_SH1=1)
        elseif(PS2_GAME_ID STREQUAL "sh3")
            target_compile_definitions(ps2run PRIVATE PS2_GAME_SH3=1)
        endif()
        if(WIN32 AND PS2_WIN_STATIC AND TARGET SDL2::SDL2-static)
            target_link_libraries(ps2run PRIVATE SDL2::SDL2-static)
        else()
            target_link_libraries(ps2run PRIVATE SDL2::SDL2)
            if(WIN32)
                add_custom_command(TARGET ps2run POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:ps2run>)
            endif()
        endif()
        if(WIN32)
            target_sources(ps2run PRIVATE host/game.rc)
            target_link_libraries(ps2run PRIVATE shell32 ole32 gdi32 dwmapi windowscodecs uuid winmm ws2_32 mfplat mfreadwrite mfuuid)
            # Microsoft's shader compiler for Direct3D 12 (scripts/fetch_dxc.sh): used when the two DLLs sit next to ps2run.exe,
            # FXC otherwise. Not shipped with the source: each PC downloads it.
            foreach(dxc_dll dxcompiler.dll dxil.dll)
                if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/dxc/${dxc_dll}")
                    add_custom_command(TARGET ps2run POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/third_party/dxc/${dxc_dll}" $<TARGET_FILE_DIR:ps2run>)
                endif()
            endforeach()
            # A window (GUI) program, so a double-click or a shortcut opens no console window (-mwindows; SDL2_NO_MWINDOWS above
            # keeps SDL's own package from adding it). The entry point still reaches main() in host/main.cpp, which gives stdout
            # and stderr back: a pipe or file of the parent as it is, else the console of the parent, else NUL.
            set_target_properties(ps2run PROPERTIES WIN32_EXECUTABLE ON)
        endif()
        # the game controller path tested with SDL's virtual controllers, no game needed: ninja -C build/native-<game> ps2padtest
        add_executable(ps2padtest EXCLUDE_FROM_ALL host/pad_test.cpp host/window.cpp host/window_pad_script.cpp host/mod_engine.cpp host/mod_runtime.cpp host/coop_net.cpp host/coop_session.cpp host/keymap.cpp host/quickmenu.cpp host/stretch.cpp host/stutter_log.cpp host/screenshot.cpp ${NOCTURNE_RA_SRC} host/ui_draw.cpp host/debug_hud.cpp ${PS2_FMV_PLAYER_SRC})
        target_include_directories(ps2padtest PRIVATE runtime/src)
        nocturne_link_ra(ps2padtest)
        target_link_libraries(ps2padtest PRIVATE ps2runtime SDL2::SDL2)
        if(WIN32)
            target_link_libraries(ps2padtest PRIVATE shell32 ole32 gdi32 dwmapi windowscodecs uuid winmm ws2_32 mfplat mfreadwrite mfuuid)
        endif()
        if(NOCTURNE_HAS_TESTS)
            # HD texture pack loader, CLUT hashing, buddy+LRU pool, async PNG codec, IPU FMV hashing, SoundPipe seqlock & WMF backend test
            add_executable(nocturne_texpack_test EXCLUDE_FROM_ALL tests/tex_pack_test.cpp host/stretch.cpp ${PS2_FMV_PLAYER_SRC})
            target_include_directories(nocturne_texpack_test PRIVATE host runtime/include runtime/src)
            target_link_libraries(nocturne_texpack_test PRIVATE ps2runtime)
            if(WIN32)
                target_link_libraries(nocturne_texpack_test PRIVATE ole32 uuid mfplat mfreadwrite mfuuid synchronization)
            endif()
        endif()
        if(WIN32 AND NOT TARGET nocturne_launcher)
            set(NOCTURNE_LAUNCHER_CORE_SOURCES
                launcher/launcher_app.cpp
                launcher/launcher_home.cpp
                launcher/launcher_gamepad.cpp
                launcher/launcher_chronicle.cpp
                launcher/launcher_settings.cpp
                launcher/launcher_game_settings.cpp
                launcher/launcher_auto_update.cpp
                launcher/launcher_special_builds.cpp
                launcher/launcher_pages.cpp
                launcher/nfg_memcard_suite.cpp
                launcher/nfg_memcard_slots.cpp
                launcher/nfg_memcard_transfer.cpp
                launcher/launcher_memcard_ui.cpp
                launcher/launcher_memcard_transfer.cpp
                launcher/launcher_setup_wizard.cpp
                launcher/launcher_bugreport.cpp
                launcher/launcher_credits.cpp
                launcher/launcher_trophies.cpp
                launcher/launcher_retroachievements.cpp
                host/achievements_cache.cpp
                host/retro_achievements.cpp
                host/ra_http_win.cpp
                host/ra_credentials.cpp
                launcher/launcher_mods.cpp
                launcher/launcher_extras.cpp
                launcher/launcher_kdl_subtitles.cpp
                launcher/launcher_hats.cpp
                launcher/launcher_library.cpp
                launcher/launcher_cards.cpp
                launcher/launcher_card_packs_modal.cpp
                launcher/nfg_card_packs.cpp
                launcher/launcher_coop.cpp
                launcher/launcher_data.cpp
                launcher/launcher_mods_data.cpp
                launcher/launcher_library_data.cpp
                launcher/launcher_audio.cpp
                host/coop_net.cpp
                host/coop_session.cpp
                host/mod_engine.cpp
                host/mod_runtime.cpp
                host/ui_draw.cpp
                launcher/launcher_prompts.cpp)
            # Standalone Native C++ Direct2D/DirectWrite Launcher (staged as "Shadow Hearts Nocturne.exe")
            add_executable(nocturne_launcher WIN32
                launcher/main.cpp
                ${NOCTURNE_LAUNCHER_CORE_SOURCES}
                launcher/launcher.rc)
            target_include_directories(nocturne_launcher PRIVATE host launcher)
            target_compile_options(nocturne_launcher PRIVATE -Wall -Wextra)
            target_link_options(nocturne_launcher PRIVATE -municode)
            target_link_libraries(nocturne_launcher PRIVATE d2d1 dwrite dwmapi windowscodecs uuid ole32 shell32 comdlg32 winmm gdi32 ws2_32)
            nocturne_link_ra(nocturne_launcher)

            if(NOCTURNE_HAS_TESTS)
                # Launcher data, keys.ini, save-slot, backup & headless Direct2D render test: ninja -C build/native-<game> nocturne_launcher_test
                add_executable(nocturne_launcher_test EXCLUDE_FROM_ALL
                    tests/launcher_test.cpp
                    host/utf8_manifest.rc
                    ${NOCTURNE_LAUNCHER_CORE_SOURCES})
                target_include_directories(nocturne_launcher_test PRIVATE host launcher)
                target_compile_options(nocturne_launcher_test PRIVATE -Wall -Wextra)
                target_link_libraries(nocturne_launcher_test PRIVATE d2d1 dwrite dwmapi windowscodecs uuid ole32 shell32 comdlg32 winmm gdi32 ws2_32)
                nocturne_link_ra(nocturne_launcher_test)
                if(TARGET nocturne_lua54)
                    target_link_libraries(nocturne_launcher_test PRIVATE nocturne_lua54)
                endif()
            endif()
        endif()
    endif()

    # Fast-Update Architecture: standalone per-game DLL (games/<slug>/game.dll) with zero runtime/SDL2/wgpu linkage.
    if(NOT EMSCRIPTEN)
        add_library(ps2_game_dll SHARED ${PS2_UNITS} host/ps2_game_dll.cpp)
        ps2_lowopt_apply(ps2_game_dll)
        target_include_directories(ps2_game_dll PRIVATE "${PS2_GENERATED}" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include")
        target_compile_definitions(ps2_game_dll PRIVATE PS2_LIVE_EE=1)
        target_compile_options(ps2_game_dll PRIVATE -Wno-unused-label -Wno-unused-variable)
        if(EXISTS "${PS2_GENERATED}/units.hpp")
            target_precompile_headers(ps2_game_dll PRIVATE "${PS2_GENERATED}/units.hpp")
        endif()
        set_target_properties(ps2_game_dll PROPERTIES PREFIX "" OUTPUT_NAME "game")
    endif()
endif()

# PlayStation 1 Native Executable (Koudelka.exe / psxrun)
set(PSX_GENERATED "" CACHE PATH "Folder with the C++20 units generated by nfg_psxrecomp for a PS1 game")
if(PSX_GENERATED AND NOT EMSCRIPTEN)
    file(GLOB PSX_UNITS CONFIGURE_DEPENDS "${PSX_GENERATED}/*.cpp")
    if(NOT PSX_UNITS)
        message(STATUS "PSX_GENERATED (${PSX_GENERATED}) has no .cpp units yet — skipping psxgame/psxrun until nfg_psxrecomp runs.")
    else()
        add_library(psxgame STATIC ${PSX_UNITS})
        target_include_directories(psxgame PUBLIC "${PSX_GENERATED}")
        target_link_libraries(psxgame PUBLIC nfg_psxruntime)
        target_compile_options(psxgame PRIVATE -Wno-unused-label -Wno-unused-variable)

        if(WIN32)
            list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/sdl2")
            set(SDL2_NO_MWINDOWS ON)
        endif()
        find_package(SDL2 QUIET)
        if(SDL2_FOUND)
            if(WIN32)
                set(PSX_FMV_PLAYER_SRC host/fmv_player_win.cpp)
            else()
                set(PSX_FMV_PLAYER_SRC host/fmv_player_stub.cpp)
            endif()
            add_executable(psxrun
                host/psx_main.cpp
                host/psx_host_ui.cpp
                host/psx_photo_freecam.cpp
                host/mod_engine.cpp
                host/mod_runtime.cpp
                host/coop_net.cpp
                host/coop_session.cpp
                host/keymap.cpp
                host/quickmenu.cpp
                host/stretch.cpp
                host/screenshot.cpp
                host/ui_draw.cpp
                host/debug_hud.cpp
                runtime/src/os.cpp
                runtime/src/png_codec.cpp
                runtime/src/dds_codec.cpp
                ${PSX_FMV_PLAYER_SRC})
            target_include_directories(psxrun PRIVATE host runtime/include runtime/src)
            target_compile_definitions(psxrun PRIVATE PSX_HAS_GENERATED=1)
            target_compile_options(psxrun PRIVATE -Wall -Wextra)
            target_link_libraries(psxrun PRIVATE psxgame nfg_psxruntime SDL2::SDL2)
            if(TARGET nocturne_lua54)
                target_link_libraries(psxrun PRIVATE nocturne_lua54)
            endif()
            if(WIN32)
                target_sources(psxrun PRIVATE host/game.rc)
                target_link_options(psxrun PRIVATE -Wl,--stack,16777216)
                target_link_libraries(psxrun PRIVATE shell32 ole32 gdi32 dwmapi windowscodecs uuid winmm ws2_32 mfplat mfreadwrite mfuuid)
                add_custom_command(TARGET psxrun POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:psxrun>)
                set_target_properties(psxrun PROPERTIES WIN32_EXECUTABLE ON)
            endif()

            if(WIN32 AND NOT TARGET nocturne_launcher)
                set(NOCTURNE_LAUNCHER_CORE_SOURCES
                    launcher/launcher_app.cpp
                    launcher/launcher_home.cpp
                    launcher/launcher_gamepad.cpp
                    launcher/launcher_chronicle.cpp
                    launcher/launcher_settings.cpp
                    launcher/launcher_game_settings.cpp
                    launcher/launcher_auto_update.cpp
                    launcher/launcher_special_builds.cpp
                    launcher/launcher_pages.cpp
                    launcher/nfg_memcard_suite.cpp
                    launcher/nfg_memcard_slots.cpp
                    launcher/nfg_memcard_transfer.cpp
                    launcher/launcher_memcard_ui.cpp
                    launcher/launcher_memcard_transfer.cpp
                    launcher/launcher_setup_wizard.cpp
                    launcher/launcher_bugreport.cpp
                    launcher/launcher_credits.cpp
                    launcher/launcher_trophies.cpp
                    launcher/launcher_retroachievements.cpp
                    host/achievements_cache.cpp
                    host/retro_achievements.cpp
                    host/ra_http_win.cpp
                    host/ra_credentials.cpp
                    launcher/launcher_mods.cpp
                    launcher/launcher_extras.cpp
                    launcher/launcher_kdl_subtitles.cpp
                    launcher/launcher_hats.cpp
                    launcher/launcher_library.cpp
                    launcher/launcher_cards.cpp
                    launcher/launcher_card_packs_modal.cpp
                    launcher/nfg_card_packs.cpp
                    launcher/launcher_coop.cpp
                    launcher/launcher_data.cpp
                    launcher/launcher_mods_data.cpp
                    launcher/launcher_library_data.cpp
                    launcher/launcher_audio.cpp
                    host/coop_net.cpp
                    host/coop_session.cpp
                    host/mod_engine.cpp
                    host/mod_runtime.cpp
                    host/ui_draw.cpp
                    launcher/launcher_prompts.cpp)
                add_executable(nocturne_launcher WIN32
                    launcher/main.cpp
                    ${NOCTURNE_LAUNCHER_CORE_SOURCES}
                    launcher/launcher.rc)
                target_include_directories(nocturne_launcher PRIVATE host launcher)
                target_compile_options(nocturne_launcher PRIVATE -Wall -Wextra)
                target_link_options(nocturne_launcher PRIVATE -municode)
                target_link_libraries(nocturne_launcher PRIVATE d2d1 dwrite dwmapi windowscodecs uuid ole32 shell32 comdlg32 winmm gdi32 ws2_32)
                nocturne_link_ra(nocturne_launcher)

                if(NOCTURNE_HAS_TESTS)
                    add_executable(nocturne_launcher_test EXCLUDE_FROM_ALL
                        tests/launcher_test.cpp
                        host/utf8_manifest.rc
                        ${NOCTURNE_LAUNCHER_CORE_SOURCES})
                    target_include_directories(nocturne_launcher_test PRIVATE host launcher)
                    target_compile_options(nocturne_launcher_test PRIVATE -Wall -Wextra)
                    target_link_libraries(nocturne_launcher_test PRIVATE d2d1 dwrite dwmapi windowscodecs uuid ole32 shell32 comdlg32 winmm gdi32 ws2_32)
                    nocturne_link_ra(nocturne_launcher_test)
                    if(TARGET nocturne_lua54)
                        target_link_libraries(nocturne_launcher_test PRIVATE nocturne_lua54)
                    endif()
                endif()
            endif()
        endif()

        # Fast-Update Architecture: standalone PS1 game DLL (games/koudelka/game.dll) with zero nfg_psxruntime/SDL2 linkage.
        add_library(psx_game_dll SHARED ${PSX_UNITS} host/psx_game_dll.cpp)
        target_include_directories(psx_game_dll PRIVATE "${PSX_GENERATED}" "${CMAKE_CURRENT_SOURCE_DIR}/nfg_psxruntime/include")
        target_compile_options(psx_game_dll PRIVATE -Wno-unused-label -Wno-unused-variable)
        set_target_properties(psx_game_dll PROPERTIES PREFIX "" OUTPUT_NAME "game")
    endif()
endif()

# Shared Engine Executables (require ZERO generated game code — ship via GitHub Releases or fast local incremental build):
#   - nocturne_launcher -> Shadow Hearts Nocturne.exe
#   - nfg_ps2           -> engine/nfg_ps2.exe (loads games/<slug>/game.dll for SH1, SH2, SH3)
#   - nfg_psx           -> engine/nfg_psx.exe (loads games/koudelka/game.dll for Koudelka)
if(NOT EMSCRIPTEN)
    if(WIN32)
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_SOURCE_DIR}/third_party/sdl2")
        set(SDL2_NO_MWINDOWS ON)
    endif()
    find_package(SDL2 QUIET)

    if(WIN32 AND NOT TARGET nocturne_launcher)
        set(NOCTURNE_LAUNCHER_CORE_SOURCES
            launcher/launcher_app.cpp
            launcher/launcher_home.cpp
            launcher/launcher_gamepad.cpp
            launcher/launcher_chronicle.cpp
            launcher/launcher_settings.cpp
            launcher/launcher_game_settings.cpp
            launcher/launcher_auto_update.cpp
            launcher/launcher_special_builds.cpp
            launcher/launcher_pages.cpp
            launcher/nfg_memcard_suite.cpp
            launcher/nfg_memcard_slots.cpp
            launcher/nfg_memcard_transfer.cpp
            launcher/launcher_memcard_ui.cpp
            launcher/launcher_memcard_transfer.cpp
            launcher/launcher_setup_wizard.cpp
            launcher/launcher_bugreport.cpp
            launcher/launcher_credits.cpp
            launcher/launcher_trophies.cpp
            launcher/launcher_retroachievements.cpp
            host/achievements_cache.cpp
            host/retro_achievements.cpp
            host/ra_http_win.cpp
            host/ra_credentials.cpp
            launcher/launcher_mods.cpp
            launcher/launcher_extras.cpp
            launcher/launcher_kdl_subtitles.cpp
            launcher/launcher_hats.cpp
            launcher/launcher_library.cpp
            launcher/launcher_cards.cpp
            launcher/launcher_card_packs_modal.cpp
            launcher/nfg_card_packs.cpp
            launcher/launcher_coop.cpp
            launcher/launcher_data.cpp
            launcher/launcher_mods_data.cpp
            launcher/launcher_library_data.cpp
            launcher/launcher_audio.cpp
            host/coop_net.cpp
            host/coop_session.cpp
            host/mod_engine.cpp
            host/mod_runtime.cpp
            host/ui_draw.cpp
            launcher/launcher_prompts.cpp)
        add_executable(nocturne_launcher WIN32
            launcher/main.cpp
            ${NOCTURNE_LAUNCHER_CORE_SOURCES}
            launcher/launcher.rc)
        target_include_directories(nocturne_launcher PRIVATE host launcher)
        target_compile_options(nocturne_launcher PRIVATE -Wall -Wextra)
        target_link_options(nocturne_launcher PRIVATE -municode)
        target_link_libraries(nocturne_launcher PRIVATE d2d1 dwrite dwmapi windowscodecs uuid ole32 shell32 comdlg32 winmm gdi32 ws2_32)
        nocturne_link_ra(nocturne_launcher)

        if(NOCTURNE_HAS_TESTS)
            add_executable(nocturne_launcher_test EXCLUDE_FROM_ALL
                tests/launcher_test.cpp
                host/utf8_manifest.rc
                ${NOCTURNE_LAUNCHER_CORE_SOURCES})
            target_include_directories(nocturne_launcher_test PRIVATE host launcher)
            target_compile_options(nocturne_launcher_test PRIVATE -Wall -Wextra)
            target_link_libraries(nocturne_launcher_test PRIVATE d2d1 dwrite dwmapi windowscodecs uuid ole32 shell32 comdlg32 winmm gdi32 ws2_32)
            nocturne_link_ra(nocturne_launcher_test)
            if(TARGET nocturne_lua54)
                target_link_libraries(nocturne_launcher_test PRIVATE nocturne_lua54)
            endif()
        endif()
    endif()

    if(SDL2_FOUND)
        if(WIN32)
            set(NOCTURNE_FMV_PLAYER_SRC host/fmv_player_win.cpp)
        else()
            set(NOCTURNE_FMV_PLAYER_SRC host/fmv_player_stub.cpp)
        endif()

        add_executable(nfg_ps2
            host/main.cpp
            host/crash.cpp
            host/window.cpp
            host/window_pad_script.cpp
            host/mod_engine.cpp
            host/mod_runtime.cpp
            host/coop_net.cpp
            host/coop_session.cpp
            host/keymap.cpp
            host/quickmenu.cpp
            host/stretch.cpp
            host/stutter_log.cpp
            host/screenshot.cpp
            ${NOCTURNE_RA_SRC}
            host/ui_draw.cpp
            host/debug_hud.cpp
            ${NOCTURNE_FMV_PLAYER_SRC})
        target_compile_definitions(nfg_ps2 PRIVATE PS2_WINDOW PS2_DYNAMIC_GAME_DLL=1)
        target_link_libraries(nfg_ps2 PRIVATE ps2runtime SDL2::SDL2)
        nocturne_link_ra(nfg_ps2)
        if(TARGET nocturne_lua54)
            target_link_libraries(nfg_ps2 PRIVATE nocturne_lua54)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
            target_sources(nfg_ps2 PRIVATE host/profile.cpp)
            target_compile_definitions(nfg_ps2 PRIVATE PS2_PROFILE)
        elseif(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
            target_sources(nfg_ps2 PRIVATE host/profile_win.cpp)
            target_compile_definitions(nfg_ps2 PRIVATE PS2_PROFILE)
            target_link_libraries(nfg_ps2 PRIVATE winmm)
        endif()
        if(WIN32)
            target_sources(nfg_ps2 PRIVATE host/game.rc)
            target_link_options(nfg_ps2 PRIVATE -Wl,--stack,16777216)
            target_link_libraries(nfg_ps2 PRIVATE shell32 ole32 gdi32 dwmapi windowscodecs uuid winmm ws2_32 mfplat mfreadwrite mfuuid)
            set_target_properties(nfg_ps2 PROPERTIES WIN32_EXECUTABLE ON)
        endif()

        add_executable(nfg_psx
            host/psx_main.cpp
            host/psx_host_ui.cpp
            host/psx_photo_freecam.cpp
            host/mod_engine.cpp
            host/mod_runtime.cpp
            host/coop_net.cpp
            host/coop_session.cpp
            host/keymap.cpp
            host/quickmenu.cpp
            host/stretch.cpp
            host/screenshot.cpp
            ${NOCTURNE_RA_SRC}
            host/ui_draw.cpp
            host/debug_hud.cpp
            runtime/src/os.cpp
            runtime/src/png_codec.cpp
            runtime/src/dds_codec.cpp
            ${NOCTURNE_FMV_PLAYER_SRC})
        target_include_directories(nfg_psx PRIVATE host runtime/include runtime/src)
        target_compile_definitions(nfg_psx PRIVATE PSX_DYNAMIC_GAME_DLL=1)
        target_compile_options(nfg_psx PRIVATE -Wall -Wextra)
        target_link_libraries(nfg_psx PRIVATE nfg_psxruntime SDL2::SDL2)
        nocturne_link_ra(nfg_psx)
        if(TARGET nocturne_lua54)
            target_link_libraries(nfg_psx PRIVATE nocturne_lua54)
        endif()
        if(WIN32)
            target_sources(nfg_psx PRIVATE host/game.rc)
            target_link_options(nfg_psx PRIVATE -Wl,--stack,16777216)
            target_link_libraries(nfg_psx PRIVATE shell32 ole32 gdi32 dwmapi windowscodecs uuid winmm ws2_32 mfplat mfreadwrite mfuuid)
            set_target_properties(nfg_psx PROPERTIES WIN32_EXECUTABLE ON)
        endif()
    endif()

    if(NOCTURNE_HAS_TESTS)
        # Mod Engine unit & security tests: ninja mod_engine_test
        add_executable(mod_engine_test EXCLUDE_FROM_ALL tests/mod_engine_test.cpp host/mod_engine.cpp host/mod_runtime.cpp)
        target_include_directories(mod_engine_test PRIVATE host)
        target_compile_options(mod_engine_test PRIVATE -Wall -Wextra)
        if(TARGET nocturne_lua54)
            target_link_libraries(mod_engine_test PRIVATE nocturne_lua54)
        endif()
        if(WIN32)
            target_link_libraries(mod_engine_test PRIVATE winmm)
        endif()

        # Hotkey chord engine & UTF-8 localization tests: ninja nocturne_hotkeys_test nocturne_i18n_test
        add_executable(nocturne_hotkeys_test EXCLUDE_FROM_ALL tests/hotkeys_test.cpp)
        target_include_directories(nocturne_hotkeys_test PRIVATE host)
        target_compile_options(nocturne_hotkeys_test PRIVATE -Wall -Wextra)

        # Stutter log analysis and files (host/stutter_log.*): ninja nocturne_stutter_test
        add_executable(nocturne_stutter_test EXCLUDE_FROM_ALL tests/stutter_log_test.cpp host/stutter_log.cpp)
        target_include_directories(nocturne_stutter_test PRIVATE host)
        target_compile_options(nocturne_stutter_test PRIVATE -Wall -Wextra)

        add_executable(nocturne_i18n_test EXCLUDE_FROM_ALL tests/i18n_test.cpp)
        target_include_directories(nocturne_i18n_test PRIVATE host)
        target_compile_options(nocturne_i18n_test PRIVATE -Wall -Wextra)

        # F10 Full Debug HUD: cached redraws must match direct drawing pixel for pixel: ninja nocturne_debug_hud_test
        add_executable(nocturne_debug_hud_test EXCLUDE_FROM_ALL tests/debug_hud_test.cpp host/debug_hud.cpp host/ui_draw.cpp)
        target_include_directories(nocturne_debug_hud_test PRIVATE host)
        target_compile_options(nocturne_debug_hud_test PRIVATE -Wall -Wextra)
        if(WIN32)
            target_link_libraries(nocturne_debug_hud_test PRIVATE gdi32 ole32 windowscodecs uuid psapi)
        endif()

        # Button Icons: which device a prompt speaks to, and the icons in our own text: ninja nocturne_button_prompts_test
        add_executable(nocturne_button_prompts_test EXCLUDE_FROM_ALL tests/button_prompts_test.cpp host/quickmenu.cpp host/ui_draw.cpp)
        target_include_directories(nocturne_button_prompts_test PRIVATE host runtime/include runtime/src)
        target_compile_options(nocturne_button_prompts_test PRIVATE -Wall -Wextra)
        if(WIN32)
            target_link_libraries(nocturne_button_prompts_test PRIVATE gdi32 ole32 windowscodecs uuid psapi)
        endif()

        # Koudelka subtitles: .srt reading, timing, file lookup, wrapping and drawing: ninja nocturne_subtitles_test
        add_executable(nocturne_subtitles_test EXCLUDE_FROM_ALL tests/kdl_subtitles_test.cpp host/ui_draw.cpp)
        target_include_directories(nocturne_subtitles_test PRIVATE host)
        target_compile_options(nocturne_subtitles_test PRIVATE -Wall -Wextra)
        if(WIN32)
            target_link_libraries(nocturne_subtitles_test PRIVATE gdi32 ole32 windowscodecs uuid)
        endif()

        # RetroAchievements (casual only): disc hash, memory maps, login and unlock against a fake server, saved login,
        # the engine link, the achievement list, its popups and the launcher's metadata-only copy: ninja nocturne_ra_test
        if(TARGET nocturne_rcheevos)
            add_executable(nocturne_ra_test EXCLUDE_FROM_ALL tests/retro_achievements_test.cpp ${NOCTURNE_RA_SRC} host/ui_draw.cpp)
            target_include_directories(nocturne_ra_test PRIVATE host)
            target_compile_options(nocturne_ra_test PRIVATE -Wall -Wextra)
            nocturne_link_ra(nocturne_ra_test)
            if(WIN32)
                target_link_libraries(nocturne_ra_test PRIVATE gdi32 ole32 windowscodecs uuid)
            endif()
        endif()

        enable_testing()
        add_test(NAME ps2thbasetest COMMAND ps2thbasetest)
        add_test(NAME ps2sifcmdtest COMMAND ps2sifcmdtest)
        add_test(NAME ps2savetest COMMAND ps2savetest "${CMAKE_BINARY_DIR}/ps2savetest_tmp")
        add_test(NAME ps2discinputtest COMMAND ps2discinputtest)
        add_test(NAME ps2iopboundstest COMMAND ps2iopboundstest)
        add_test(NAME ps2vuregtest COMMAND ps2vuregtest)
        add_test(NAME ps2queuestresstest COMMAND ps2queuestresstest)
        add_test(NAME ps2vucleanuptest COMMAND ps2vucleanuptest)
        add_test(NAME ps2decodecachetest COMMAND ps2decodecachetest)
        add_test(NAME ps2drawsetuptest COMMAND ps2drawsetuptest)
        add_test(NAME ps2tilelisttest COMMAND ps2tilelisttest)
        add_test(NAME ps2trustedtest COMMAND ps2trustedtest)
        add_test(NAME ps2pacetest COMMAND ps2pacetest)
        add_test(NAME ps2foliagetest COMMAND ps2foliagetest)
        add_test(NAME ps2displaylinestest COMMAND ps2displaylinestest)
        add_test(NAME ps2localcopytest COMMAND ps2localcopytest)
        add_test(NAME ps2hudscissortest COMMAND ps2hudscissortest)
        set_tests_properties(ps2hudscissortest PROPERTIES SKIP_RETURN_CODE 77)
        add_test(NAME nfg_psxgte_test COMMAND nfg_psxgte_test)
        add_test(NAME nfg_psxrecomp_test COMMAND nfg_psxrecomp_test)
        add_test(NAME nfg_psxdisc_test COMMAND nfg_psxdisc_test)
        add_test(NAME nfg_psxgpuspu_test COMMAND nfg_psxgpuspu_test)
        add_test(NAME nfg_psxtexdump_test COMMAND nfg_psxtexdump_test)
        add_test(NAME nfg_coop_test COMMAND nfg_coop_test)
        add_test(NAME nocturne_widescreen_test COMMAND nocturne_widescreen_test)
        add_test(NAME mod_engine_test COMMAND mod_engine_test)
        add_test(NAME nocturne_hotkeys_test COMMAND nocturne_hotkeys_test)
        add_test(NAME nocturne_stutter_test COMMAND nocturne_stutter_test)
        add_test(NAME nocturne_i18n_test COMMAND nocturne_i18n_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        add_test(NAME nocturne_debug_hud_test COMMAND nocturne_debug_hud_test)
        add_test(NAME nocturne_subtitles_test COMMAND nocturne_subtitles_test)
        add_test(NAME nocturne_button_prompts_test COMMAND nocturne_button_prompts_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        add_test(NAME nocturne_gamedll_test COMMAND nocturne_gamedll_test)
        if(TARGET nocturne_ra_test)
            add_test(NAME nocturne_ra_test COMMAND nocturne_ra_test)
        endif()
        if(WIN32 AND TARGET nocturne_launcher_test)
            add_test(NAME nocturne_launcher_test COMMAND nocturne_launcher_test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        endif()
        add_executable(nfg_memcard_test EXCLUDE_FROM_ALL
            tests/memcard_suite_test.cpp
            launcher/nfg_memcard_suite.cpp
            launcher/nfg_memcard_slots.cpp
            launcher/nfg_memcard_transfer.cpp)
        target_include_directories(nfg_memcard_test PRIVATE launcher)
        target_compile_options(nfg_memcard_test PRIVATE -Wall -Wextra)
        if(WIN32)
            target_link_libraries(nfg_memcard_test PRIVATE shell32)
        endif()
        add_test(NAME nfg_memcard_test COMMAND nfg_memcard_test)

        add_executable(nfg_hwgs_test EXCLUDE_FROM_ALL
            tests/nfg_hwgs_test.cpp
            runtime/src/gs/gpu/nfg_hwgs.cpp
            runtime/src/gs/gpu/nfg_hwgs_prof.cpp
            runtime/src/gs/gpu/nfg_hwgs_census.cpp
            runtime/src/gs/gpu/nfg_hwgs_depth.cpp
            runtime/src/gs/gpu/native_scale.cpp
            runtime/src/os.cpp)
        target_include_directories(nfg_hwgs_test PRIVATE runtime/src/gs/gpu runtime/include)
        target_compile_options(nfg_hwgs_test PRIVATE -Wall -Wextra)
        add_test(NAME nfg_hwgs_test COMMAND nfg_hwgs_test)
    endif()

    # Enable ThinLTO on core runtime & engine targets only (keeps ps2_game_dll / psx_game_dll fast & low-RAM to link)
    foreach(_lto_tgt ps2runtime nfg_psxruntime nfg_ps2 nfg_psx psxrun nocturne_launcher)
        nocturne_enable_thin_lto(${_lto_tgt})
    endforeach()
endif()

# NFG TexConv: Native multi-threaded PCSX2 (.dds/.png) -> Nocturne HD Texture Pack Converter
if(NOT EMSCRIPTEN AND EXISTS "${CMAKE_SOURCE_DIR}/tools/nfg_texconv.cpp")
    add_executable(nfg_texconv
        tools/nfg_texconv.cpp
        runtime/src/dds_codec.cpp
        runtime/src/png_codec.cpp
        runtime/src/os.cpp)
    target_include_directories(nfg_texconv PRIVATE runtime/include runtime/src)
    target_compile_options(nfg_texconv PRIVATE -Wall -Wextra)
endif()

# AI Player bridge: a native plugin (API v2) for tools/ai_player. The build lays it out as an installed mod under
# build/ai_player_game/mods/NFG-AIPlayer/, which the test loads and `python -m ai_player install` copies from.
if(WIN32 AND NOT EMSCRIPTEN AND EXISTS "${CMAKE_SOURCE_DIR}/tools/ai_player/bridge/ai_bridge.cpp")
    set(NOCTURNE_AI_MOD_DIR "${CMAKE_BINARY_DIR}/ai_player_game/mods/NFG-AIPlayer")
    add_library(nocturne_ai_bridge SHARED tools/ai_player/bridge/ai_bridge.cpp)
    target_compile_options(nocturne_ai_bridge PRIVATE -Wall -Wextra)
    target_link_libraries(nocturne_ai_bridge PRIVATE ws2_32)
    set_target_properties(nocturne_ai_bridge PROPERTIES PREFIX "" OUTPUT_NAME ai_bridge
        RUNTIME_OUTPUT_DIRECTORY "${NOCTURNE_AI_MOD_DIR}/plugins"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${NOCTURNE_AI_MOD_DIR}/plugins")
    configure_file(tools/ai_player/mod/mod.json "${NOCTURNE_AI_MOD_DIR}/mod.json" COPYONLY)
    if(NOCTURNE_HAS_TESTS)
        # Loads the real plugin through the mod engine and talks to it over the socket: ninja nocturne_ai_bridge_test
        add_executable(nocturne_ai_bridge_test EXCLUDE_FROM_ALL tests/ai_bridge_test.cpp host/mod_engine.cpp host/mod_runtime.cpp)
        target_include_directories(nocturne_ai_bridge_test PRIVATE host)
        target_compile_options(nocturne_ai_bridge_test PRIVATE -Wall -Wextra)
        target_compile_definitions(nocturne_ai_bridge_test PRIVATE NOCTURNE_AI_GAME_DIR="${CMAKE_BINARY_DIR}/ai_player_game")
        target_link_libraries(nocturne_ai_bridge_test PRIVATE ws2_32 winmm)
        if(TARGET nocturne_lua54)
            target_link_libraries(nocturne_ai_bridge_test PRIVATE nocturne_lua54)
        endif()
        add_dependencies(nocturne_ai_bridge_test nocturne_ai_bridge)
        add_test(NAME nocturne_ai_bridge_test COMMAND nocturne_ai_bridge_test)
    endif()
endif()

# NFG TurnSync: Disc-free Turn-Authority Co-op unit & loopback UDP integration test: ninja nfg_coop_test
if(NOT EMSCRIPTEN AND NOCTURNE_HAS_TESTS)
    add_executable(nfg_coop_test EXCLUDE_FROM_ALL
        tests/coop_test.cpp
        host/coop_net.cpp
        host/coop_session.cpp)
    target_include_directories(nfg_coop_test PRIVATE host)
    target_compile_options(nfg_coop_test PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(nfg_coop_test PRIVATE ws2_32)
    endif()

    add_executable(nocturne_gamedll_test EXCLUDE_FROM_ALL tests/game_dll_test.cpp)
    target_include_directories(nocturne_gamedll_test PRIVATE host runtime/include nfg_psxruntime/include)
    target_compile_options(nocturne_gamedll_test PRIVATE -Wall -Wextra)

    add_executable(nocturne_widescreen_test EXCLUDE_FROM_ALL tests/widescreen_test.cpp)
    target_include_directories(nocturne_widescreen_test PRIVATE runtime/include)
    target_compile_options(nocturne_widescreen_test PRIVATE -Wall -Wextra)
    target_link_libraries(nocturne_widescreen_test PRIVATE ps2runtime)
    if(WIN32)
        target_link_libraries(nocturne_widescreen_test PRIVATE synchronization)
    endif()
endif()


# Link the build stamp (see nocturne_build_stamp above) into every executable. Libraries and game modules stay out:
# game.dll must not change when only the commit does.
get_property(_nocturne_all_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_nocturne_t IN LISTS _nocturne_all_targets)
    get_target_property(_nocturne_type ${_nocturne_t} TYPE)
    if(_nocturne_type STREQUAL "EXECUTABLE")
        target_sources(${_nocturne_t} PRIVATE "${NOCTURNE_STAMP_CPP}")
        add_dependencies(${_nocturne_t} nocturne_build_stamp)
    endif()
endforeach()
