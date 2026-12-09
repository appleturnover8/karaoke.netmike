# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# Net Mike libraries, shared by the test hub, the phone app's native library and a karaoke game that links the hub.
# Include after NetMikeDeps.cmake.
#
#   performous_analyzer  Performous' own pitch analysis (analyzer/performous/, copied from Performous' game/analyzer.cc and
#                        game/tone.cc), the same code the game uses for microphones. Header: analyzer.hh.
#   usdx_pitch           UltraStar Deluxe's pitch detection (analyzer/usdx/), ported from USDX's URecord.pas, for phones a
#                        USDX hub asks for it. Header: usdx_pitch.hh.
#   vocaluxe_pitch       Vocaluxe's pitch detection (analyzer/vocaluxe/): Vocaluxe's own PtAKF, unchanged, and what Vocaluxe
#                        does around it, for phones a Vocaluxe hub asks for it. Header: vocaluxe_pitch.hh.
#   netmike_common       Wire protocol and mDNS discovery.
#   netmike_phone        The phone side of a connection (PhoneSession): analysis, Opus encoding and networking.
#   netmike_hub          The game's side (Hub): slots, discovery, connecting out, receiving pitch. Header: hub.hh.
# Each is also available as netmike::common, netmike::phone and netmike::hub.
# NETMIKE_BUILD_PHONE=OFF leaves out performous_analyzer, usdx_pitch, vocaluxe_pitch and netmike_phone (a game, which
# is only a hub);
# NETMIKE_BUILD_HUB=OFF leaves out netmike_hub (the phone app).
include_guard(GLOBAL)
if(NOT DEFINED NETMIKE_BUILD_PHONE)
	set(NETMIKE_BUILD_PHONE ON)
endif()
if(NOT DEFINED NETMIKE_BUILD_HUB)
	if(ANDROID)
		set(NETMIKE_BUILD_HUB OFF)
	else()
		set(NETMIKE_BUILD_HUB ON)
	endif()
endif()

get_filename_component(NETMIKE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Net Mike's version, x.y.z: the one place it is kept (the Android app's build reads it too)
file(STRINGS "${NETMIKE_DIR}/VERSION" NETMIKE_VERSION LIMIT_COUNT 1)
if(NOT NETMIKE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
	message(FATAL_ERROR "${NETMIKE_DIR}/VERSION must hold a version x.y.z, not \"${NETMIKE_VERSION}\"")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NETMIKE_DIR}/VERSION")

