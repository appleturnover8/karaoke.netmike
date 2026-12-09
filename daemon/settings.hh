// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// netmiked's settings (from its configuration file and the command line) and its saved pairing code.

#include "protocol.hh"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace netmike {

struct Settings {
	std::size_t mics = 2;
	double gainDb = 14.0;  ///< Phones send their microphone unprocessed, which is quiet. As Performous: 5 times
	int bufferMs = 40;     ///< HubOptions::audioBufferMs
	std::string name;      ///< What the pairing QR code calls this computer
	bool mdns = true;
	bool scan = false;     ///< HubOptions::scanFallback. Off: a daemon with a free microphone would scan for ever
	std::vector<std::pair<std::string, std::uint16_t>> peers;

	/// Sets one from text, as in the configuration file. Throws std::invalid_argument saying what is wrong.
	void set(std::string const& key, std::string const& value);
	/// Reads "key = value" lines; # starts a comment. Throws std::runtime_error if it cannot.
	void load(std::string const& path);
};

/// $XDG_CONFIG_HOME/netmike/netmiked.conf (~/.config/...)
std::string defaultConfigPath();

/// The pairing code is kept, unlike a game's, so that a phone (or a printed QR code) that has it can go on using it. In
/// $XDG_STATE_HOME/netmike/pairing-code (~/.local/state/...), which only the user can read.
std::string pairingCodePath();
/// Nothing if none is saved, or what is there is not one
std::optional<std::string> loadPairingCode();
/// Throws std::runtime_error if it cannot
void savePairingCode(std::string const& code);

}  // namespace netmike
