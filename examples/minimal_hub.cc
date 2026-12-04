// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// The smallest useful Net Mike hub: what a karaoke game does, without the game.
//
//   minimal_hub [--slots N] [--code CODE] [--peer HOST[:PORT]]...
//
// Prints the pairing code and the pairing URI (a game shows the URI as a QR code for the phone app to scan), then
// ten times a second the note each connected phone is singing. Ctrl+C stops it. See docs/API.md.

#include "hub.hh"
#include "protocol.hh"

#include <rtc/rtc.hpp>  // Only for rtc::Cleanup() at exit

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace {
	std::atomic<bool> g_quit{false};
	std::mutex g_print;

	void print(std::string const& line) {
		std::lock_guard<std::mutex> l(g_print);
		std::cout << line << std::endl;
	}

	/// "A4", "C#3", ...: the nearest note to freq (Hz), with how far off it is in cents
	std::string noteName(float freq) {
		static char const* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
		double const midi = 69.0 + 12.0 * std::log2(freq / 440.0);
		long const nearest = std::lround(midi);
		int const cents = static_cast<int>(std::lround((midi - static_cast<double>(nearest)) * 100.0));
		char text[32];
		std::snprintf(text, sizeof text, "%s%ld %+d", names[((nearest % 12) + 12) % 12], nearest / 12 - 1, cents);
		return text;
	}
}

int main(int argc, char** argv) {
	netmike::HubOptions options;
	options.initialSlots = 4;
	std::string code;
	for (int i = 1; i < argc; ++i) {
		std::string const arg = argv[i];
		if (arg == "--slots" && i + 1 < argc) options.initialSlots = std::stoul(argv[++i]);
		else if (arg == "--code" && i + 1 < argc) code = argv[++i];
		else if (arg == "--peer" && i + 1 < argc) {
			std::string const peer = argv[++i];
			auto const colon = peer.rfind(':');
			if (colon == std::string::npos) options.manualPeers.emplace_back(peer, netmike::kDefaultPort);
			else options.manualPeers.emplace_back(peer.substr(0, colon), static_cast<std::uint16_t>(std::stoul(peer.substr(colon + 1))));
		} else {
			std::cerr << "Usage: " << argv[0] << " [--slots N] [--code CODE] [--peer HOST[:PORT]]...\n";
			return 2;
		}
	}

	// Performous makes a new code each time it starts (see docs/API.md, "The pairing code"). Here it is new each run
	// unless given.
	if (code.empty()) code = netmike::generatePairingCode();
	auto const normalised = netmike::normalisePairingCode(code);
	if (!normalised) { std::cerr << "Not a pairing code: " << code << "\n"; return 2; }
	options.pairingCode = *normalised;
	options.log = [](std::string const& line) { print("  log: " + line); };
	options.onPlayer = [](std::size_t slot, std::string const& name, bool joined) {
		print("Slot " + std::to_string(slot + 1) + ": \"" + name + "\" " + (joined ? "joined" : "left"));
	};

	print("Pairing code: " + netmike::formatPairingCode(options.pairingCode));
	print("Pairing URI (show as a QR code): " + netmike::pairingUri({options.pairingCode, "Minimal hub"}));

	std::signal(SIGINT, [](int) { g_quit = true; });
	{
		netmike::Hub hub(options);
		std::size_t const slots = options.initialSlots;
		std::string last;
		while (!g_quit) {
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			std::string line;
			for (std::size_t slot = 0; slot < slots; ++slot) {
				auto const point = hub.latestPitch(slot);
				std::string cell = "-";
				// A frame older than 250 ms means the phone has stopped sending: treat it as silence, as Performous does
				if (point && netmike::nowUs() - point->hubUs < 250'000)
					cell = point->freq > 0.0f ? noteName(point->freq) : "silent";
				line += "  [" + std::to_string(slot + 1) + "] " + cell;
			}
			if (line != last) print(line);  // Only changes, so that the log stays readable
			last = line;
		}
	}  // ~Hub stops the worker and tells onPlayer that everyone left
	rtc::Cleanup().wait_for(std::chrono::seconds(2));
	return 0;
}
