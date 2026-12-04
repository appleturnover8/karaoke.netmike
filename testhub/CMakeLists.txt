# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# testhub: the console test hub, a game's side of Net Mike with an ncurses monitor. Built from the top-level
# CMakeLists.txt (NETMIKE_BUILD_TESTHUB), which sets up the dependencies and the netmike_hub library.

set(CURSES_NEED_WIDE TRUE)
find_package(Curses REQUIRED)
netmike_add_qrcodegen()
# PortAudio plays phones in audio mode. Every karaoke game already has an audio library, so it is not downloaded.
find_package(PkgConfig REQUIRED)
pkg_check_modules(PORTAUDIO REQUIRED IMPORTED_TARGET portaudio-2.0)
add_executable(testhub main.cc ui.cc pairing_qr.cc audio_out.cc piano.cc)
target_include_directories(testhub PRIVATE ${CURSES_INCLUDE_DIRS})
target_link_libraries(testhub PRIVATE netmike::hub netmike::qrcodegen netmike::opus PkgConfig::PORTAUDIO ${CURSES_LIBRARIES})

if(NOT MSVC)
	target_compile_options(testhub PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()
