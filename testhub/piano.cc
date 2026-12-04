// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "piano.hh"

#include "hub.hh"
#include "protocol.hh"

#include <algorithm>
#include <cmath>

namespace netmike {

namespace {
	constexpr double kRate = kAudioRate;
	constexpr double kTwoPi = 6.283185307179586;
	constexpr std::int64_t kStaleUs = 300'000;           // A pitch older than this counts as silence (stalled link)
	constexpr std::size_t kOnSamples = kAudioRate * 40 / 1000;   // A new note must hold this long before it is struck
	constexpr std::size_t kOffSamples = kAudioRate * 80 / 1000;  // Silence must last this long before the note is damped
	constexpr double kHysteresis = 0.7;                  // Semitones from the sounding note before another can take over
	constexpr std::size_t kAttackSamples = kAudioRate * 2 / 1000;
	constexpr double kInharmonicity = 0.0004;            // Stiff-string stretch of the upper partials
	constexpr double kGain = 0.18;
	constexpr double kSilent = 1e-4;
	constexpr std::size_t kVoices = 32;
	double const kReleaseMul = std::exp(-1.0 / (0.08 * kRate));  // Damper: 80 ms time constant

	double midiOf(double freq) { return 69.0 + 12.0 * std::log2(freq / 440.0); }
	double freqOf(int midi) { return 440.0 * std::pow(2.0, (midi - 69) / 12.0); }
}

Piano::Piano(Hub const& hub): m_hub(hub), m_slots(Hub::kMaxSlots), m_voices(kVoices) {}

Piano::Voice& Piano::freeVoice() {
	for (Voice& v: m_voices) if (!v.active) return v;
	// All busy: take the quietest released one, else the quietest
	auto loudness = [](Voice const& v) {
		double sum = 0.0;
		for (int k = 0; k < kPartials; ++k) sum += v.fast[k] + v.slow[k];
		return sum * v.release + (v.released ? 0.0 : 1e3);
	};
	return *std::min_element(m_voices.begin(), m_voices.end(), [&](Voice const& a, Voice const& b) { return loudness(a) < loudness(b); });
}

void Piano::strike(SlotState& s, int note, float stableDb) {
	Voice& v = freeVoice();
	v = Voice{};
	v.active = true;
	v.serial = ++m_serial;
	double const f = freqOf(note);
	// Louder singing: a harder strike, louder and brighter. Tones are detected from about -45 dB.
	double const velocity = std::clamp(0.3 + 0.7 * (static_cast<double>(stableDb) + 45.0) / 35.0, 0.3, 1.0);
	// Low strings ring longer than high ones
	double const sustain = std::clamp(3.0 * std::sqrt(261.63 / f), 0.5, 5.0);
	for (int i = 0; i < kPartials; ++i) {
		double const k = i + 1;
		double const fk = k * f * std::sqrt(1.0 + kInharmonicity * k * k);
		if (fk >= 0.45 * kRate) break;  // Above what the output can carry: leave silent
		double const amp = velocity * std::pow(k, -1.1) * std::pow(velocity, 0.25 * (k - 1.0));
		double const tau = sustain / (1.0 + 0.4 * (k - 1.0));  // Upper partials die away sooner
		v.step[i] = kTwoPi * fk / kRate;
		v.fast[i] = 0.7 * amp;
		v.slow[i] = 0.3 * amp;
		v.fastMul[i] = std::exp(-1.0 / (0.15 * tau * kRate));
		v.slowMul[i] = std::exp(-1.0 / (tau * kRate));
	}
	s.voice = static_cast<std::size_t>(&v - m_voices.data());
	s.serial = v.serial;
}

void Piano::update(std::size_t slot, std::size_t frames) {
	SlotState& s = m_slots[slot];
	std::optional<PitchPoint> const p = m_hub.latestPitch(slot);
	bool const voiced = p && p->freq > 0.0f && nowUs() - p->hubUs < kStaleUs;
	int target = -1;
	if (voiced) {
		double const midi = midiOf(p->freq);
		target = s.note >= 0 && std::abs(midi - s.note) < kHysteresis ? s.note : static_cast<int>(std::lround(midi));
		target = std::clamp(target, 0, 127);
	}
	if (target == s.note) {
		s.candidate = s.note;
		s.candidateSamples = 0;
		return;
	}
	if (target != s.candidate) {
		s.candidate = target;
		s.candidateSamples = 0;
	}
	s.candidateSamples += frames;
	if (s.candidateSamples < (target < 0 ? kOffSamples : kOnSamples)) return;
	// Confirmed: damp the old note, strike the new one
	if (s.voice < m_voices.size() && m_voices[s.voice].serial == s.serial) m_voices[s.voice].released = true;
	s.voice = SIZE_MAX;
	s.note = target;
	if (target >= 0) strike(s, target, p->stableDb);
}

void Piano::render(float* out, std::size_t frames) {
	if (!m_enabled) {
		for (Voice& v: m_voices) v.active = false;
		for (SlotState& s: m_slots) s = SlotState{};
		return;
	}
	for (std::size_t slot = 0; slot < m_slots.size(); ++slot) update(slot, frames);
	for (Voice& v: m_voices) {
		if (!v.active) continue;
		for (std::size_t n = 0; n < frames; ++n) {
			double sample = 0.0;
			for (int k = 0; k < kPartials && v.step[k] > 0.0; ++k) {
				sample += std::sin(v.phase[k]) * (v.fast[k] + v.slow[k]);
				v.phase[k] += v.step[k];
				if (v.phase[k] >= kTwoPi) v.phase[k] -= kTwoPi;
				v.fast[k] *= v.fastMul[k];
				v.slow[k] *= v.slowMul[k];
			}
			double const attack = v.attack < kAttackSamples ? static_cast<double>(v.attack++) / kAttackSamples : 1.0;
			if (v.released) v.release *= kReleaseMul;
			out[n] += static_cast<float>(kGain * sample * attack * v.release);
		}
		double level = 0.0;
		for (int k = 0; k < kPartials; ++k) level += v.slow[k] + v.fast[k];
		if (level * v.release < kSilent) v.active = false;
	}
	for (std::size_t n = 0; n < frames; ++n) out[n] = std::clamp(out[n], -1.0f, 1.0f);
}

}  // namespace netmike
