# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# minimal_hub: the smallest useful hub, for docs/API.md
add_executable(minimal_hub minimal_hub.cc)
target_link_libraries(minimal_hub PRIVATE netmike::hub)
if(NOT MSVC)
	target_compile_options(minimal_hub PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()
