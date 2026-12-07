// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// The C API (netmike.h) over the hub library. Nothing but translation: what a hub does is in hub.cc.
#include "netmike.h"

#include "hub.hh"
#include "protocol.hh"

#include <qrcodegen.hpp>
#include <rtc/rtc.hpp>  // Only for rtc::Cleanup()

#include <algorithm>
#include <cfenv>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

// Other languages copy these layouts by hand, so they must not move
static_assert(sizeof(netmike_pitch) == 16 && offsetof(netmike_pitch, freq) == 8 && offsetof(netmike_pitch, level_db) == 12);
static_assert(sizeof(netmike_slot) == 408 && offsetof(netmike_slot, rtt_ms) == 16 && offsetof(netmike_slot, name) == 24
	&& offsetof(netmike_slot, status) == 152);
static_assert(NETMIKE_MAX_SLOTS == netmike::Hub::kMaxSlots);
static_assert(NETMIKE_WAITING == static_cast<int>(netmike::SlotState::Waiting)
	&& NETMIKE_CONNECTING == static_cast<int>(netmike::SlotState::Connecting)
	&& NETMIKE_AUTHENTICATING == static_cast<int>(netmike::SlotState::Authenticating)
	&& NETMIKE_NEGOTIATING == static_cast<int>(netmike::SlotState::Negotiating)
	&& NETMIKE_CONNECTED == static_cast<int>(netmike::SlotState::Connected));
static_assert(NETMIKE_ANALYZER_PERFORMOUS == static_cast<int>(netmike::PitchAnalyzer::Performous)
	&& NETMIKE_ANALYZER_USDX == static_cast<int>(netmike::PitchAnalyzer::Usdx)
	&& NETMIKE_ANALYZER_VOCALUXE == static_cast<int>(netmike::PitchAnalyzer::Vocaluxe));

struct netmike_hub {
	std::string code;  // Normalised

	std::mutex logMutex;
	std::deque<std::string> log;

	// The hub's snapshot holds seconds of pitch history, so it is copied once for all slots, not for every call
	std::mutex viewMutex;
	netmike::HubView view;
	std::int64_t viewUs = 0;

	std::unique_ptr<netmike::Hub> hub;  // Last: stopped first, while the log it writes to is still there
};

namespace {
	constexpr std::size_t kMaxLogLines = 1000;
	constexpr std::int64_t kViewIntervalUs = 50'000;  // How often the hub makes a new snapshot

	std::mutex g_hubsMutex;
	int g_hubs = 0;  // Hubs that exist: libdatachannel's global threads are stopped after the last one

	/// Turns floating-point traps off for one call. Free Pascal and Delphi turn them on, and threads started meanwhile
	/// inherit them, so ordinary C++ arithmetic (0.0 / 0.0 is NaN) would kill the game with SIGFPE.
	class NoFloatTraps {
	  public:
		NoFloatTraps() { std::feholdexcept(&m_env); }
		~NoFloatTraps() { std::fesetenv(&m_env); }
		NoFloatTraps(NoFloatTraps const&) = delete;
		NoFloatTraps& operator=(NoFloatTraps const&) = delete;
	  private:
		std::fenv_t m_env;
	};

	/// Runs f as the body of a C function: no exception may leave it.
	template <typename Result, typename F> Result guarded(Result failed, F&& f) noexcept {
		NoFloatTraps traps;
		try { return f(); } catch (...) { return failed; }
	}

	/// As netmike.h says: cut to fit, at a character boundary, always terminated. Returns the whole length.
	std::int32_t copyOut(std::string_view text, char* buffer, std::int32_t size) {
		if (buffer && size > 0) {
			std::size_t n = std::min(text.size(), static_cast<std::size_t>(size) - 1);
			if (n < text.size()) while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
			std::memcpy(buffer, text.data(), n);
			buffer[n] = '\0';
		}
		return static_cast<std::int32_t>(text.size());
	}

	std::string pairingUri(netmike_hub const& h, char const* hubName) {
		return netmike::pairingUri({h.code, netmike::sanitiseName(hubName ? hubName : "", 40)});
	}

