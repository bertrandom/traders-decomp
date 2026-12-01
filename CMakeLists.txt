# =============================================================================
# Traders: The Intergalactic Trading Game (1992, Linel) - static recompilation
#
# Built with the pcrecomp toolchain (https://github.com/sp00nznet/pcrecomp).
# T.EXE (Turbo C++ 1990, 16-bit DOS MZ) is lifted to C by tools/lift_traders.py
# into src/recomp/gen/, which runs on pcrecomp's recomp16 runtime + SDL2.
#
#   python3 tools/analyze_traders.py && python3 tools/lift_traders.py
#   cmake -B build && cmake --build build -j
#   ./build/traders            (run from the repo root; game files in original/Traders)
# =============================================================================
cmake_minimum_required(VERSION 3.20)
project(Traders VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
find_package(SDL2 REQUIRED)

file(GLOB GENERATED_SOURCES CONFIGURE_DEPENDS "src/recomp/gen/recomp_*.c")
# FXDRIVER.EXE, the resident music driver: TRAD_TARGET=fx python3 tools/lift_traders.py
file(GLOB GENERATED_FX_SOURCES CONFIGURE_DEPENDS "src/recomp/gen_fx/recomp_*.c")
# SHOWFILM.EXE, the intro film T.EXE EXECs: python3 tools/lift_showfilm.py
file(GLOB GENERATED_SF_SOURCES CONFIGURE_DEPENDS "src/recomp/gen_sf/recomp_*.c")
if(NOT GENERATED_SOURCES)
    message(FATAL_ERROR "No lifted sources: run tools/analyze_traders.py and tools/lift_traders.py first")
endif()

set(RUNTIME_SOURCES
    src/host/main.c
    src/host/options.c
    src/host/gamefont.c
    src/host/dos_host.c
    src/host/crt_native.c
    src/host/sf_native.c
    src/host/vga.c
    src/host/opl2.c
    src/host/audio.c
    src/recomp/cpu.c
    src/recomp/dos_compat.c
    src/recomp/hal/input.c
    src/recomp/hal/timer.c
    src/recomp/hal/video.c
    src/recomp/platform/sdl_platform.c
)

add_executable(traders ${RUNTIME_SOURCES} ${GENERATED_SOURCES} ${GENERATED_FX_SOURCES} ${GENERATED_SF_SOURCES})
target_include_directories(traders PRIVATE src src/recomp src/recomp/gen)
target_compile_definitions(traders PRIVATE RECOMP_IRQ RECOMP_MEM_HOOK)
# TRAD_SPCHECK=1 python3 tools/lift_traders.py, then -DTRAD_SPCHECK=ON: every
# lifted call audits its SP/BP delta and keeps a live call stack for the watchdog.
option(TRAD_SPCHECK "Build the SP-audit / call-stack variant of the lift" OFF)
if(TRAD_SPCHECK)
    target_compile_definitions(traders PRIVATE TRAD_SPCHECK)
    target_sources(traders PRIVATE src/recomp/gen/recomp_wrap.c)
endif()
target_link_libraries(traders PRIVATE SDL2::SDL2)
# -DTRAD_NATIVE_CHECK=ON: the routines crt_native.c runs natively (the PP
# decrunch, the huge memcpy) also run lifted on a copy of the machine at every
# call, and must agree (tools/native_check/lifted.c)
option(TRAD_NATIVE_CHECK "Check the native routines against their lifted bodies" OFF)
if(TRAD_NATIVE_CHECK)
    target_compile_definitions(traders PRIVATE TRAD_NATIVE_CHECK)
    target_sources(traders PRIVATE tools/native_check/lifted.c)
endif()

if(NOT MSVC)
    # The lifted code is mechanical: silence the benign noise, and keep it
    # unoptimised (minutes instead of tens of minutes; see pcrecomp_gen.cmake).
    target_compile_options(traders PRIVATE -w)
    set_source_files_properties(${GENERATED_SOURCES} ${GENERATED_FX_SOURCES} ${GENERATED_SF_SOURCES} PROPERTIES COMPILE_OPTIONS "-O0")
    if(APPLE)
        target_link_options(traders PRIVATE -Wl,-stack_size,0x4000000)
    else()
        target_link_options(traders PRIVATE -Wl,-z,stacksize=67108864)
    endif()
endif()