if(NETMIKE_BUILD_PHONE)
add_library(performous_analyzer STATIC "${NETMIKE_DIR}/analyzer/performous/analyzer.cc" "${NETMIKE_DIR}/analyzer/performous/tone.cc")
# Consumers only use analyzer.hh (and tone.hh, ringbuffer.hh through it).
# SYSTEM: Performous' code is not built with Net Mike's warning flags.
target_include_directories(performous_analyzer SYSTEM PUBLIC "${NETMIKE_DIR}/analyzer/performous")
target_compile_features(performous_analyzer PUBLIC cxx_std_17)
set_target_properties(performous_analyzer PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(performous::analyzer ALIAS performous_analyzer)

add_library(usdx_pitch STATIC "${NETMIKE_DIR}/analyzer/usdx/usdx_pitch.cc")
target_include_directories(usdx_pitch PUBLIC "${NETMIKE_DIR}/analyzer/usdx")
target_compile_features(usdx_pitch PUBLIC cxx_std_17)
set_target_properties(usdx_pitch PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(usdx::pitch ALIAS usdx_pitch)

# Vocaluxe's code (analyzer/vocaluxe/PitchTracker), as Vocaluxe has it, without Net Mike's warning flags: SYSTEM, a library
# of its own, and none of its warnings
add_library(vocaluxe_ptakf STATIC "${NETMIKE_DIR}/analyzer/vocaluxe/PitchTracker/ptAKF.cpp"
	"${NETMIKE_DIR}/analyzer/vocaluxe/PitchTracker/FFT/FFT.cpp" "${NETMIKE_DIR}/analyzer/vocaluxe/PitchTracker/FFT/RealFFTf.cpp")
target_include_directories(vocaluxe_ptakf SYSTEM PUBLIC "${NETMIKE_DIR}/analyzer/vocaluxe/PitchTracker")
target_compile_options(vocaluxe_ptakf PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
target_compile_features(vocaluxe_ptakf PUBLIC cxx_std_17)
set_target_properties(vocaluxe_ptakf PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(vocaluxe_pitch STATIC "${NETMIKE_DIR}/analyzer/vocaluxe/vocaluxe_pitch.cc")
target_include_directories(vocaluxe_pitch PUBLIC "${NETMIKE_DIR}/analyzer/vocaluxe")
target_link_libraries(vocaluxe_pitch PRIVATE vocaluxe_ptakf)
target_compile_features(vocaluxe_pitch PUBLIC cxx_std_17)
set_target_properties(vocaluxe_pitch PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(vocaluxe::pitch ALIAS vocaluxe_pitch)
endif()

# mDNS goes through the OS's own service, which already has a firewall allowance: Avahi on Linux; on Windows the
# system's DNS-SD (DnsServiceBrowse, Windows 10 version 1809 or later, loaded at run time; browsing only, and NOT
# tested yet); Android advertises through NsdManager in Kotlin. macOS (dns_sd) is not done yet.
if(NOT ANDROID)
	find_package(PkgConfig QUIET)
	if(PkgConfig_FOUND)
		pkg_check_modules(AVAHI IMPORTED_TARGET avahi-client)
	endif()
endif()

add_library(netmike_common STATIC "${NETMIKE_DIR}/common/protocol.cc" "${NETMIKE_DIR}/common/discovery.cc")
target_include_directories(netmike_common PUBLIC "${NETMIKE_DIR}/common")
target_compile_features(netmike_common PUBLIC cxx_std_17)
target_link_libraries(netmike_common PUBLIC ${NETMIKE_RTC_TARGET} ${NETMIKE_CRYPTO_TARGET} nlohmann_json::nlohmann_json Threads::Threads)
target_compile_definitions(netmike_common PRIVATE ${NETMIKE_CRYPTO_DEFINITIONS} NETMIKE_VERSION="${NETMIKE_VERSION}")
set_target_properties(netmike_common PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(netmike::common ALIAS netmike_common)
if(AVAHI_FOUND)
	target_link_libraries(netmike_common PUBLIC PkgConfig::AVAHI)
	target_compile_definitions(netmike_common PUBLIC NETMIKE_HAVE_AVAHI)
	message(STATUS "Net Mike mDNS discovery: Avahi")
elseif(WIN32)
	message(STATUS "Net Mike mDNS discovery: Windows DNS-SD (browsing only; NOT tested)")
else()
	message(STATUS "Net Mike mDNS discovery: none in native code")
endif()

set(_netmike_own_targets netmike_common)
if(NETMIKE_BUILD_PHONE)
	add_library(netmike_phone STATIC "${NETMIKE_DIR}/common/phone_session.cc")
	target_link_libraries(netmike_phone PUBLIC netmike_common performous_analyzer PRIVATE usdx_pitch vocaluxe_pitch netmike::opus)
	set_target_properties(netmike_phone PROPERTIES POSITION_INDEPENDENT_CODE ON)
	add_library(netmike::phone ALIAS netmike_phone)
	list(APPEND _netmike_own_targets netmike_phone usdx_pitch vocaluxe_pitch)
endif()
if(NETMIKE_BUILD_HUB)
	# network_scan.cc: the fallback when mDNS finds no phone (a last resort; see the comment at its top)
	add_library(netmike_hub STATIC "${NETMIKE_DIR}/hub/hub.cc" "${NETMIKE_DIR}/hub/colour_spacing.cc" "${NETMIKE_DIR}/hub/network_scan.cc"
		"${NETMIKE_DIR}/hub/voice_buffer.cc")
	target_include_directories(netmike_hub PUBLIC "${NETMIKE_DIR}/hub")
	target_link_libraries(netmike_hub PUBLIC netmike_common PRIVATE netmike::opus)
	if(WIN32)
		target_link_libraries(netmike_hub PRIVATE ws2_32 iphlpapi)  # The scan's sockets and interface list
	endif()
	set_target_properties(netmike_hub PROPERTIES POSITION_INDEPENDENT_CODE ON)
	add_library(netmike::hub ALIAS netmike_hub)
	list(APPEND _netmike_own_targets netmike_hub)
endif()

# Warnings for Net Mike's own code
if(NOT MSVC)
	foreach(target ${_netmike_own_targets})
		target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
	endforeach()
endif()
