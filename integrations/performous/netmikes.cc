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
	/// How loud a phone's voice is played: as Analyzer::output() plays a wired microphone, since the phone sends its
	/// microphone unprocessed too (no automatic gain control).
	constexpr float kVoiceGain = 5.0f;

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
		std::vector<std::string> colours;     ///< Hub::slotColour() of each slot, when the microphones last got theirs
		std::optional<std::size_t> announced;  ///< The number of network players last logged as accepted
		std::optional<SendMode> mode;    ///< What the phones were last asked to send
		std::size_t modeSlots = 0;       ///< To how many slots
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

	/// Plays the phones that send their voice, for Audio::setPassThroughSource(): Hub::mixAudio() gives mono at
	/// kAudioRate, and Performous wants stereo at its output's rate. Only the audio output callback calls it.
	class VoicePlayer {
	  public:
		void operator()(float* begin, float* end, double rate) {
			auto const frames = static_cast<std::size_t>(end - begin) / 2;
			if (frames == 0 || rate <= 0.0) return;
			// Never wait in the audio callback. Holding hubMutex (rather than taking a copy of the hub) also means
			// the hub is never destroyed on this thread.
			State& s = state();
			std::unique_lock<std::mutex> l(s.hubMutex, std::try_to_lock);
			if (!l.owns_lock() || !s.hub) return;
			double const step = kAudioRate / rate;
			// Linear interpolation: the last frame reads m_in[k] and m_in[k + 1]
			auto const needed = static_cast<std::size_t>(m_pos + static_cast<double>(frames - 1) * step) + 2;
			if (needed > m_in.size()) {
				auto const have = m_in.size();
				m_in.resize(needed);
				s.hub->mixAudio(m_in.data() + have, needed - have);
			}
			l.unlock();
			for (std::size_t i = 0; i < frames; ++i) {
				double const p = m_pos + static_cast<double>(i) * step;
				auto const k = static_cast<std::size_t>(p);
				float const f = static_cast<float>(p - static_cast<double>(k));
				float const sample = kVoiceGain * (m_in[k] + f * (m_in[k + 1] - m_in[k]));
				begin[2 * i] += sample;
				begin[2 * i + 1] += sample;
			}
			m_pos += static_cast<double>(frames) * step;
			auto const used = std::min(static_cast<std::size_t>(m_pos), m_in.size());
			m_in.erase(m_in.begin(), m_in.begin() + static_cast<std::ptrdiff_t>(used));
			m_pos -= static_cast<double>(used);
		}
	  private:
		std::vector<float> m_in;  ///< Voice received and not yet played, at kAudioRate
		double m_pos = 0.0;       ///< Where in m_in the next output frame is
	};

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
	/// other microphone looks like. If there are as many as before, only their names change, which is safe on any screen;
	/// else they are all replaced, which is only safe in the main menu. colours: each slot's phone's, or none while it
	/// has no phone.
	void syncAnalyzers(Audio& audio, std::vector<std::optional<std::uint32_t>> colours) {
		auto& analyzers = audio.analyzers();
		std::vector<std::string> current;
		for (auto const& a: analyzers) if (a.isRemote()) current.push_back(a.getId());
		std::vector<std::uint32_t> shown = hardwareColours(audio);
		for (auto const& colour: colours) if (colour) shown.push_back(*colour);
		std::vector<std::string> ids;
		for (auto& colour: colours) {
			if (!colour) shown.push_back(*(colour = distinctColour(kNoPhoneColour, shown)));
			ids.push_back(formatColour(*colour));
		}
		if (ids == current) return;
		// Ours are always the last: hardware microphones are only created when the audio system starts
		if (ids.size() == current.size()) {
			std::size_t const first = analyzers.size() - ids.size();
			for (std::size_t slot = 0; slot < ids.size(); ++slot) analyzers[first + slot].setId(ids[slot]);
		} else {
			while (!analyzers.empty() && analyzers.back().isRemote()) analyzers.pop_back();
			for (std::size_t slot = 0; slot < ids.size(); ++slot) {
				analyzers.emplace_back(kUnusedRate, ids[slot]);
				analyzers.back().setRemoteSource(remoteSource(slot));
			}
		}
		std::string list;
		for (auto const& id: ids) list += (list.empty() ? "" : ", ") + id;
		SpdLogger::info(LogSystem::AUDIO, "Net Mike: {} microphone(s){}{}", ids.size(), list.empty() ? "" : ": ", list);
	}

	/// Hub::slotColour() of each slot
	std::vector<std::string> slotColours(Hub const& hub, std::size_t slots) {
		std::vector<std::string> colours;
		for (std::size_t slot = 0; slot < slots; ++slot) colours.push_back(hub.slotColour(slot));
		return colours;
	}

	/// Gives the microphones the colours the hub gave the phones (see syncAnalyzers).
	void showColours(Audio& audio, State& s, std::vector<std::string> slotColours) {
		std::vector<std::optional<std::uint32_t>> colours;
		for (auto const& colour: slotColours) colours.push_back(parseColour(colour));
		syncAnalyzers(audio, std::move(colours));
		s.colours = std::move(slotColours);
	}
}

void updateMicrophones(Audio& audio) {
	State& s = state();
	std::size_t const wanted = std::min<std::size_t>(config["audio/net_mikes"].ui(), Hub::kMaxSlots);
	if (wanted != s.failedSlots) s.failedSlots = 0;
	if (wanted == 0 || wanted == s.failedSlots) {
		syncAnalyzers(audio, {});
		if (s.running) {
			audio.setPassThroughSource({});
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
			syncAnalyzers(audio, {});
			return;
		}
		s.running = true;
		s.everStarted = true;
		s.slots = count;
		s.reserved = reserved;
		s.mode.reset();  // A new hub: every slot asks for pitch
		audio.setPassThroughSource(VoicePlayer());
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
	showColours(audio, s, slotColours(*hub, count));
	announce(s, count);
}

void updateColours(Audio& audio) {
	State& s = state();
	if (!s.running || audio.isSinging()) return;
	auto colours = slotColours(*currentHub(), s.slots);
	if (colours == s.colours) return;
	// After an audio restart ours are missing until the main menu: it adds them, in the right colours
	auto const& analyzers = audio.analyzers();
	auto const ours = std::count_if(analyzers.begin(), analyzers.end(), [](Analyzer const& a) { return a.isRemote(); });
	if (static_cast<std::size_t>(ours) != s.slots) return;
	showColours(audio, s, std::move(colours));
}

void updateSendMode(Audio& audio) {
	State& s = state();
	if (!s.running) return;
	bool const singing = audio.isSinging();
	SendMode mode = singing ? SendMode::Pitch : SendMode::Idle;  // Pitch while paused too: an idle phone may take a moment to resume
	// Only On sends voice: Singing Only plays the microphones during a song, when the phones send pitch, not voice
	auto const passThrough = static_cast<PassThroughMode>(config["audio/pass-through"].ui());
	if (passThrough == PassThroughMode::On && (!singing || audio.isPaused())) mode = SendMode::Audio;
	if (s.mode == mode && s.modeSlots == s.slots) return;
	auto hub = currentHub();
	for (std::size_t slot = 0; slot < s.slots; ++slot) hub->setMode(slot, mode);
	s.mode = mode;
	s.modeSlots = s.slots;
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