	/// "ADDRESS[:PORT]", an IPv6 address with a port in brackets
	std::pair<std::string, std::uint16_t> parsePeer(std::string const& text) {
		std::string host = text, port;
		bool const bracketed = text.front() == '[';
		std::size_t const colon = bracketed ? text.find(']') : text.find(':');
		if (bracketed) {
			if (colon == std::string::npos) throw std::invalid_argument("Bad address of a phone: " + text);
			host = text.substr(1, colon - 1);
			port = text.substr(colon + 1);
		} else if (colon != std::string::npos && text.find(':', colon + 1) == std::string::npos) {
			host = text.substr(0, colon);
			port = text.substr(colon);
		}  // Else no port: an IPv4 address, or an IPv6 address without brackets
		if (!netmike::isLocalAddress(host))
			throw std::invalid_argument("Not a numeric address on the local network: " + text);
		if (port.empty()) return {host, netmike::kDefaultPort};
		unsigned long number = 0;
		bool const digits = port.size() >= 2 && port.size() <= 6 && port.front() == ':'
			&& port.find_first_not_of("0123456789", 1) == std::string::npos;
		if (digits) number = std::stoul(port.substr(1));
		if (number < 1 || number > 65535) throw std::invalid_argument("Bad port in the address of a phone: " + text);
		return {host, static_cast<std::uint16_t>(number)};
	}

	void hubGone() {
		std::lock_guard<std::mutex> l(g_hubsMutex);
		// Started again by itself if another hub is created
		if (--g_hubs == 0) rtc::Cleanup().wait_for(std::chrono::seconds(2));
	}
}

