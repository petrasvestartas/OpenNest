# nest_physics — 2D irregular nesting solver (physics/overlap-relaxation, sparrow-style).
# Header-only solver (geometry/*.hpp + solver/*.hpp); the C-API translation unit pulls it all in and
# exports a small cdecl C interface (see nest_physics_capi.h) that the OpenNest plugin P/Invokes.
#
# Build the shared library (the only thing the plugin needs):
#     cmake -S . -B build -A x64
#     cmake --build build --config Release
#   -> build/Release/nest_physics.dll   (Windows)   |   build/libnest_physics.dylib -> nest_physics.dylib (Unix)
#
# Portable: only the C++ standard library + threads (no Boost / Eigen / CGAL).
#
# SELF-CONTAINED by default: MSVC static-links the CRT (/MT); MinGW/GCC static-links libgcc/libstdc++/
# libwinpthread (GNU block below) so the produced DLL imports ONLY OS libraries (KERNEL32 + msvcrt) and loads
# in Rhino with nothing to ship alongside. Verify: objdump -p nest_physics.dll | grep "DLL Name".
# Canonical MinGW dev one-liner (matches what CMake produces):
#   g++ -std=c++20 -O3 -march=native -ffp-contract=off -pthread -fopenmp-simd \
#       -static -static-libgcc -static-libstdc++ -shared -o nest_physics.dll nest_physics_capi.cpp
cmake_minimum_required(VERSION 3.15)
cmake_policy(SET CMP0091 NEW)                 # make CMAKE_MSVC_RUNTIME_LIBRARY authoritative
project(nest_physics LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # /MT — static MSVC CRT (no vc-runtime DLLs)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_library(nest_physics SHARED nest_physics_capi.cpp)
target_include_directories(nest_physics PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# unit_scale.h: the one rule of all engines for jobs drawn in metres or inches (header only)
target_include_directories(nest_physics PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../opennest_core)
# Emit exactly `nest_physics.dll` / `nest_physics.dylib` (no "lib" prefix) to match the P/Invoke name.
set_target_properties(nest_physics PROPERTIES PREFIX "" OUTPUT_NAME "nest_physics")

# Optimization matches the original build (-O3, NO fast-math, to keep iteration-count results reproducible).
if(MSVC)
    target_compile_options(nest_physics PRIVATE /O2)
else()
    target_compile_options(nest_physics PRIVATE -O3)
    find_package(Threads REQUIRED)
    target_link_libraries(nest_physics PRIVATE Threads::Threads)
endif()

# Self-contain GCC/MinGW builds on Windows: bake libgcc/libstdc++/libwinpthread into the DLL so it imports only
# OS libraries and loads in Rhino with no runtime DLLs to ship. (This is what tonight's bug needed.)
if(MINGW OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND WIN32))
    target_link_options(nest_physics PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Optional Rhino-free regression harness for the SHIPPED C ABI (bench/np_bench.cpp). It P/Invokes the DLL
# the same way the Grasshopper component does and reassembles world placements host-side, so it catches
# host-visible defects the solver's internal checks cannot see — e.g. parts reported on a sheet they don't
# fit. Off by default; it links nothing (the DLL is loaded at runtime by path).
#
# Turning it ON also compiles the DEFECT-INJECTION SEAMS (NP_TEST_POKE / NP_TEST_SHIFT) into the library,
# because the only way to regression-test the quality GATE through the real shipped ABI is to hand it a
# broken layout. Those seams make the library emit provably interpenetrating / out-of-sheet geometry on
# demand, so a build meant for Rhino must NOT enable this option — the plain
#     cmake -S . -B build -A x64 && cmake --build build --config Release
# release build leaves NP_TEST_SEAMS undefined and the seams do not exist in the binary at all.
option(NEST_PHYSICS_BUILD_BENCH "Build the np_bench C-ABI regression harness (also arms the DLL's defect-injection seams — NOT for release)" OFF)
if(NEST_PHYSICS_BUILD_BENCH)
    target_compile_definitions(nest_physics PRIVATE NP_TEST_SEAMS)
    add_executable(np_bench bench/np_bench.cpp)
    set_target_properties(np_bench PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(MSVC)
        target_compile_options(np_bench PRIVATE /O2)
    else()
        target_compile_options(np_bench PRIVATE -O2)
        find_package(Threads REQUIRED)
        target_link_libraries(np_bench PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    endif()
    set(NEST_PHYSICS_BUILD_TESTS ON)
    # Profiling and bit-identity harness (bench/np_prof.cpp); NP_COUNTERS adds the operation counters.
    add_executable(np_prof bench/np_prof.cpp)
    target_include_directories(np_prof PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../opennest_core)
    target_compile_definitions(np_prof PRIVATE NP_COUNTERS)
    if(NOT MSVC)
        target_link_libraries(np_prof PRIVATE Threads::Threads)
    endif()
endif()

# The two header-only test programs (tools/run_tests.py runs them). They do not touch the library: no test seams.
option(NEST_PHYSICS_BUILD_TESTS "Build np_geom_test and np_speed_equiv_test" OFF)
if(NEST_PHYSICS_BUILD_TESTS)
    # Geometry, loss, contact skin, threads: exit code 0 = passed.
    add_executable(np_geom_test bench/np_geom_test.cpp)
    # Speed short cuts against the plain code they replace (randomised), exit code 0 = all equal.
    add_executable(np_speed_equiv_test bench/np_speed_equiv_test.cpp)
    foreach(test np_geom_test np_speed_equiv_test)
        target_include_directories(${test} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../opennest_core)
        if(MSVC)
            target_compile_options(${test} PRIVATE /O2)
        else()
            target_compile_options(${test} PRIVATE -O2)
            find_package(Threads REQUIRED)
            target_link_libraries(${test} PRIVATE Threads::Threads)
        endif()
    endforeach()
endif()

# Optional standalone CLI (the original `g++ nest_physics.cpp -o nest_physics`); off by default.
option(NEST_PHYSICS_BUILD_CLI "Build the nest_physics command-line tool" OFF)
if(NEST_PHYSICS_BUILD_CLI)
    add_executable(nest_physics_cli nest_physics.cpp)
    target_include_directories(nest_physics_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(nest_physics_cli PROPERTIES OUTPUT_NAME "nest_physics")
    if(NOT MSVC)
        find_package(Threads REQUIRED)
        target_link_libraries(nest_physics_cli PRIVATE Threads::Threads)
        # Research-CLI-only flags (NOT the shipped DLL — -march=native would crash older CPUs):
        # AVX2 vectorizes the pole-pair sqrt loop (~5%, bit-identical packing); -ffp-contract=off
        # keeps FMA off so results match the DLL; -fopenmp-simd arms the omp simd pragmas.
        target_compile_options(nest_physics_cli PRIVATE -march=native -ffp-contract=off -fopenmp-simd)
    endif()
    if(MINGW OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND WIN32))
        target_link_options(nest_physics_cli PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
