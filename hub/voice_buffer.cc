// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "voice_buffer.hh"

#include <algorithm>

namespace netmike {

namespace {
	constexpr std::size_t kPacket = kAudioFrameSamples;
	constexpr std::size_t kFade = kAudioRate * 5 / 1000;         // Against clicks where the sound starts, stops or skips
	constexpr std::size_t kSlack = kAudioRate * 140 / 1000;      // Queued beyond the target before it skips ahead
	constexpr std::size_t kMaxReadSize = kAudioRate * 200 / 1000;  // Larger reads are not planned for
	constexpr double kMaxSpeedChange = 0.003;
	constexpr double kFullChangeAt = kPacket;                    // Samples off the target for kMaxSpeedChange
	constexpr double kAverageOver = kAudioRate * 2.0;            // Samples

	/// Between b and c (t from 0 to 1), by a Catmull-Rom spline
	float interpolate(float a, float b, float c, float d, float t) {
		return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
	}
}

VoiceBuffer::VoiceBuffer(int targetMs)
  : m_target(static_cast<std::size_t>(std::clamp(targetMs, kMinTargetMs, kMaxTargetMs)) * kAudioRate / 1000) {}

std::size_t VoiceBuffer::maxSize() const { return m_target + m_readSize + kSlack; }

void VoiceBuffer::stop() {
	m_head = m_tail;
	m_fraction = 0.0;
	m_playing = m_ending = false;
}

void VoiceBuffer::push(float const* pcm, std::size_t n) {
	if (m_ending) stop();  // Sending again before the end was played
	n = std::min(n, kPacket);
	for (std::size_t i = 0; i < n; ++i) at(m_tail++) = pcm[i];
	m_sinceRead += n;
	if (size() <= maxSize()) return;
	// Too much: skip to the target, so that the delay cannot build up, with a crossfade
	std::uint64_t const to = m_tail - (m_target + m_readSize);
	for (std::size_t i = 0; i < kFade; ++i) {
		float const in = static_cast<float>(i) / static_cast<float>(kFade);
		at(to + i) = (1.0f - in) * at(m_head + i) + in * at(to + i);
	}
	at(to - 1) = at(m_head - 1);
	m_head = to;
}

void VoiceBuffer::end() {
	if (!m_playing) return stop();
	m_tail = m_head + std::min(size(), kFade);  // read() fades out what it plays last
	m_ending = true;
}

void VoiceBuffer::read(float* out, std::size_t frames) {
	std::fill(out, out + frames, 0.0f);
	m_readSize = std::min(frames, kMaxReadSize);
	std::size_t const wanted = m_target + m_readSize;
	// Nothing had been reading (no app was listening, say): what is queued is old, so start afresh. No network hiccup
	// the buffer survives brings this much at once.
	if (m_sinceRead > wanted + kPacket && !m_ending) m_playing = false;
	m_sinceRead = 0;
	// What is left after a read goes up and down by a packet; the target is where it is right after one has arrived
	double const aim = static_cast<double>(m_target) - kPacket / 2.0;
	if (!m_playing) {
		if (size() < wanted) return;
		m_head = m_tail - wanted;
		m_fraction = 0.0;
		m_average = aim;
		m_fadedIn = 0;
		m_playing = true;
	}
	double const step = 1.0 + std::clamp((m_average - aim) / kFullChangeAt, -1.0, 1.0) * kMaxSpeedChange;
	std::size_t done = 0;
	for (; done < frames && size() > 2; ++done) {
		out[done] = interpolate(at(m_head - 1), at(m_head), at(m_head + 1), at(m_head + 2), static_cast<float>(m_fraction));
		if (m_fadedIn < kFade) out[done] *= static_cast<float>(m_fadedIn++) / static_cast<float>(kFade);
		m_fraction += step;
		auto const whole = static_cast<std::uint64_t>(m_fraction);
		m_head += whole;
		m_fraction -= static_cast<double>(whole);
	}
	if (done < frames) {
		std::size_t const fade = std::min(done, kFade);
		for (std::size_t i = 1; i <= fade; ++i) out[done - i] *= static_cast<float>(i - 1) / static_cast<float>(fade);
		if (!m_ending) ++m_underruns;
		return stop();
	}
	m_average += (static_cast<double>(size()) - m_average) * std::min(1.0, static_cast<double>(frames) / kAverageOver);
}

}  // namespace netmike
