cmake_minimum_required(VERSION 3.20)
project(nfp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Position-independent code so the static libs (Clipper2, nest_lib) link into the shared nfp_nest
# library on Linux (ld: "final link failed: bad value" otherwise). No-op on MSVC; harmless on macOS.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# GCC on Linux shares inline variables between all libraries of a process: two versions of the engine in one program, as in the
# tests against an older version, then wrote into each other's state and crashed.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT WIN32)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-gnu-unique>)
endif()

# Static-link the MSVC runtime across ALL targets so nfp_nest.dll is self-contained
# (the Rhino/.gha host then needs no extra VC++ redistributable). CMP0091 (NEW by
# default on CMake >= 3.15) makes this property authoritative.
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# --- External dependencies ---

# Clipper2 (vendored in-tree)
set(CLIPPER2_SOURCES
    ../third_party/clipper2/clipper.engine.cpp
    ../third_party/clipper2/clipper.offset.cpp
    ../third_party/clipper2/clipper.rectclip.cpp
)
add_library(Clipper2 STATIC ${CLIPPER2_SOURCES})
target_include_directories(Clipper2 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)

# --- Source files (the core nesting library) ---
set(NEST_SOURCES
    Point.h
    NestConfig.h
    HelperTypes.h
    NFP.h
    GeometryUtil.h
    GeometryUtil.cpp
    Simplify.h
    D3.h
    ClipperUtil.h
    ConvexDecomp.h
    OuterSimplify.h
    EngineTurn.h
    NfpWorker.h
    NfpWorker.cpp
    Random.h
    GeneticAlgorithm.h
    GeneticAlgorithm.cpp
    NestingEngine.h
    NestingEngine.cpp
    NestingContext.h
    NestingContext.cpp
)

# --- Nest static library ---
set(ON_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../core")
set(ON_CORE_RINGS ${ON_CORE_DIR}/clearance.cpp ${ON_CORE_DIR}/ring_math.cpp)   # the engine uses these itself
add_library(nest_lib STATIC ${NEST_SOURCES} ${ON_CORE_RINGS})
target_include_directories(nest_lib
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE
        ${ON_CORE_DIR}
)
target_link_libraries(nest_lib PUBLIC Clipper2)

# MSVC needs _USE_MATH_DEFINES for M_PI
if(MSVC)
    target_compile_definitions(nest_lib PUBLIC _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)   # getenv is standard C
    target_compile_options(nest_lib PRIVATE /W3 /wd4244 /wd4267 /wd4305)
else()
    target_compile_options(nest_lib PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# --- Shared C-API DLL (nfp_nest.dll) bound to C# via P/Invoke ---
# This is the only product the OpenNest plugin needs from this project.
# It also carries the OpenNest core (../core, on_* functions): geometry and layout helpers shared by
# every interface. Contraction is off there so results match .NET's double arithmetic on every CPU.
set(ON_CORE_SOURCES
    ${ON_CORE_DIR}/on_core_capi.cpp
    ${ON_CORE_DIR}/box_packing.cpp
    ${ON_CORE_DIR}/check_cuts.cpp
    ${ON_CORE_DIR}/cut_lines.cpp
    ${ON_CORE_DIR}/inscribed_circle.cpp
    ${ON_CORE_DIR}/engines.cpp
    ${ON_CORE_DIR}/nest_job.cpp
    ${ON_CORE_DIR}/nest_solve.cpp
    ${ON_CORE_DIR}/nest_kerf.cpp
    ${ON_CORE_DIR}/nest_grain.cpp
    ${ON_CORE_DIR}/kerf.cpp
    ${ON_CORE_DIR}/nest_report.cpp
    ${ON_CORE_DIR}/plates.cpp
    ${ON_CORE_DIR}/mesh_faces.cpp
    ${ON_CORE_DIR}/mesh_file.cpp
    ${ON_CORE_DIR}/polygon_file.cpp
    ${ON_CORE_DIR}/drawing.cpp
    ${ON_CORE_DIR}/oriented_box.cpp
    ${ON_CORE_DIR}/outline_simplify.cpp
    ${ON_CORE_DIR}/part_labels.cpp
    ${ON_CORE_DIR}/quick_hull3.cpp
    ${ON_CORE_DIR}/sheet_layout.cpp
    ${ON_CORE_DIR}/sheet_groups.cpp
    ${ON_CORE_DIR}/full_sheets.cpp
    ${ON_CORE_DIR}/fewer_sheets.cpp
    ${ON_CORE_DIR}/constructive_fill.cpp
    ${ON_CORE_DIR}/pack_together.cpp
    ${ON_CORE_DIR}/tidy_layout.cpp
    ${ON_CORE_DIR}/tool_path.cpp
    ${ON_CORE_DIR}/nurbs_surface.cpp
    ${ON_CORE_DIR}/surface_develop.cpp
    ${ON_CORE_DIR}/unroll.cpp
)
if(NOT MSVC)
    set_source_files_properties(${ON_CORE_SOURCES} ${ON_CORE_RINGS} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-ffp-contract=off")
endif()
add_library(nfp_nest SHARED capi/nfp_nest_capi.h capi/nfp_nest_capi.cpp ${ON_CORE_SOURCES})
target_link_libraries(nfp_nest PRIVATE nest_lib ${CMAKE_DL_LIBS})    # engines.cpp opens the other two
target_include_directories(nfp_nest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# Emit exactly nfp_nest.dll / nfp_nest.dylib (no "lib" prefix on macOS) to match the P/Invoke name.
set_target_properties(nfp_nest PROPERTIES PREFIX "")
if(MSVC)
    target_compile_definitions(nfp_nest PRIVATE _USE_MATH_DEFINES)
    target_compile_options(nfp_nest PRIVATE /W3 /wd4244 /wd4267 /wd4305)
endif()
# Self-contain GCC/MinGW builds on Windows: bake libgcc/libstdc++/libwinpthread into the DLL so it imports
# only OS libraries and loads in Rhino with no runtime DLLs to ship.
if(MINGW OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND WIN32))
    target_link_options(nfp_nest PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# --- nfp_bench research CLI (off by default; not shipped) ---
# Compiles the C-API directly into the exe so the bench exercises the exact
# entry path (toConfig, modes 0/1/2, snapshot plumbing) without DLL friction.
option(NFP_BUILD_BENCH "Build the nfp_bench research CLI" OFF)
if(NFP_BUILD_BENCH)
    add_executable(nfp_bench bench/nfp_bench.cpp capi/nfp_nest_capi.cpp ${ON_CORE_DIR}/tidy_layout.cpp)
    target_link_libraries(nfp_bench PRIVATE nest_lib)
    target_include_directories(nfp_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/bench)
    if(MSVC)
        target_compile_definitions(nfp_bench PRIVATE _USE_MATH_DEFINES)
        target_compile_options(nfp_bench PRIVATE /W3 /wd4244 /wd4267 /wd4305)
    endif()
endif()

# --- nfp_tests regression tests (off by default; not shipped) ---
option(NFP_BUILD_TESTS "Build the nfp_tests regression tests" OFF)
if(NFP_BUILD_TESTS)
    enable_testing()
    add_executable(nfp_tests tests/nfp_tests.cpp capi/nfp_nest_capi.cpp ${ON_CORE_DIR}/tidy_layout.cpp)
    target_link_libraries(nfp_tests PRIVATE nest_lib)
    target_include_directories(nfp_tests PRIVATE ${CMAKE_SOURCE_DIR})
    if(MSVC)
        target_compile_definitions(nfp_tests PRIVATE _USE_MATH_DEFINES)
        target_compile_options(nfp_tests PRIVATE /W3 /wd4244 /wd4267 /wd4305)
    endif()
    add_executable(tool_path_run ${ON_CORE_DIR}/tests/tool_path_run.cpp ${ON_CORE_DIR}/tool_path.cpp ${ON_CORE_DIR}/tool_room.cpp)
    target_link_libraries(tool_path_run PRIVATE Clipper2)
    target_include_directories(tool_path_run PRIVATE ${ON_CORE_DIR})
    # Every part of the C API compiled alone: none may depend on what was included before it (capi/solve.h).
    set(NFP_CAPI_PARTS capi/search.inc capi/stage_holes.inc capi/stage_tidy.inc capi/stage_exact_fit.inc
        capi/stage_thin_outlines.inc capi/stage_blocks.inc capi/stage_simplified_search.inc)
    set_source_files_properties(${NFP_CAPI_PARTS} PROPERTIES LANGUAGE CXX)
    add_library(nfp_capi_parts OBJECT ${NFP_CAPI_PARTS})
    target_include_directories(nfp_capi_parts PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/../third_party)
    if(MSVC)
        target_compile_definitions(nfp_capi_parts PRIVATE _USE_MATH_DEFINES)
        target_compile_options(nfp_capi_parts PRIVATE /W3 /wd4244 /wd4267 /wd4305)
    endif()
    file(STRINGS tests/nfp_tests.cpp NFP_TEST_LINES REGEX "^    \\{\"[a-z0-9_]+\", test_")
    foreach(line ${NFP_TEST_LINES})
        string(REGEX REPLACE "^    \\{\"([a-z0-9_]+)\".*" "\\1" NFP_TEST_NAME "${line}")
        add_test(NAME ${NFP_TEST_NAME} COMMAND nfp_tests ${NFP_TEST_NAME})
    endforeach()
endif()
