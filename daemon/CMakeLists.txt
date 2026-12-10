# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# netmiked, the Net Mike Daemon: phones as microphones for every application, through PipeWire. Linux only. Built from
# the top-level CMakeLists.txt (NETMIKE_BUILD_DAEMON).
include(GNUInstallDirs)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
	pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3>=0.3.50)  # pw_buffer::requested
endif()
if(NOT PIPEWIRE_FOUND)
	message(WARNING "netmiked is not built: it needs PipeWire's development files (Debian, Ubuntu: libpipewire-0.3-dev). "
		"It also needs PipeWire as the sound server when it runs: PulseAudio alone, or ALSA alone, will not do. "
		"-DNETMIKE_BUILD_DAEMON=OFF leaves it out without this warning.")
	return()
endif()
netmike_add_qrcodegen()

add_executable(netmiked main.cc settings.cc pipewire_mics.cc)
target_link_libraries(netmiked PRIVATE netmike::hub netmike::qrcodegen PkgConfig::PIPEWIRE)
target_compile_options(netmiked PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)

# cmake --install: the program, and a systemd user service for it. share/systemd/user is searched below /usr,
# /usr/local and ~/.local alike.
configure_file(netmiked.service.in netmiked.service @ONLY)
install(TARGETS netmiked RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/netmiked.service" DESTINATION "${CMAKE_INSTALL_DATADIR}/systemd/user")
