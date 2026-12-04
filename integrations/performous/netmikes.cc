// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "netmikes.hh"

#include "hub.hh"

#include "analyzer.hh"
#include "audio.hh"
#include "configuration.hh"
#include "log.hh"
#include "microphones.hh"

#include <rtc/rtc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace netmike {

namespace {
	/// A pitch frame captured longer ago than this counts as silence: the phone has stopped sending.
	constexpr std::int64_t kStaleUs = 250'000;
	/// Analyzer needs a sample rate, though a remote one never analyses any audio.
	constexpr double kUnusedRate = 48000.0;

	struct State {
		// The hub, shared with the microphones' remote sources, which run on the singing engine's thread
		std::mutex hubMutex;
		std::shared_ptr<Hub> hub;
		// Main thread only
		bool running = false;            ///< hub is set
		std::size_t slots = 0;           ///< What the hub was last set to
		std::size_t failedSlots = 0;     ///< The hub failed to start for this setting; not retried until it changes
		bool everStarted = false;
		std::string pairingCode;         ///< Normalised. One per run of the game, so turning Net Mike off and on
		                                 ///< again does not make every phone scan a new code.
		std::string hubName;
		std::vector<std::uint32_t> reserved;  ///< What the hub was last told the other microphones show
		std::optional<std::size_t> announced;  ///< The number of network players last logged as accepted
	};
	State& state() {
		static State s;
		return s;
	}

	std::shared_ptr<Hub> currentHub() {
		State& s = state();
		std::lock_guard<std::mutex> l(s.hubMutex);
		return s.hub;
	}

	std::string hostName() {
		std::string name;
#ifndef _WIN32
		char host[256] = {};
		if (gethostname(host, sizeof host - 1) == 0) name = host;
#endif
		name = sanitiseName(name, 40);
		return name.empty() ? "Performous" : name;
	}

	void log(std::string const& line) {
		// Per-connection statistics come every few seconds: keep them out of the default log level
		if (line.find(" stats: ") != std::string::npos) SpdLogger::debug(LogSystem::AUDIO, "Net Mike: {}", line);
		else SpdLogger::info(LogSystem::AUDIO, "Net Mike: {}", line);
	}

	/// Logs how many network players are accepted, at the first call and whenever that changes: "Disabled" for none
	/// (the setting is Off, the hub failed to start, or the hardware microphones leave no room).
	void announce(State& s, std::size_t players) {
		if (s.announced == players) return;
		s.announced = players;
		if (players == 0) SpdLogger::notice(LogSystem::AUDIO, "Network Microphones: Disabled");
		else SpdLogger::notice(LogSystem::AUDIO, "Network Microphones: Accepting up to {} network players", players);
	}

	/// The hub's HubOptions::onPlayer: from its worker thread.
	void playerEvent(std::size_t, std::string const& name, bool joined) {
		SpdLogger::notice(LogSystem::AUDIO, "Network Player \"{}\" {} the game", name, joined ? "joined" : "left");
	}

	/// The microphone for a slot: reports the newest pitch its phone sent, if recent.
	Analyzer::RemoteSource remoteSource(std::size_t slot) {
		return [slot]() -> std::optional<Analyzer::RemoteTone> {
			auto hub = currentHub();
			if (!hub) return std::nullopt;
			auto const point = hub->latestPitch(slot);
			if (!point || nowUs() - point->hubUs > kStaleUs || point->freq <= 0.0f) return std::nullopt;
			return Analyzer::RemoteTone{point->freq, point->stableDb};
		};
	}

	/// The colour of a slot with no phone yet: grey
	constexpr std::uint32_t kNoPhoneColour = 0x808080;

	/// 0xRRGGBB (sRGB), as a microphone colour is shown (Color holds linear RGB).
	std::uint32_t toRgb(Color const& colour) {
		auto byte = [](float linear) {
			float const v = linear <= 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
			return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
		};
		return byte(colour.r) << 16 | byte(colour.g) << 8 | byte(colour.b);
	}

	/// The colours the other (hardware) microphones show.
	std::vector<std::uint32_t> hardwareColours(Audio& audio) {
		std::vector<std::uint32_t> colours;
		for (auto const& a: audio.analyzers()) if (!a.isRemote()) colours.push_back(toRgb(getMicrophoneColor(a.getId())));
		return colours;
	}

	/// How many of `wanted` microphones fit beside the hardware ones.
	std::size_t slotsFor(std::size_t wanted, std::size_t hardware) {
		return std::min(wanted, AUDIO_MAX_ANALYZERS > hardware ? AUDIO_MAX_ANALYZERS - hardware : std::size_t{0});
	}

