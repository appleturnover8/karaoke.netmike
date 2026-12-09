// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// One phone's decoded voice, waiting to be played: a jitter buffer that also makes up for the phone's clock and the
// sound card's not running at quite the same speed. Without that, the buffer would slowly fill up or run dry, and
// sound would be dropped or missing every so often. It plays the voice up to 0.3 % (5 cents) faster or slower to keep
// the buffer at its target.
//
// Not thread-safe: the hub guards it. read() neither allocates nor blocks.

#include "protocol.hh"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace netmike {

class VoiceBuffer {
  public:
	static constexpr int kMinTargetMs = 20, kMaxTargetMs = 300;
	/// targetMs: how much to have queued, besides what one read() takes, before playing. More survives longer
	/// network hiccups, and delays the voice as much.
	explicit VoiceBuffer(int targetMs = 60);
	/// Adds decoded sound: mono, kAudioRate, at most one packet (kAudioFrameSamples) at a time.
	void push(float const* pcm, std::size_t n);
	/// Overwrites out with the next frames samples; silence where there are none.
	void read(float* out, std::size_t frames);
	/// The phone has stopped sending (muted, or gone): fades out, and drops the rest.
	void end();
	/// How often the sound ran out while the phone was sending: the buffer is too short for this network
	std::uint64_t underruns() const { return m_underruns; }
	void resetUnderruns() { m_underruns = 0; }

  private:
	static constexpr std::size_t kCapacity = std::size_t{1} << 15;  // Samples; more than maxSize() ever is
	float& at(std::uint64_t i) { return m_ring[i & (kCapacity - 1)]; }
	std::size_t size() const { return static_cast<std::size_t>(m_tail - m_head); }
	std::size_t maxSize() const;
	void stop();

	std::vector<float> m_ring = std::vector<float>(kCapacity);
	std::uint64_t m_head = 1, m_tail = 1;  // Next sample to play, and to write; the one before m_head is still needed
	double m_fraction = 0.0;               // How far past m_head playing is, [0, 1)
	std::size_t m_target;
	std::size_t m_readSize = 0;      // Samples the last read() asked for
	std::size_t m_sinceRead = 0;     // Samples pushed since then
	double m_average = 0.0;          // Samples left after a read(), smoothed
	std::size_t m_fadedIn = 0;
	bool m_playing = false;          // False: waiting for enough to be queued
	bool m_ending = false;
	std::uint64_t m_underruns = 0;
};

}  // namespace netmike
