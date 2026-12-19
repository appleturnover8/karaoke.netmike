// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// The phone side of Net Mike: listens for one hub at a time, authenticates it, answers its WebRTC offer, and streams
// what the hub asks for from the audio it is fed: pitch frames (for singing) from the pitch analysis the hub asks for,
// Performous' own Analyzer or UltraStar Deluxe's (see PitchAnalyzer), or the audio itself as Opus (for chatting). Muted, it sends nothing. Used by the phone app (through JNI).
//
// Threading: feed() is called from the audio capture thread. Network events run on an internal worker thread.
// status(), drainLog(), setMuted() and setHighBitrate() may be called from any thread.

#include "protocol.hh"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace netmike {

struct PhoneOptions {
	std::string code;       ///< Normalised pairing code
	std::string name = "Net Mike";
	std::string colour = "#0000ff";  ///< Requested, as "#rrggbb"; the hub may assign another
	std::uint16_t port = kDefaultPort;  ///< 0 = any free port
	double sampleRate = 48000.0;
	bool advertise = true;  ///< Advertise with mDNS from native code (Avahi builds only; Android uses NsdManager)
	bool muted = false;     ///< Start muted
	std::string serviceName;  ///< mDNS instance name (default: the player name)
};

struct PhoneStatus {
	enum class State { Listening, Handshaking, Streaming, Stopped };
	State state = State::Stopped;
	std::uint16_t port = 0;
	std::string hub;         ///< Address of the connected hub
	int slot = 0;            ///< Slot number the hub assigned (1-based), 0 = none yet
	std::string colour;      ///< Colour the hub assigned, as "#rrggbb"
	std::string error;       ///< Why the last session ended, if it failed
	SendMode mode = SendMode::Pitch;  ///< What the hub asked for (pitch until it asks otherwise)
	PitchAnalyzer analyzer = PitchAnalyzer::Performous;  ///< The pitch analysis the hub asked for
	bool muted = false;      ///< True: sending nothing, whatever the mode (idle mode sends nothing either)
	float freq = 0.0f;       ///< Latest detected pitch, Hz (0 = none)
	float stableDb = -200.0f;
	float peakDb = -200.0f;  ///< Input level
	bool tooQuiet = false;   ///< Pitch mode: a tone was found, but is not sent: quieter than setMinLevel()
	std::uint64_t framesSent = 0;        ///< Pitch frames
	std::uint64_t audioPacketsSent = 0;  ///< 20 ms Opus packets
};
char const* toString(PhoneStatus::State state);

class PhoneSession {
  public:
	/// Starts listening at once. Throws std::invalid_argument for a bad option, std::runtime_error if it cannot listen.
	explicit PhoneSession(PhoneOptions options);
	~PhoneSession();
	PhoneSession(PhoneSession const&) = delete;
	PhoneSession& operator=(PhoneSession const&) = delete;

	/// Mono samples at the configured rate. lastSampleUs: when the last sample was captured, on the nowUs() clock
	/// (CLOCK_MONOTONIC: Android's System.nanoTime() / AudioTimestamp, divided by 1000).
	void feed(float const* samples, std::size_t count, std::int64_t lastSampleUs);
	PhoneStatus status() const;
	/// Muted: send nothing until unmuted. Tells the hub at once.
	void setMuted(bool muted);
	/// Sends the voice (audio mode) at 96 instead of 32 kbit/s: better for music, but a lost packet is only concealed, not
	/// recovered from the next one. Off at first. Any hub can play both, and it can change at any time.
	void setHighBitrate(bool high);
	/// Pitch mode: a tone counts only while the input level is at least this, so that someone singing nearby is not taken for
	/// this phone's singer; quieter ones are sent as silence. The level is that of the loudest sample of the last 20 ms, in
	/// dBFS, much as PhoneStatus::peakDb shows it. A note that has begun may fade a little below it. Off at first (-200 or
	/// less). It can change at any time.
	void setMinLevel(float db);
	/// Log lines since the last call (oldest first; bounded).
	std::vector<std::string> drainLog();
	std::uint16_t port() const;

  private:
	struct Impl;
	std::unique_ptr<Impl> self;
};

}  // namespace netmike
