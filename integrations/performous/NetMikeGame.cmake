# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# Adds Net Mike (network microphones) to the performous target, as ENABLE_NETMIKE says. Included from Performous'
# game/CMakeLists.txt, after the performous target is defined, from wherever this repository is checked out
# (for example a submodule).
#   AUTO: only if every library Net Mike needs is installed; nothing is downloaded.
#   ON:   required; missing libraries are downloaded, pinned and SHA-256 verified (see NetMikeDeps.cmake).
#   OFF:  not built.

set(_netmike_enable OFF)
if(NOT ENABLE_NETMIKE OR ENABLE_NETMIKE STREQUAL "OFF")
	message(STATUS "Net Mike network microphones: Disabled")
elseif(CMAKE_VERSION VERSION_LESS 3.28)
	if(ENABLE_NETMIKE STREQUAL "AUTO")
		message(STATUS "Net Mike network microphones: Disabled (needs CMake 3.28)")
	else()
		message(FATAL_ERROR "ENABLE_NETMIKE=ON needs CMake 3.28 or later (this is ${CMAKE_VERSION})")
	endif()
elseif(ENABLE_NETMIKE STREQUAL "AUTO")
	set(_netmike_missing "")
	find_package(OpenSSL 3 QUIET COMPONENTS Crypto SSL)
	if(NOT OpenSSL_FOUND)
		list(APPEND _netmike_missing "OpenSSL 3")
	endif()
	find_package(nlohmann_json 3.11 CONFIG QUIET)
	if(NOT nlohmann_json_FOUND)
		list(APPEND _netmike_missing nlohmann_json)
	endif()
	find_package(LibDataChannel 0.25 CONFIG QUIET)
	if(NOT LibDataChannel_FOUND)
		list(APPEND _netmike_missing libdatachannel)
	endif()
	find_package(PkgConfig QUIET)
	if(PkgConfig_FOUND)
		pkg_check_modules(_NETMIKE_OPUS QUIET opus>=1.3)
	endif()
	if(NOT _NETMIKE_OPUS_FOUND)
		list(APPEND _netmike_missing opus)
	endif()
	if(_netmike_missing)
		string(REPLACE ";" ", " _netmike_missing "${_netmike_missing}")
		message(STATUS "Net Mike network microphones: Disabled (not installed: ${_netmike_missing}; "
			"-DENABLE_NETMIKE=ON downloads them)")
	else()
		set(NETMIKE_ALLOW_DOWNLOADS OFF)
		set(_netmike_enable ON)
	endif()
else()
	set(_netmike_enable ON)
endif()

if(_netmike_enable)
	set(NETMIKE_BUILD_PHONE OFF)  # Performous is the hub: the phone side's libraries are not needed
	include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/NetMikeDeps.cmake")
	include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/NetMikeTargets.cmake")
	target_sources(performous PRIVATE
		"${CMAKE_CURRENT_LIST_DIR}/netmikes.cc"
		"${CMAKE_CURRENT_LIST_DIR}/netmikes.hh")
	target_link_libraries(performous PRIVATE netmike_hub)
	target_compile_definitions(performous PRIVATE USE_NETMIKE)
	message(STATUS "Net Mike network microphones: Enabled")
endif()
