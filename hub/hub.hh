// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// The Performous side of Net Mike: owns the slots, finds phones, connects out to them, authenticates them and
// collects their pitch data. No UI code here, so this can move into the game.
//
// Threading: one worker thread owns all connection state. libdatachannel and mDNS callbacks only queue work for
// it, and it publishes a snapshot (view()) for the UI. No lock is ever held while calling into libdatachannel.
// Audio from phones in audio mode is decoded on the worker and buffered (voice_buffer.hh) for mixAudio() or
// readAudio(), which an audio callback calls; the buffers have their own lock, held only briefly.

#include "colour_spacing.hh"
#include "protocol.hh"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace netmike {

/// A phone gets a slot once it has authenticated. Until then a free slot only shows the attempt to connect to it.
enum class SlotState {
	Waiting,         ///< Free: no phone assigned
	Connecting,      ///< Opening the signalling WebSocket
	Authenticating,  ///< Proving knowledge of the pairing code, both ways
	Negotiating,     ///< Setting up the WebRTC peer connection
	Connected        ///< Data channels open
};
char const* toString(SlotState state);

/// How much a log line matters (HubOptions::logWithLevel)
enum class LogLevel {
	Detail,   ///< For finding out what went wrong: each handshake step, statistics every 5 s, mDNS, a failure repeated
	Info,     ///< What a person running the game would want to see: phones found, joining, muted, leaving; hub start, stop
	Problem   ///< A phone could not connect (once for each reason), mDNS unavailable, a refused address
};
char const* toString(LogLevel level);

struct PitchPoint {
	std::int64_t hubUs = 0;  ///< Capture time mapped onto the hub's clock
	float freq = 0.0f;       ///< Hz, 0 = no tone
	float stableDb = -200.0f;
};

struct SlotView {
	std::size_t index = 0;
	SlotState state = SlotState::Waiting;
	std::string status;      ///< One line for humans
	std::string address;     ///< host:port of the phone
	std::string playerName;
	std::string colour;
	std::optional<double> rttMs;     ///< Round trip of the control channel (best recent sample)
	std::optional<double> ageMs;     ///< How old pitch frames are on arrival, capture to receipt
	std::uint64_t frames = 0, lost = 0;
	std::optional<PitchPoint> last;
	std::vector<PitchPoint> history;  ///< Oldest first, the last ~10 s
	SendMode requested = SendMode::Pitch;  ///< What this slot asks its phone to send
	std::optional<SendMode> sending;       ///< What the phone says it is sending (nullopt: not told yet)
	std::optional<PitchAnalyzer> analyzer; ///< The pitch analysis the phone says it runs (nullopt: not told yet)
	bool muted = false;                    ///< The phone is muted: sending nothing
	std::uint64_t audioPackets = 0, audioLost = 0;
	std::uint64_t audioUnderruns = 0;      ///< How often the audio ran out: HubOptions::audioBufferMs is too short
	std::optional<double> audioDb;         ///< Level of the received audio, while some arrives
};

struct HubView {
	std::size_t slotCount = 0;
	std::vector<SlotView> slots;  ///< One per configured slot
	std::string pairingCode;      ///< Formatted for display
	std::string discovery;        ///< Discovery status line, with the fallback network scan's if it has run
	std::size_t peersKnown = 0;
};

