cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(macro-assist VERSION 1.0.0)

# Add all source files inside src (recursively)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)

# Set up the mod binary
add_library(${PROJECT_NAME} SHARED ${SOURCES})

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

# The 2.2081 iOS bindings generate standalone FMOD wrappers in
# GeneratedSource.cpp. Geode 5.11.2 exposes Bindings.hpp as an INTERFACE PCH
# for consuming mods, but the GeodeBindings target itself also needs it so
# those generated wrappers see FMOD's declarations while compiling.
if (GEODE_TARGET_PLATFORM STREQUAL "iOS" AND TARGET GeodeBindings)
    target_precompile_headers(GeodeBindings PRIVATE
        "$ENV{GEODE_SDK}/loader/include/Geode/Bindings.hpp"
    )
endif()

# Set up dependencies, resources, and link Geode.
setup_geode_mod(${PROJECT_NAME})
