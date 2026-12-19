# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 appleturnover8
# Automatic tests, for ctest. No test framework, so nothing more to install. They need a network interface that is up
# (WebRTC does not connect over loopback alone), but no other device, no microphone and no mDNS.

# send_modes_test: pitch, audio and idle mode, between a real hub and a real phone session, and with an older phone
add_executable(send_modes_test send_modes_test.cc)
target_link_libraries(send_modes_test PRIVATE netmike::hub netmike::phone)
if(NOT MSVC)
	target_compile_options(send_modes_test PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()
add_test(NAME send_modes COMMAND send_modes_test)
set_tests_properties(send_modes PROPERTIES TIMEOUT 120)

# min_level_test: PhoneSession::setMinLevel(), which ignores notes quieter than that. One phone session, no hub
add_executable(min_level_test min_level_test.cc)
target_link_libraries(min_level_test PRIVATE netmike::phone)
if(NOT MSVC)
	target_compile_options(min_level_test PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()
add_test(NAME min_level COMMAND min_level_test)
set_tests_properties(min_level PROPERTIES TIMEOUT 60)
