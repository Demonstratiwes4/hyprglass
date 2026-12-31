cmake_minimum_required(VERSION 3.19)
project(hyprglass LANGUAGES CXX)

# Hyprland 0.57.2 is C++23. The plugin must be built with the same compiler and flags
# as Hyprland, and against its headers (hyprland.pc), because the loader checks an ABI hash.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(HYPR REQUIRED hyprland)

add_library(hyprglass SHARED src/main.cpp)
target_include_directories(hyprglass PRIVATE ${HYPR_INCLUDE_DIRS})
target_compile_options(hyprglass PRIVATE ${HYPR_CFLAGS_OTHER})
set_target_properties(hyprglass PROPERTIES PREFIX "" OUTPUT_NAME "hyprglass")