	/// Puts the remote microphones at the end of the analyzers, one per slot, named after their colour as "#rrggbb":
	/// a connected phone's own (the hub has kept it apart from the other microphones' colours), else a grey that no
	/// other microphone looks like. A microphone's colour cannot change, so changing one replaces them all; that is
	/// safe here, in the main menu.
	void syncAnalyzers(Audio& audio, std::size_t count, Hub const* hub) {
		auto& analyzers = audio.analyzers();
		std::vector<std::string> current;
		for (auto const& a: analyzers) if (a.isRemote()) current.push_back(a.getId());
		std::vector<std::uint32_t> shown = hardwareColours(audio);
		std::vector<std::optional<std::uint32_t>> colours(count);
		for (std::size_t slot = 0; hub && slot < count; ++slot) {
			colours[slot] = parseColour(hub->slotColour(slot));
			if (colours[slot]) shown.push_back(*colours[slot]);
		}
		std::vector<std::string> ids;
		for (auto& colour: colours) {
			if (!colour) shown.push_back(*(colour = distinctColour(kNoPhoneColour, shown)));
			ids.push_back(formatColour(*colour));
		}
		if (ids == current) return;
		// Ours are always the last: hardware microphones are only created when the audio system starts
		while (!analyzers.empty() && analyzers.back().isRemote()) analyzers.pop_back();
		for (std::size_t slot = 0; slot < ids.size(); ++slot) {
			analyzers.emplace_back(kUnusedRate, ids[slot]);
			analyzers.back().setRemoteSource(remoteSource(slot));
		}
		std::string list;
		for (auto const& id: ids) list += (list.empty() ? "" : ", ") + id;
		SpdLogger::info(LogSystem::AUDIO, "Net Mike: {} microphone(s){}{}", ids.size(), list.empty() ? "" : ": ", list);
	}
}

void updateMicrophones(Audio& audio) {
	State& s = state();
	std::size_t const wanted = std::min<std::size_t>(config["audio/net_mikes"].ui(), Hub::kMaxSlots);
	if (wanted != s.failedSlots) s.failedSlots = 0;
	if (wanted == 0 || wanted == s.failedSlots) {
		syncAnalyzers(audio, 0, nullptr);
		if (s.running) {
			std::shared_ptr<Hub> old;
			{
				std::lock_guard<std::mutex> l(s.hubMutex);
				old.swap(s.hub);
			}
			old.reset();  // Joins the hub's thread
			s.running = false;
			s.slots = 0;
		}
		announce(s, 0);
		return;
	}
	auto const reserved = hardwareColours(audio);
	std::size_t const count = slotsFor(wanted, reserved.size());
	if (count < wanted && count != s.slots)
		SpdLogger::warn(LogSystem::AUDIO, "Net Mike: room for only {} of {} microphones beside the others", count, wanted);
	if (!s.running) {
		if (s.pairingCode.empty()) {
			s.pairingCode = generatePairingCode();
			s.hubName = hostName();
		}
		SpdLogger::info(LogSystem::AUDIO, "Net Mike version {}", netmike::version());
		HubOptions options;
		options.pairingCode = s.pairingCode;
		options.initialSlots = count;
		options.reservedColours = reserved;
		options.log = log;
		options.onPlayer = playerEvent;
		try {
			auto hub = std::make_shared<Hub>(std::move(options));
			std::lock_guard<std::mutex> l(s.hubMutex);
			s.hub = std::move(hub);
		} catch (std::exception const& e) {
			SpdLogger::error(LogSystem::AUDIO, "Net Mike: could not start, exception={}", e.what());
			s.failedSlots = wanted;
			syncAnalyzers(audio, 0, nullptr);
			return;
		}
		s.running = true;
		s.everStarted = true;
		s.slots = count;
		s.reserved = reserved;
	}
	auto hub = currentHub();
	if (reserved != s.reserved) {
		hub->setReservedColours(reserved);
		s.reserved = reserved;
	}
	if (count != s.slots) {
		hub->setSlotCount(count);
		s.slots = count;
	}
	syncAnalyzers(audio, count, hub.get());
	announce(s, count);
}

void shutdownHub() {
	State& s = state();
	std::shared_ptr<Hub> old;
	{
		std::lock_guard<std::mutex> l(s.hubMutex);
		old.swap(s.hub);
	}
	old.reset();
	s.running = false;
	s.slots = 0;
	if (s.everStarted) rtc::Cleanup().wait_for(std::chrono::seconds(2));
}

std::optional<MenuNotice> menuNotice() {
	State const& s = state();
	if (!s.running || s.slots == 0) return std::nullopt;
	return MenuNotice{formatPairingCode(s.pairingCode), pairingUri({s.pairingCode, s.hubName})};
}

}  // namespace netmike