struct HubOptions {
	std::string pairingCode;  ///< Normalised (see normalisePairingCode)
	std::vector<std::pair<std::string, std::uint16_t>> manualPeers;  ///< Numeric addresses, used besides mDNS
	bool mdns = true;
	/// FALLBACK ONLY: whether the hub may scan the local network for phones by itself when mDNS does not find them.
	/// Scanning a network is not what good software does (see network_scan.hh), so this is a last resort, logged
	/// every time it runs. It runs only while (a) at least one slot is free and (b) mDNS has found no phone at all
	/// (mDNS off, unavailable on this platform, or blocked by the network): first kScanFirstDelay (10 s) after that
	/// began, then 30 s, 1 minute, and every 2 minutes after the scan before, for as long as both still hold. It tries
	/// TCP port 47300 on the private IPv4 networks this computer is on; the hub then connects to whatever answered
	/// as it would to a phone mDNS found, and drops (for 10 minutes) anything that does not answer as a Net Mike.
	/// false: never scan by itself; Hub::scanNow() still does.
	bool scanFallback = true;
	/// The pitch analysis phones are asked to run (see PitchAnalyzer in protocol.hh): the game's own, so a phone
	/// scores as its wired microphones do. Performous (the default), Usdx (UltraStar Deluxe) or Vocaluxe. A phone
	/// that cannot run it (an older app) goes on with Performous'; SlotView::analyzer says which one each phone runs.
	PitchAnalyzer analyzer = PitchAnalyzer::Performous;
	/// Jitter buffer for phones in audio mode, in ms (20 to 300): how much to queue before playing. Shorter means less
	/// delay, and gaps in the sound when the network holds packets back for longer than this.
	int audioBufferMs = 60;
	std::size_t initialSlots = 0;  ///< 0 = not accepting Net Mikes, the default
	/// Colours (0xRRGGBB) that other microphones already show. A phone that asks for a colour too like one of these,
	/// or like another phone's, is given the nearest colour that is not (see distinctColour).
	std::vector<std::uint32_t> reservedColours;
	std::function<void(std::string const&)> log;  ///< Every log line. Called from the worker and discovery threads
	/// Every log line with how much it matters, for a game that shows only some (LogLevel::Detail is most of them).
	/// When set, called instead of log; from the same threads.
	std::function<void(LogLevel, std::string const&)> logWithLevel;
	/// A phone's player joined (said hello) or left (its connection ended, or the hub stopped). Called from the worker
	/// thread; slot is 0-based.
	std::function<void(std::size_t slot, std::string const& playerName, bool joined)> onPlayer;
};

class Hub {
  public:
	/// As many as Performous has microphones (AUDIO_MAX_ANALYZERS)
	static constexpr std::size_t kMaxSlots = 11;
	/// For a phone that asks for no colour, or not as "#rrggbb": blue
	static constexpr std::uint32_t kDefaultColour = 0x0000FF;
	explicit Hub(HubOptions options);
	~Hub();
	Hub(Hub const&) = delete;
	Hub& operator=(Hub const&) = delete;
	/// How many Net Mikes to accept at once. Lowering it disconnects the highest slots.
	void setSlotCount(std::size_t count);
	/// Replaces HubOptions::reservedColours, for phones that connect from now on.
	void setReservedColours(std::vector<std::uint32_t> colours);
	/// What the phone in slot (0-based) should send; kept for the slot, so a phone that connects later gets it too.
	/// SendMode::Idle: nothing, while the game has no use for it; the phone may turn its microphone off, and take a
	/// moment to turn it on again. A phone that does not know that mode (an older app) is
	/// asked for pitch instead, never left sending its voice; latestPitch() returns nothing all the same.
	void setMode(std::size_t slot, SendMode mode);
	/// Mixes the audio of every phone in audio mode into out (overwritten): mono, kAudioRate. Silence while there is
	/// none. Call from the audio output callback; safe from any one thread.
	void mixAudio(float* out, std::size_t frames);
	/// The audio of the phone in slot (0-based) alone, into out (overwritten): mono, kAudioRate. Silence while it sends
	/// none. Instead of mixAudio(), not besides it: both take the audio they return. Safe from any one thread per slot.
	void readAudio(std::size_t slot, float* out, std::size_t frames);
	/// Runs the fallback network scan now (see HubOptions::scanFallback), unless one is running, whatever mDNS has
	/// found: for a game's "Find microphones" button, when a phone is waiting and has not been found. Logged.
	void scanNow();
	/// The latest snapshot, at most ~50 ms old.
	HubView view() const;
	/// The newest pitch frame of the phone in slot (0-based), if it has a connected phone that has sent any since it
	/// last connected or unmuted. Cheap, unlike view(): for calling from the game's scoring thread every timestep.
	std::optional<PitchPoint> latestPitch(std::size_t slot) const;
	/// The colour ("#rrggbb") given to the phone in slot (0-based); empty until a phone there has said hello.
	/// Cheap, like latestPitch().
	std::string slotColour(std::size_t slot) const;
  private:
	struct Impl;
	std::unique_ptr<Impl> self;
};

}  // namespace netmike
