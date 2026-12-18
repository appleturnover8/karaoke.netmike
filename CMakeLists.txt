# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# Net Mike: phones as karaoke microphones over the local network.
#
#   cmake -S . -B build && cmake --build build -j --config Release
#
# On its own this builds the libraries, the C library (capi/), the console test hub (testhub), the example hubs and, on
# Linux, the Net Mike Daemon (daemon/). cmake --install installs the C library, for games not written in C++, and the
# daemon. Added to a game
# with add_subdirectory() or FetchContent, it builds only the libraries the game links: netmike::hub (see
# docs/API.md). The phone app (phoneapp/) is built with Gradle, which builds phoneapp/native with CMake itself.
cmake_minimum_required(VERSION 3.28)  # FetchContent_Declare(EXCLUDE_FROM_ALL)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _netmike_version LIMIT_COUNT 1)
project(netmike VERSION ${_netmike_version} LANGUAGES C CXX)

# Release unless asked otherwise: the pitch analysis and the hub run in real time, and an unoptimised build is several
# times slower. Only when built on its own: a game that adds Net Mike chooses for itself. Multi-configuration
# generators (Visual Studio, Xcode) choose at build time: --config Release.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Release unless asked otherwise)" FORCE)
endif()

if(PROJECT_IS_TOP_LEVEL)
	set(CMAKE_CXX_STANDARD 17)
	set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

option(NETMIKE_BUILD_TESTHUB "Build testhub, the console test hub (needs ncursesw and PortAudio)" ${PROJECT_IS_TOP_LEVEL})
option(NETMIKE_BUILD_EXAMPLES "Build the example hubs (examples/)" ${PROJECT_IS_TOP_LEVEL})
option(NETMIKE_BUILD_CAPI "Build libnetmike, the hub as a shared library with a C API (capi/)" ${PROJECT_IS_TOP_LEVEL})
if(PROJECT_IS_TOP_LEVEL AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set(_netmike_daemon ON)
else()
	set(_netmike_daemon OFF)
endif()
option(NETMIKE_BUILD_DAEMON "Build netmiked, the Net Mike Daemon (Linux; needs PipeWire)" ${_netmike_daemon})
# The phone side's libraries are only linked by the phone app, which builds them itself; building them here too
# checks that they compile.
option(NETMIKE_BUILD_PHONE "Build the phone side's libraries (netmike::phone and its pitch analyses)" ${PROJECT_IS_TOP_LEVEL})
option(NETMIKE_BUILD_TESTS "Build the automatic tests (tests/), for ctest; needs NETMIKE_BUILD_PHONE" ${PROJECT_IS_TOP_LEVEL})
set(NETMIKE_BUILD_HUB ON)

include(cmake/NetMikeDeps.cmake)
include(cmake/NetMikeTargets.cmake)

if(NETMIKE_BUILD_CAPI)
	add_subdirectory(capi)
endif()
if(NETMIKE_BUILD_TESTHUB)
	add_subdirectory(testhub)
endif()
if(NETMIKE_BUILD_EXAMPLES)
	add_subdirectory(examples)
endif()
if(NETMIKE_BUILD_DAEMON)
	add_subdirectory(daemon)
endif()
if(NETMIKE_BUILD_TESTS AND NETMIKE_BUILD_PHONE)
	enable_testing()
	add_subdirectory(tests)
endif()
