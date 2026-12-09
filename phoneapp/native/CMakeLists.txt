# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# libnetmike: the Net Mike phone app's native code, loaded through JNI on Android and on the desktop JVM.
# Contains Performous' pitch analysis (performous_analyzer), the Net Mike protocol and PhoneSession, and
# libdatachannel. Built by Gradle: androidApp's externalNativeBuild, and :composeApp:buildDesktopNative.
cmake_minimum_required(VERSION 3.28)
project(netmike_native C CXX)

# Gradle always says which build type; this is for building it by hand.
# Release unless asked otherwise: the pitch analysis and the hub run in real time, and an unoptimised build is several
# times slower. Multi-configuration generators (Visual Studio, Xcode) choose at build time: --config Release.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Release unless asked otherwise)" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(ANDROID)
	# The same source gives the same library wherever it is built, so that F-Droid can check the released APK against
	# its own build: no paths of this machine in it (from __FILE__ and the like), and no build ID, which depends on them
	get_filename_component(_netmike_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
	add_compile_options("-ffile-prefix-map=${_netmike_root}=netmike" "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")
	foreach(dep mbedtls nlohmann_json libdatachannel opus)  # Downloaded ones as if from their submodules
		add_compile_options("-ffile-prefix-map=${CMAKE_BINARY_DIR}/_deps/${dep}-src=netmike/3rdparty/${dep}")
	endforeach()
	add_link_options("LINKER:--build-id=none")
endif()

include(../../cmake/NetMikeDeps.cmake)
include(../../cmake/NetMikeTargets.cmake)

add_library(netmike SHARED jni.cc)
target_link_libraries(netmike PRIVATE netmike_phone)
# Export only the JNI entry points, not every symbol of the static libraries inside
set_target_properties(netmike PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_options(netmike PRIVATE "-Wl,--exclude-libs,ALL")
if(NOT MSVC)
	target_compile_options(netmike PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()

if(ANDROID)
	target_link_libraries(netmike PRIVATE log)
	# 16 KB page alignment, required for apps targeting Android 15+ devices with 16 KB pages
	target_link_options(netmike PRIVATE "-Wl,-z,max-page-size=16384")
else()
	find_package(JNI REQUIRED)
	target_include_directories(netmike SYSTEM PRIVATE ${JNI_INCLUDE_DIRS})
endif()
