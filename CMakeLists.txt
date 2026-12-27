# Builds the four solver libraries, each in its own folder build, where the plug-ins look for them:
#     cmake -S . -B build -DCMAKE_BUILD_TYPE=Release      (Windows: -A x64; Mac, both processors: -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64")
#     cmake --build build --config Release
cmake_minimum_required(VERSION 3.20)
project(opennest NONE)
include(ExternalProject)

string(REPLACE ";" "|" architectures "${CMAKE_OSX_ARCHITECTURES}")

function(add_engine library folder)
  set(source ${CMAKE_CURRENT_SOURCE_DIR}/src/cpp/${folder})
  ExternalProject_Add(${library}
    SOURCE_DIR ${source}
    BINARY_DIR ${source}/build
    LIST_SEPARATOR |
    CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=${architectures}"
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release --target ${library}
    INSTALL_COMMAND ""
    BUILD_ALWAYS 1)
endfunction()

add_engine(nfp_nest nfp)
add_engine(nest_physics collision)
add_engine(nest_constructive constructive)
add_engine(nest_spectral packing_3d)
