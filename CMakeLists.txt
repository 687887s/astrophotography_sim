cmake_minimum_required(VERSION 3.20)

project(AstrographerSim VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(STAR_BUILD_DESKTOP "Build Windows/Desktop OpenGL + ImGui prototype" ON)
option(STAR_BUILD_TESTS "Build unit tests for star_core" ON)
option(STAR_BUILD_WASM "Build Emscripten WebAssembly bindings for star_core" OFF)

# 純 C++17 核心演算層（不依賴 Windows API 或 OpenGL，可移植至 Android NDK / Emscripten）
add_subdirectory(core)

if(STAR_BUILD_DESKTOP)
    add_subdirectory(desktop)
endif()

if(STAR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(STAR_BUILD_WASM)
    add_subdirectory(wasm)
endif()
