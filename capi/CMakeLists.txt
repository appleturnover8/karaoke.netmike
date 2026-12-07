# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# netmike_c (netmike::c): the hub as a shared library with a C API, libnetmike.so / libnetmike.dylib / netmike.dll, for
# games not written in C++. Header: netmike.h. Built from the top-level CMakeLists.txt (NETMIKE_BUILD_CAPI).
include(GNUInstallDirs)
netmike_add_qrcodegen()

# The library's SOVERSION is the API's version, kept in the header
file(STRINGS netmike.h _netmike_api REGEX "^#define NETMIKE_API_VERSION [0-9]+$")
string(REGEX MATCH "[0-9]+$" _netmike_api "${_netmike_api}")
if(NOT _netmike_api)
	message(FATAL_ERROR "NETMIKE_API_VERSION not found in capi/netmike.h")
endif()

add_library(netmike_c SHARED netmike_c.cc netmike.h)
add_library(netmike::c ALIAS netmike_c)
target_include_directories(netmike_c PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>")
target_link_libraries(netmike_c PRIVATE netmike_hub netmike::qrcodegen)
target_compile_features(netmike_c PRIVATE cxx_std_17)
target_compile_definitions(netmike_c PRIVATE NETMIKE_C_BUILDING)
set_target_properties(netmike_c PROPERTIES
	OUTPUT_NAME netmike
	VERSION ${NETMIKE_VERSION}
	SOVERSION ${_netmike_api}
	CXX_VISIBILITY_PRESET hidden
	VISIBILITY_INLINES_HIDDEN ON)
if(WIN32)
	set_target_properties(netmike_c PROPERTIES PREFIX "")  # netmike.dll with MinGW too
elseif(APPLE)
	target_link_options(netmike_c PRIVATE "LINKER:-exported_symbol,_netmike_*")
else()
	target_link_options(netmike_c PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/netmike.map" LINKER:--no-undefined)
	set_target_properties(netmike_c PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/netmike.map")
endif()
if(NOT MSVC)
	target_compile_options(netmike_c PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()

# cmake --install: the library, netmike.h and netmike.pc (pkg-config netmike)
configure_file(netmike.pc.in netmike.pc @ONLY)
install(TARGETS netmike_c
	RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
	LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
	ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES netmike.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/netmike.pc" DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
