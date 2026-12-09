// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "settings.hh"

#include "hub.hh"
#include "voice_buffer.hh"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace netmike {

namespace {
	std::string trim(std::string const& s) {
		auto const first = s.find_first_not_of(" \t\r");
		return first == std::string::npos ? "" : s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
	}

	double number(std::string const& value, double min, double max) {
		std::size_t used = 0;
		double v = 0.0;
		try { v = std::stod(value, &used); } catch (std::exception const&) { used = 0; }
		if (used == 0 || used != value.size() || !(v >= min && v <= max))
			throw std::invalid_argument("must be a number from " + std::to_string(std::lround(min)) + " to " + std::to_string(std::lround(max)));
		return v;
	}

	long wholeNumber(std::string const& value, long min, long max) {
		double const v = number(value, static_cast<double>(min), static_cast<double>(max));
		if (v != std::floor(v)) throw std::invalid_argument("must be a whole number");
		return std::lround(v);
	}

	bool yesNo(std::string const& value) {
		if (value == "yes" || value == "true" || value == "on") return true;
		if (value == "no" || value == "false" || value == "off") return false;
		throw std::invalid_argument("must be yes or no");
	}

	std::pair<std::string, std::uint16_t> peer(std::string const& value) {
		std::string const host = hostOf(value);
		if (!isLocalAddress(host)) throw std::invalid_argument("must be a numeric local-network address, with a port or without");
		std::string const rest = value.substr(value.front() == '[' ? value.find(']') + 1 : host.size());
		if (rest.empty()) return {host, kDefaultPort};
		if (rest.front() != ':') throw std::invalid_argument("has something other than a port after the address");
		return {host, static_cast<std::uint16_t>(wholeNumber(rest.substr(1), 1, 65535))};
	}

	std::filesystem::path userDirectory(char const* variable, char const* below) {
		// Relative paths there are to be ignored, says the XDG specification
		if (char const* dir = std::getenv(variable); dir && *dir == '/') return std::filesystem::path(dir) / "netmike";
		char const* home = std::getenv("HOME");
		if (!home || *home != '/') throw std::runtime_error("HOME is not set");
		return std::filesystem::path(home) / below / "netmike";
	}
}

void Settings::set(std::string const& key, std::string const& value) {
	try {
		if (key == "mics") mics = static_cast<std::size_t>(wholeNumber(value, 1, Hub::kMaxSlots));
		else if (key == "gain") gainDb = number(value, -40, 40);
		else if (key == "buffer") bufferMs = static_cast<int>(wholeNumber(value, VoiceBuffer::kMinTargetMs, VoiceBuffer::kMaxTargetMs));
		else if (key == "name") name = value;
		else if (key == "mdns") mdns = yesNo(value);
		else if (key == "scan") scan = yesNo(value);
		else if (key == "peer") peers.push_back(peer(value));
		else throw std::invalid_argument("is not a setting");
	} catch (std::invalid_argument const& e) {
		throw std::invalid_argument(key + " " + e.what());
	}
}

void Settings::load(std::string const& path) {
	std::ifstream in(path);
	if (!in) throw std::runtime_error("cannot read " + path);
	std::string line;
	for (int n = 1; std::getline(in, line); ++n) {
		line = trim(line);
		if (line.empty() || line.front() == '#') continue;
		auto const equals = line.find('=');
		try {
			if (equals == std::string::npos) throw std::invalid_argument("expected \"setting = value\"");
			set(trim(line.substr(0, equals)), trim(line.substr(equals + 1)));
		} catch (std::invalid_argument const& e) {
			throw std::runtime_error(path + ", line " + std::to_string(n) + ": " + e.what());
		}
	}
}

std::string defaultConfigPath() { return userDirectory("XDG_CONFIG_HOME", ".config") / "netmiked.conf"; }

std::string pairingCodePath() { return userDirectory("XDG_STATE_HOME", ".local/state") / "pairing-code"; }

std::optional<std::string> loadPairingCode() {
	std::ifstream in(pairingCodePath());
	std::string line;
	if (!std::getline(in, line)) return std::nullopt;
	return normalisePairingCode(trim(line));
}

void savePairingCode(std::string const& code) {
	std::filesystem::path const path = pairingCodePath();
	std::filesystem::create_directories(path.parent_path());
	// Written beside it and renamed, so that there is always a whole one
	std::string const part = path.string() + ".part";
	::unlink(part.c_str());
	int const fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
	std::string const text = formatPairingCode(code) + "\n";
	bool ok = fd >= 0 && ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
	int error = errno;
	if (fd >= 0) ::close(fd);
	if (ok && ::rename(part.c_str(), path.c_str()) != 0) { ok = false; error = errno; }
	if (!ok) throw std::runtime_error("cannot save the pairing code to " + path.string() + ": " + std::strerror(error));
}

}  // namespace netmike
