# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# minimal_hub: the smallest useful hub, for docs/API.md
add_executable(minimal_hub minimal_hub.cc)
target_link_libraries(minimal_hub PRIVATE netmike::hub)
if(NOT MSVC)
	target_compile_options(minimal_hub PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()

# minimal_hub_c: the same through the C API
if(TARGET netmike_c)
	add_executable(minimal_hub_c minimal_hub_c.c)
	target_link_libraries(minimal_hub_c PRIVATE netmike::c)
	set_target_properties(minimal_hub_c PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
	if(NOT MSVC)
		target_compile_options(minimal_hub_c PRIVATE -Wall -Wextra -Wshadow)
		target_link_libraries(minimal_hub_c PRIVATE m)
	endif()
endif()
