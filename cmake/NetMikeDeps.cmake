# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# Third-party dependencies for Net Mike (a game's hub, the test hub and the phone app's native library).
#
# A library installed on this machine is always preferred. Next comes its git submodule in 3rdparty/, if that is
# checked out: a fixed commit, the same release as the archive here (the Android app's F-Droid build uses these).
# Otherwise it is downloaded, only if it is safe to:
#  - a fixed archive over HTTPS with certificate verification: a release asset, or GitHub's archive of a release
#    tag when the project publishes no asset. Never a git clone of a branch or tag (tags can be moved, and
#    submodules would be fetched unpinned); a moved tag's archive fails the hash check instead of being used;
#  - its SHA-256 is checked before anything in it is used, so a changed or tampered archive stops the build;
#  - each hash below was checked against an independent source when it was pinned (noted per dependency).
# Verified archives are kept in NETMIKE_DOWNLOAD_DIR, so several builds (e.g. one per Android ABI) download once.
# Offline or audited builds: -DNETMIKE_ALLOW_DOWNLOADS=OFF, and optionally -DFETCHCONTENT_SOURCE_DIR_<NAME>=<dir>
# to use a copy you have vetted yourself.
#
# Sets: NETMIKE_RTC_TARGET (libdatachannel), NETMIKE_CRYPTO_TARGET and NETMIKE_CRYPTO_DEFINITIONS, and defines
# netmike::opus.
include_guard(GLOBAL)
include(FetchContent)

