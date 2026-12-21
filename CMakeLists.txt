# OpenGate native (macOS / Linux / Raspberry Pi 5) build and test entry point.
#
#   cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
#   cmake --build build/host --parallel
#   ctest --test-dir build/host --output-on-failure
#
# This build never needs Arduino, PlatformIO or attached hardware. The ESP32
# firmware projects in projects/keypad and projects/actuator are built with
# PlatformIO and compile the same libraries/opengate-core sources.
cmake_minimum_required(VERSION 3.19)

# Downloaded archives get their extraction time, so a changed pin rebuilds.
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

# The first-party version lives in the portable core's version.h.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/libraries/opengate-core/include/opengate/version.h"
     _opengate_version_line REGEX "^#define OPENGATE_VERSION \"[0-9]+\\.[0-9]+\\.[0-9]+\"")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" OPENGATE_VERSION "${_opengate_version_line}")
if(NOT OPENGATE_VERSION)
  message(FATAL_ERROR "Could not read OPENGATE_VERSION from opengate/version.h")
endif()

project(opengate VERSION ${OPENGATE_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Lets tests/CheckCompileFlags.cmake verify the flags actually passed.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpengateDefaults)
include(CTest)  # defines BUILD_TESTING (default ON) and enables testing

find_package(Threads REQUIRED)

# Shared libraries: imported once, linked by every native target.
add_subdirectory(libraries/opengate-core)
add_subdirectory(libraries/opengate-posix)

# Independent native services (one process each on the Pi 5).
add_subdirectory(projects/validator)
add_subdirectory(projects/code-manager)
add_subdirectory(projects/logger)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
