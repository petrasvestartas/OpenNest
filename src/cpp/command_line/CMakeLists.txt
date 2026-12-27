# opennest_job — headless OpenNest worker: one JSON job in, one JSON result out (see FORMAT.md).
# Compiles the nest_physics C ABI (../collision/nest_physics_capi.cpp) straight into the executable,
# so no shared library has to be shipped next to it.
#
#   Linux / macOS:  cmake -S src/cpp/command_line -B build/opennest_job -DCMAKE_BUILD_TYPE=Release
#                   cmake --build build/opennest_job -j
#   Windows (MSVC): cmake -S src/cpp/command_line -B build/opennest_job -A x64
#                   cmake --build build/opennest_job --config Release
cmake_minimum_required(VERSION 3.16)
cmake_policy(SET CMP0091 NEW)
project(opennest_job LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(OPENNEST_JOB_VERSION "0.1.0" CACHE STRING "Version stamp reported by opennest_job --version")
set(NEST_PHYSICS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../collision)
# Clipper2 (Boost licence) in third_party; used for the spacing / margin offsets.
set(CLIPPER2_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)
set(CLIPPER2_SOURCES ${CLIPPER2_ROOT}/clipper2/clipper.engine.cpp ${CLIPPER2_ROOT}/clipper2/clipper.offset.cpp
                     ${CLIPPER2_ROOT}/clipper2/clipper.rectclip.cpp)
# The outline that keeps the spacing around a part, shared with the plug-ins.
set(ON_CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../core)
# The job API of the core with the NFP engine behind it: on_nest_exact_fit (parts that fill a sheet exactly).
set(NFP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../nfp)
set(ON_CORE_SOURCES ${ON_CORE_DIR}/clearance.cpp ${ON_CORE_DIR}/ring_math.cpp ${ON_CORE_DIR}/on_core_capi.cpp
    ${ON_CORE_DIR}/box_packing.cpp ${ON_CORE_DIR}/check_cuts.cpp ${ON_CORE_DIR}/tool_path.cpp ${ON_CORE_DIR}/cut_lines.cpp ${ON_CORE_DIR}/inscribed_circle.cpp ${ON_CORE_DIR}/nest_job.cpp
    ${ON_CORE_DIR}/engines.cpp ${ON_CORE_DIR}/nest_solve.cpp ${ON_CORE_DIR}/nest_kerf.cpp ${ON_CORE_DIR}/nest_grain.cpp ${ON_CORE_DIR}/kerf.cpp ${ON_CORE_DIR}/nest_report.cpp ${ON_CORE_DIR}/plates.cpp ${ON_CORE_DIR}/oriented_box.cpp ${ON_CORE_DIR}/outline_simplify.cpp
    ${ON_CORE_DIR}/part_labels.cpp ${ON_CORE_DIR}/quick_hull3.cpp ${ON_CORE_DIR}/sheet_layout.cpp ${ON_CORE_DIR}/tidy_layout.cpp
    ${ON_CORE_DIR}/sheet_groups.cpp ${ON_CORE_DIR}/full_sheets.cpp ${ON_CORE_DIR}/constructive_fill.cpp ${ON_CORE_DIR}/pack_together.cpp ${ON_CORE_DIR}/fewer_sheets.cpp
    ${ON_CORE_DIR}/nurbs_surface.cpp ${ON_CORE_DIR}/surface_develop.cpp ${ON_CORE_DIR}/unroll.cpp
    ${ON_CORE_DIR}/mesh_faces.cpp ${ON_CORE_DIR}/mesh_file.cpp ${ON_CORE_DIR}/polygon_file.cpp
    ${ON_CORE_DIR}/drawing.cpp)
set(NFP_SOURCES ${NFP_DIR}/capi/nfp_nest_capi.cpp ${NFP_DIR}/GeometryUtil.cpp
    ${NFP_DIR}/NfpWorker.cpp ${NFP_DIR}/GeneticAlgorithm.cpp ${NFP_DIR}/NestingEngine.cpp ${NFP_DIR}/NestingContext.cpp)

# Fully static Linux binary (runs in a scratch/distroless container, no libstdc++ version coupling).
option(OPENNEST_JOB_STATIC "Link opennest_job statically (GCC/Clang)" OFF)

add_executable(opennest_job opennest_job.cpp ${NEST_PHYSICS_DIR}/nest_physics_capi.cpp ${CLIPPER2_SOURCES} ${ON_CORE_SOURCES} ${NFP_SOURCES})
target_include_directories(opennest_job PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${NEST_PHYSICS_DIR} ${CLIPPER2_ROOT} ${NFP_DIR} ${ON_CORE_DIR})
target_compile_definitions(opennest_job PRIVATE OPENNEST_JOB_VERSION="${OPENNEST_JOB_VERSION}" ON_LINKED_ENGINES)

# Same optimisation as the shipped DLL: -O3 / /O2, NO fast-math and NO -march=native, so a binary built on
# one machine runs on any x86-64 server and iteration-count results stay reproducible.
if(MSVC)
    target_compile_options(opennest_job PRIVATE /O2 /utf-8)
    target_compile_definitions(opennest_job PRIVATE _USE_MATH_DEFINES)
else()
    set_source_files_properties(${ON_CORE_SOURCES} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")   # as in nfp_nest
    target_compile_options(opennest_job PRIVATE -O3)
    find_package(Threads REQUIRED)
    target_link_libraries(opennest_job PRIVATE Threads::Threads)
    if(OPENNEST_JOB_STATIC)
        target_link_options(opennest_job PRIVATE -static)
    endif()
endif()
if(MINGW OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND WIN32))
    target_link_options(opennest_job PRIVATE -static -static-libgcc -static-libstdc++)
endif()