option(NETMIKE_ALLOW_DOWNLOADS "Download missing dependencies (pinned, SHA-256 verified)" ON)
set(NETMIKE_DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/netmike-downloads" CACHE PATH "Cache of verified dependency archives")
# OpenSSL must come from the system (or vcpkg) so it keeps receiving security updates. Android has no system
# OpenSSL for apps, so there Mbed TLS is built from a verified source release instead.
if(ANDROID)
	set(_netmike_default_tls MbedTLS)
else()
	set(_netmike_default_tls OpenSSL)
endif()
set(NETMIKE_TLS "${_netmike_default_tls}" CACHE STRING "TLS/crypto library: OpenSSL (system) or MbedTLS (downloaded)")
set_property(CACHE NETMIKE_TLS PROPERTY STRINGS OpenSSL MbedTLS)
set(CMAKE_TLS_VERIFY ON)      # Off by default before CMake 3.31
set(CMAKE_TLS_VERSION 1.2)    # Minimum TLS version for downloads (CMake 3.30+)

get_filename_component(NETMIKE_SUBMODULE_DIR "${CMAKE_CURRENT_LIST_DIR}/../3rdparty" ABSOLUTE)

# Makes a dependency available with FetchContent: from its submodule if that is checked out, else from url, downloaded
# into the verified cache (unless a file with the right hash is already there). Extra arguments go to
# FetchContent_Declare.
function(netmike_download name url sha256)
	set(CMAKE_POSITION_INDEPENDENT_CODE ON)  # Linked into libnetmike.so (capi/); set for this function only
	string(TOUPPER "${name}" upper)  # As FetchContent spells it in FETCHCONTENT_SOURCE_DIR_<NAME>
	set(submodule "${NETMIKE_SUBMODULE_DIR}/${name}")
	if(NOT FETCHCONTENT_SOURCE_DIR_${upper} AND EXISTS "${submodule}/CMakeLists.txt")
		message(STATUS "${name}: using the submodule ${submodule}")
		FetchContent_Declare(${name} SOURCE_DIR "${submodule}" EXCLUDE_FROM_ALL SYSTEM ${ARGN})
		FetchContent_MakeAvailable(${name})
		return()
	endif()
	if(NOT NETMIKE_ALLOW_DOWNLOADS AND NOT FETCHCONTENT_SOURCE_DIR_${upper})
		message(FATAL_ERROR "${name} was not found on this machine and NETMIKE_ALLOW_DOWNLOADS is OFF. "
			"Install it, check out its submodule, or point FETCHCONTENT_SOURCE_DIR_${upper} at a vetted source tree.")
	endif()
	get_filename_component(file "${url}" NAME)
	set(archive "${NETMIKE_DOWNLOAD_DIR}/${sha256}-${file}")
	file(MAKE_DIRECTORY "${NETMIKE_DOWNLOAD_DIR}")
	file(LOCK "${NETMIKE_DOWNLOAD_DIR}/.lock" GUARD FUNCTION TIMEOUT 1800)
	if(EXISTS "${archive}")
		file(SHA256 "${archive}" have)
		if(NOT have STREQUAL sha256)
			message(WARNING "Cached ${file} has the wrong SHA-256; downloading it again")
			file(REMOVE "${archive}")
		endif()
	endif()
	if(NOT EXISTS "${archive}" AND NOT FETCHCONTENT_SOURCE_DIR_${upper})
		message(STATUS "${name}: not found locally; downloading ${url}")
		file(DOWNLOAD "${url}" "${archive}.part" EXPECTED_HASH SHA256=${sha256} TLS_VERIFY ON STATUS result)
		list(GET result 0 code)
		if(NOT code EQUAL 0)
			file(REMOVE "${archive}.part")
			message(FATAL_ERROR "Downloading ${url} failed: ${result}")
		endif()
		file(RENAME "${archive}.part" "${archive}")
	endif()
	message(STATUS "${name}: using ${file} (SHA-256 ${sha256})")
	FetchContent_Declare(${name}
		URL "${archive}"
		URL_HASH SHA256=${sha256}  # Checked again on extraction
		DOWNLOAD_EXTRACT_TIMESTAMP TRUE
		EXCLUDE_FROM_ALL
		SYSTEM  # Third-party headers: our warning flags are not for them (installed packages get this already)
		${ARGN}
	)
	FetchContent_MakeAvailable(${name})
endfunction()

find_package(Threads REQUIRED)

# ---- TLS / crypto ----
if(NETMIKE_TLS STREQUAL "OpenSSL")
	find_package(OpenSSL 3 COMPONENTS Crypto SSL)
	if(NOT OpenSSL_FOUND)
		message(FATAL_ERROR "OpenSSL 3 not found. Install it from the system package manager (libssl-dev, openssl@3, "
			"or vcpkg on Windows); it is deliberately not downloaded, so that it keeps receiving security updates. "
			"Alternatively -DNETMIKE_TLS=MbedTLS builds a downloaded, verified Mbed TLS.")
	endif()
	set(NETMIKE_CRYPTO_TARGET OpenSSL::Crypto)
	set(NETMIKE_CRYPTO_DEFINITIONS "")
elseif(NETMIKE_TLS STREQUAL "MbedTLS")
	# Mbed TLS 3.6 LTS. Pinned: the official mbedtls-3.6.8 release asset; its SHA-256 matches both the digest GitHub
	# records for the asset and the release's own mbedtls-3.6.8-sha256sum.txt.
	set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
	set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
	set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
	set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
	# libdatachannel needs DTLS-SRTP negotiation compiled in, and thread safety
	set(MBEDTLS_USER_CONFIG_FILE "${CMAKE_CURRENT_LIST_DIR}/mbedtls_user_config.h" CACHE FILEPATH "" FORCE)
	block()
		# libdatachannel's build turns this on for everyone (a cache option), so from the second configuration on, two
		# parts of Mbed TLS (everest and p256m) would become shared libraries of their own
		set(BUILD_SHARED_LIBS OFF)
		netmike_download(mbedtls
			https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
			bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b)
	endblock()
	if(NOT TARGET MbedTLS::MbedTLS)
		add_library(netmike_mbedtls INTERFACE)
		target_link_libraries(netmike_mbedtls INTERFACE mbedtls mbedx509 mbedcrypto)
		add_library(MbedTLS::MbedTLS ALIAS netmike_mbedtls)  # The name libdatachannel looks for
	endif()
	set(NETMIKE_CRYPTO_TARGET MbedTLS::MbedTLS)
	set(NETMIKE_CRYPTO_DEFINITIONS NETMIKE_USE_MBEDTLS)
else()
	message(FATAL_ERROR "NETMIKE_TLS must be OpenSSL or MbedTLS")
endif()

# ---- nlohmann/json (header-only) ----
# Pinned: the official v3.11.3 release asset. Its include/ tree was checked to be identical to Debian's
# nlohmann-json3-dev 3.11.3-2.1.
if(NOT TARGET nlohmann_json::nlohmann_json)
	find_package(nlohmann_json 3.11 CONFIG QUIET)
	if(nlohmann_json_FOUND)
		message(STATUS "nlohmann_json: using installed ${nlohmann_json_VERSION}")
	else()
		set(JSON_BuildTests OFF CACHE INTERNAL "")
		set(JSON_Install OFF CACHE INTERNAL "")
		netmike_download(nlohmann_json
			https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
			d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
	endif()
endif()

# ---- libdatachannel ----
# WebRTC data channels (DTLS + SCTP over ICE), and the TLS WebSocket client and server used for signalling, so no
# separate WebSocket library is needed. Not packaged by Debian.
# Pinned: the v0.25.0 release asset, which bundles its submodules. Its SHA-256 matches the digest GitHub records for
# the asset; src/, include/ and cmake/ match the v0.25.0 tag (af4d275e), and deps/plog, deps/libjuice and
# deps/usrsctp match the commits that tag pins (94899e0b, 9924b454, 6a768c46).
if(NOT DEFINED NETMIKE_RTC_TARGET)
	# An installed copy is only used with the system OpenSSL: it is not known which TLS library it was built with
	if(NETMIKE_TLS STREQUAL "OpenSSL")
		find_package(LibDataChannel 0.25 CONFIG QUIET)
	endif()
	if(LibDataChannel_FOUND)
		message(STATUS "libdatachannel: using installed ${LibDataChannel_VERSION} (must be built with WebSocket support)")
		set(NETMIKE_RTC_TARGET LibDataChannel::LibDataChannel)
	else()
		set(NO_MEDIA ON CACHE BOOL "" FORCE)  # Drops libsrtp: we only send data, not audio
		set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
		set(NO_TESTS ON CACHE BOOL "" FORCE)
		if(NETMIKE_TLS STREQUAL "MbedTLS")
			set(USE_MBEDTLS ON CACHE BOOL "" FORCE)
		endif()
		netmike_download(libdatachannel
			https://github.com/paullouisageneau/libdatachannel/releases/download/v0.25.0/libdatachannel-v0.25.0.zip
			237bef682765b9cdc455b705618e2bae9468bb68673ce5c4b1c510dad978beff)
		set(NETMIKE_RTC_TARGET LibDataChannel::LibDataChannelStatic)
	endif()
endif()

# ---- Opus (audio codec for chatting between songs; BSD) ----
# Installed: libopus-dev (pkg-config opus). Android has no system copy for apps, so it builds this one.
# Pinned: the official opus-1.5.2.tar.gz from downloads.xiph.org. Its SHA-256 matches Xiph's own SHA256SUMS.txt and
# the one Debian's signed opus_1.5.2-2.dsc records for opus_1.5.2.orig.tar.gz.
if(NOT TARGET netmike::opus)
	if(NOT ANDROID)
		find_package(PkgConfig QUIET)
		if(PkgConfig_FOUND)
			pkg_check_modules(OPUS IMPORTED_TARGET GLOBAL opus>=1.3)
		endif()
	endif()
	if(OPUS_FOUND)
		message(STATUS "opus: using installed ${OPUS_VERSION}")
		add_library(netmike::opus ALIAS PkgConfig::OPUS)
	else()
		set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
		set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
		set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
		block()
			# libdatachannel's build turns this on for everyone (a cache option), and Opus would follow it: a shared
			# libopus in the build directory, which an installed libnetmike.so (capi/) could not find
			set(BUILD_SHARED_LIBS OFF)
			netmike_download(opus
				https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz
				65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1)
		endblock()
		set_target_properties(opus PROPERTIES POSITION_INDEPENDENT_CODE ON)  # Linked into the JNI shared library
		if(NOT MSVC)
			# Debug builds (Android Studio's default) get the release level, -O3: unoptimised Opus is too slow for a
			# phone. Only debug: this comes after the build type's own flags, so it would override release ones too.
			target_compile_options(opus PRIVATE $<$<CONFIG:Debug>:-O3>)
		endif()
		add_library(netmike::opus ALIAS opus)
	endif()
endif()

# ---- qrcodegen (Nayuki's QR Code generator, C++; MIT) ----
# Only the hub needs it, for the pairing QR code, so it is set up on request: call netmike_add_qrcodegen(), which
# defines netmike::qrcodegen. Header: qrcodegen.hpp. Installed: Debian/Ubuntu libqrcodegencpp-dev (pkg-config
# qrcodegencpp).
# Pinned: GitHub's archive of the v1.8.0 tag (the project publishes no C++ release asset). Its SHA-256 is the one
# Debian's signed qr-code-generator_1.8.0-1.2.dsc records for qr-code-generator_1.8.0.orig.tar.gz, and the two
# files are byte-identical.
function(netmike_add_qrcodegen)
	if(TARGET netmike::qrcodegen)
		return()
	endif()
	find_package(PkgConfig QUIET)
	if(PkgConfig_FOUND)
		pkg_check_modules(QRCODEGENCPP IMPORTED_TARGET GLOBAL qrcodegencpp)
	endif()
	if(QRCODEGENCPP_FOUND)
		message(STATUS "qrcodegen: using installed ${QRCODEGENCPP_VERSION}")
		add_library(netmike::qrcodegen ALIAS PkgConfig::QRCODEGENCPP)
		return()
	endif()
	netmike_download(qrcodegen
		https://github.com/nayuki/QR-Code-generator/archive/refs/tags/v1.8.0.tar.gz
		2ec0a4d33d6f521c942eeaf473d42d5fe139abcfa57d2beffe10c5cf7d34ae60)
	FetchContent_GetProperties(qrcodegen SOURCE_DIR src)  # No CMakeLists.txt there: build the two files here
	add_library(netmike_qrcodegen STATIC "${src}/cpp/qrcodegen.cpp")
	target_include_directories(netmike_qrcodegen SYSTEM PUBLIC "${src}/cpp")
	target_compile_features(netmike_qrcodegen PUBLIC cxx_std_11)
	set_target_properties(netmike_qrcodegen PROPERTIES POSITION_INDEPENDENT_CODE ON)  # Linked into libnetmike.so (capi/)
	add_library(netmike::qrcodegen ALIAS netmike_qrcodegen)
endfunction()