extern "C" {

int32_t NETMIKE_CALL netmike_api_version(void) { return NETMIKE_API_VERSION; }

netmike_hub* NETMIKE_CALL netmike_create(char const* pairing_code, int32_t analyzer, int32_t slots, uint32_t flags,
	char const* peers, char* error, int32_t error_size)
{
	copyOut("", error, error_size);
	return guarded<netmike_hub*>(nullptr, [&]() -> netmike_hub* {
		try {
			if (analyzer < NETMIKE_ANALYZER_PERFORMOUS || analyzer > NETMIKE_ANALYZER_VOCALUXE)
				throw std::invalid_argument("Unknown pitch analysis: " + std::to_string(analyzer));
			if (slots < 0 || slots > NETMIKE_MAX_SLOTS)
				throw std::invalid_argument("The number of slots must be 0 to " + std::to_string(NETMIKE_MAX_SLOTS));
			if (flags & ~(NETMIKE_NO_MDNS | NETMIKE_NO_SCAN)) throw std::invalid_argument("Unknown flags");

			auto h = std::make_unique<netmike_hub>();
			auto code = netmike::normalisePairingCode(pairing_code && *pairing_code ? pairing_code : netmike::generatePairingCode());
			if (!code) throw std::invalid_argument("Not a pairing code");
			h->code = *code;

			netmike::HubOptions options;
			options.pairingCode = h->code;
			options.analyzer = static_cast<netmike::PitchAnalyzer>(analyzer);
			options.initialSlots = static_cast<std::size_t>(slots);
			options.mdns = !(flags & NETMIKE_NO_MDNS);
			options.scanFallback = !(flags & NETMIKE_NO_SCAN);
			std::string_view rest = peers ? peers : "";
			while (!rest.empty()) {
				std::size_t const comma = std::min(rest.find(','), rest.size());
				std::string peer(rest.substr(0, comma));
				rest.remove_prefix(std::min(comma + 1, rest.size()));
				peer.erase(0, peer.find_first_not_of(' '));
				peer.erase(peer.find_last_not_of(' ') + 1);
				if (!peer.empty()) options.manualPeers.push_back(parsePeer(peer));
			}
			options.log = [&owner = *h](std::string const& line) {
				if (line.empty()) return;  // netmike_next_log() returning 0 means there is none
				std::lock_guard<std::mutex> l(owner.logMutex);
				if (owner.log.size() >= kMaxLogLines) owner.log.pop_front();
				owner.log.push_back(line);
			};

			{
				std::lock_guard<std::mutex> l(g_hubsMutex);
				++g_hubs;
			}
			try {
				h->hub = std::make_unique<netmike::Hub>(std::move(options));
			} catch (...) {
				hubGone();
				throw;
			}
			return h.release();
		} catch (std::exception const& e) {
			copyOut(e.what(), error, error_size);
			return nullptr;
		}
	});
}

void NETMIKE_CALL netmike_destroy(netmike_hub* hub) {
	if (!hub) return;
	guarded(0, [&] {
		delete hub;
		hubGone();
		return 0;
	});
}

void NETMIKE_CALL netmike_set_slots(netmike_hub* hub, int32_t slots) {
	if (!hub) return;
	guarded(0, [&] {
		hub->hub->setSlotCount(static_cast<std::size_t>(std::clamp<std::int32_t>(slots, 0, NETMIKE_MAX_SLOTS)));
		return 0;
	});
}

int32_t NETMIKE_CALL netmike_latest_pitch(netmike_hub* hub, int32_t slot, netmike_pitch* pitch) {
	if (!pitch) return 0;
	*pitch = netmike_pitch{0, 0.0f, -200.0f};
	if (!hub || slot < 0) return 0;
	return guarded<std::int32_t>(0, [&] {
		auto const p = hub->hub->latestPitch(static_cast<std::size_t>(slot));
		if (!p) return 0;
		// The clock offset is an estimate, so a frame can seem to be from just ahead of now
		pitch->age_us = std::max<std::int64_t>(0, netmike::nowUs() - p->hubUs);
		pitch->freq = p->freq;
		pitch->level_db = p->stableDb;
		return 1;
	});
}

int32_t NETMIKE_CALL netmike_slot_info(netmike_hub* hub, int32_t slot, netmike_slot* info) {
	if (!info) return 0;
	std::memset(info, 0, sizeof *info);
	info->state = NETMIKE_WAITING;
	info->analyzer = NETMIKE_ANALYZER_UNKNOWN;
	info->colour = -1;
	info->rtt_ms = info->age_ms = -1.0f;
	if (!hub || slot < 0) return 0;
	return guarded<std::int32_t>(0, [&] {
		std::lock_guard<std::mutex> l(hub->viewMutex);
		std::int64_t const now = netmike::nowUs();
		if (hub->viewUs == 0 || now - hub->viewUs >= kViewIntervalUs) {
			hub->view = hub->hub->view();
			hub->viewUs = now;
		}
		if (static_cast<std::size_t>(slot) >= hub->view.slots.size()) return 0;
		netmike::SlotView const& s = hub->view.slots[static_cast<std::size_t>(slot)];
		info->state = static_cast<std::int32_t>(s.state);
		if (s.analyzer) info->analyzer = static_cast<std::int32_t>(*s.analyzer);
		info->muted = s.muted ? 1 : 0;
		if (auto const rgb = netmike::parseColour(s.colour)) info->colour = static_cast<std::int32_t>(*rgb);
		if (s.rttMs) info->rtt_ms = static_cast<float>(*s.rttMs);
		if (s.ageMs) info->age_ms = static_cast<float>(*s.ageMs);
		copyOut(s.playerName, info->name, sizeof info->name);
		copyOut(s.status, info->status, sizeof info->status);
		return 1;
	});
}

int32_t NETMIKE_CALL netmike_pairing_code(netmike_hub* hub, char* buffer, int32_t size) {
	copyOut("", buffer, size);
	if (!hub) return -1;
	return guarded<std::int32_t>(-1, [&] { return copyOut(netmike::formatPairingCode(hub->code), buffer, size); });
}

int32_t NETMIKE_CALL netmike_pairing_uri(netmike_hub* hub, char const* hub_name, char* buffer, int32_t size) {
	copyOut("", buffer, size);
	if (!hub) return -1;
	return guarded<std::int32_t>(-1, [&] { return copyOut(pairingUri(*hub, hub_name), buffer, size); });
}

int32_t NETMIKE_CALL netmike_pairing_qr(netmike_hub* hub, char const* hub_name, uint8_t* modules, int32_t size) {
	if (!hub) return -1;
	return guarded<std::int32_t>(-1, [&] {
		auto const qr = qrcodegen::QrCode::encodeText(pairingUri(*hub, hub_name).c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
		int const n = qr.getSize();
		if (modules && size >= n * n)
			for (int y = 0; y < n; ++y)
				for (int x = 0; x < n; ++x) *modules++ = qr.getModule(x, y) ? 1 : 0;
		return n;
	});
}

int32_t NETMIKE_CALL netmike_next_log(netmike_hub* hub, char* buffer, int32_t size) {
	copyOut("", buffer, size);
	if (!hub) return 0;
	return guarded<std::int32_t>(0, [&] {
		std::string line;
		{
			std::lock_guard<std::mutex> l(hub->logMutex);
			if (hub->log.empty()) return 0;
			line = std::move(hub->log.front());
			hub->log.pop_front();
		}
		return copyOut(line, buffer, size);
	});
}

}  // extern "C"
