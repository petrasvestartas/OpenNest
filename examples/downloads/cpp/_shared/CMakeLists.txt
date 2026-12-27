cmake_minimum_required(VERSION 3.20)
project(opennest_example LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Fetch OpenNest and build, from source, only the engines whose header main.cpp includes. Works on
# Windows, macOS and Linux.
include(FetchContent)
FetchContent_Declare(opennest
    GIT_REPOSITORY https://github.com/petrasvestartas/OpenNest.git
    GIT_TAG        main)
FetchContent_GetProperties(opennest)
if(NOT opennest_POPULATED)
    FetchContent_Populate(opennest)
endif()

find_package(Threads REQUIRED)   # std::thread (the live-animation example) needs pthread on Linux
add_executable(example main.cpp)
target_link_libraries(example PRIVATE Threads::Threads)
file(READ main.cpp _source)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

# use_engine(<header in main.cpp> <library target> <source folder> <include folder>)
function(use_engine header target folder include)
    if(_source MATCHES "${header}")
        add_subdirectory(${opennest_SOURCE_DIR}/src/${folder} ${CMAKE_BINARY_DIR}/${target} EXCLUDE_FROM_ALL)
        target_include_directories(example PRIVATE ${opennest_SOURCE_DIR}/src/${include})
        target_link_libraries(example PRIVATE ${target})
        # Put the engine .dll/.dylib/.so next to the executable so it runs in place.
        add_custom_command(TARGET example POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${target}> $<TARGET_FILE_DIR:example>)
    endif()
endfunction()

use_engine("nfp_nest_capi.h|opennest.hpp"      nfp_nest          cpp/nfp          cpp/nfp)
use_engine("nest_physics_capi.h|opennest.hpp"  nest_physics      cpp/collision    cpp/collision)
use_engine("nest_constructive.h|opennest.hpp"  nest_constructive cpp/constructive cpp/constructive/include)
use_engine("nest_spectral_capi.h" nest_spectral     cpp/packing_3d   cpp/packing_3d)

# The shared core is part of nfp_nest; its functions have their own header, on_core_capi.h.
# opennest.hpp has the classes and loads the engines beside the program.
target_include_directories(example PRIVATE
    ${opennest_SOURCE_DIR}/src/cpp/core
    ${opennest_SOURCE_DIR}/src/api/cpp)
