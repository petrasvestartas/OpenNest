cmake_minimum_required(VERSION 3.20)
project(opennest_files LANGUAGES CXX)

# Everything goes into one folder: nfp_nest looks for the two other engines next to itself.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)      # without it GCC and Clang build the solvers many times slower
endif()

# The solvers hold their C++ runtime. uv_atlas shares Clipper2 with them, so all have to use the same one.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# --- the three solvers of OpenNest, from the sources in this repository ---
set(BUILD_TESTING OFF CACHE BOOL "The tests of the solvers" FORCE)
get_filename_component(REPOSITORY ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
add_subdirectory(${REPOSITORY}/src/cpp/nfp nfp_nest EXCLUDE_FROM_ALL)
add_subdirectory(${REPOSITORY}/src/cpp/collision nest_physics EXCLUDE_FROM_ALL)
add_subdirectory(${REPOSITORY}/src/cpp/constructive nest_constructive EXCLUDE_FROM_ALL)

# --- what the programs share ---
find_package(Threads REQUIRED)
add_library(shared STATIC
    readers/curves.cpp readers/drawing.cpp readers/dxf_entities.cpp readers/job.cpp
    readers/read_dxf.cpp readers/read_json.cpp readers/read_obj.cpp readers/read_svg.cpp
    readers/svg_numbers.cpp readers/svg_path.cpp readers/svg_tags.cpp
    shared/arguments.cpp shared/check.cpp shared/files.cpp shared/measure.cpp shared/numbers.cpp
    shared/picture.cpp shared/report.cpp)
target_compile_features(shared PUBLIC cxx_std_17)
target_include_directories(shared PUBLIC readers shared ${REPOSITORY}/src/cpp/core)
target_include_directories(shared SYSTEM PUBLIC ${REPOSITORY}/src/api/cpp)            # opennest.hpp
target_link_libraries(shared PUBLIC nfp_nest Threads::Threads ${CMAKE_DL_LIBS})
add_dependencies(shared nest_physics nest_constructive)
if(MSVC)
    target_compile_options(shared PUBLIC /W4)
    # windows.h, which opennest.hpp includes, has macros "min" and "max" and a function "Polygon"
    target_compile_definitions(shared PUBLIC NOMINMAX NOGDI)
else()
    target_compile_options(shared PUBLIC -Wall -Wextra)
endif()

# the smallest program, shown in the README of the repository
add_executable(hello ../hello/hello.cpp)
target_link_libraries(hello PRIVATE shared)

add_executable(from_memory from_memory.cpp)
target_link_libraries(from_memory PRIVATE shared)
add_executable(from_file from_file.cpp)
target_link_libraries(from_file PRIVATE shared)

add_subdirectory(${REPOSITORY}/src/cpp/packing_3d nest_spectral EXCLUDE_FROM_ALL)
add_executable(pack_3d pack_3d.cpp)
target_compile_features(pack_3d PRIVATE cxx_std_17)
target_include_directories(pack_3d PRIVATE ${REPOSITORY}/src/cpp/packing_3d)
target_link_libraries(pack_3d PRIVATE nest_spectral)

# --- uv_atlas: needs one header, tinyobjloader (MIT), which is downloaded once ---
option(OPENNEST_UV_ATLAS "Build uv_atlas. OFF: nothing is downloaded" ON)
if(OPENNEST_UV_ATLAS)
    include(FetchContent)
    FetchContent_Declare(tinyobjloader
        URL      https://raw.githubusercontent.com/tinyobjloader/tinyobjloader/v2.0.1/tiny_obj_loader.h
                 https://cdn.jsdelivr.net/gh/tinyobjloader/tinyobjloader@v2.0.1/tiny_obj_loader.h
        URL_HASH SHA256=1d2179c6e2b477fffbe586d046d3fde02dcafe8dd4125eff61bd1d7201e62d15
        DOWNLOAD_NO_EXTRACT TRUE)
    FetchContent_MakeAvailable(tinyobjloader)

    add_executable(uv_atlas uv_atlas/main.cpp uv_atlas/model.cpp uv_atlas/islands.cpp uv_atlas/fit.cpp uv_atlas/pack.cpp)
    target_include_directories(uv_atlas SYSTEM PRIVATE ${tinyobjloader_SOURCE_DIR})
    target_link_libraries(uv_atlas PRIVATE shared Clipper2)

    # --- xatlas (MIT) packs the same islands, only for a comparison ---
    option(OPENNEST_COMPARE_XATLAS "Build xatlas_pack. Downloads xatlas" OFF)
    if(OPENNEST_COMPARE_XATLAS)
        FetchContent_Declare(xatlas
            GIT_REPOSITORY https://github.com/jpcy/xatlas
            GIT_TAG        f700c7790aaa030e794b52ba7791a05c085faf0c)
        FetchContent_MakeAvailable(xatlas)
        add_library(xatlas STATIC ${xatlas_SOURCE_DIR}/source/xatlas/xatlas.cpp)
        target_include_directories(xatlas SYSTEM PUBLIC ${xatlas_SOURCE_DIR}/source/xatlas)
        target_link_libraries(xatlas PRIVATE Threads::Threads)
        add_executable(xatlas_pack compare/xatlas_pack.cpp uv_atlas/model.cpp uv_atlas/islands.cpp)
        target_include_directories(xatlas_pack PRIVATE uv_atlas)
        target_include_directories(xatlas_pack SYSTEM PRIVATE ${tinyobjloader_SOURCE_DIR})
        target_link_libraries(xatlas_pack PRIVATE shared Clipper2 xatlas)
    endif()
endif()

# --- the tests: ctest --test-dir <build folder> -C Release ---
option(OPENNEST_FILES_TESTS "Build the tests" OFF)
if(OPENNEST_FILES_TESTS)
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(check_test test/check_test.cpp)
    target_link_libraries(check_test PRIVATE shared)
    add_test(NAME check COMMAND check_test)
    add_test(NAME hello COMMAND hello WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../..)
    add_test(NAME from_memory COMMAND from_memory)
    # the two puzzles: they have to fill their sheets again
    set(DATA ${CMAKE_CURRENT_SOURCE_DIR}/data)
    add_test(NAME tangram COMMAND from_file ${DATA}/tangram.svg --solver opennest2)
    add_test(NAME boxes COMMAND from_file ${DATA}/boxes.svg --solver constructive --seconds 10)
    set_tests_properties(tangram boxes PROPERTIES PASS_REGULAR_EXPRESSION "covered +1[\r\n]")
    add_test(NAME blocks COMMAND pack_3d ${DATA}/blocks.stl 100 100 70 2)
    add_test(NAME machine_parts COMMAND pack_3d ${DATA}/machine_parts.stl 180 180 180 0 36)
    add_test(NAME from_file
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/from_file_test.py $<TARGET_FILE:from_file>)
    if(OPENNEST_UV_ATLAS)
        add_test(NAME uv_atlas
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/uv_atlas_test.py $<TARGET_FILE:uv_atlas>)
    endif()
endif()
