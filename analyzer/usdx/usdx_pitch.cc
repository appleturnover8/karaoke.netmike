// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: UltraStar Deluxe developers (see the COPYRIGHT file distributed with USDX)
// SPDX-FileCopyrightText: 2026 appleturnover8 (this C++ port)

// Ported from USDX's src/base/URecord.pas: see usdx_pitch.hh. Each part names the Pascal it comes from.

#include "usdx_pitch.hh"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace usdx {

PitchDetector::PitchDetector(double sampleRate) {
	// StartCapture: keep the analysis rate in the 44.1-88.2 kHz range
	m_decimation = std::max(1, static_cast<int>(std::trunc(sampleRate / 44100.0)));
	m_analysisRate = sampleRate / m_decimation;
	// SetFrequenciesAndDelays (USDX recomputes these on every analysis; they never change)
	for (int i = 0; i < kNumHalftones; ++i) m_fractionalDelays[static_cast<std::size_t>(i)] = m_analysisRate / toneFrequency(i);
}

double PitchDetector::toneFrequency(int toneAbs) {
	// Freq(ToneIndex) = 440 Hz * 2^((ToneIndex-33)/12) --> Freq(ToneIndex=0) = 65.4064 Hz = C2
	return kBaseToneFreq * std::pow(2.0, (toneAbs - 33) / 12.0);
}

void PitchDetector::input(float const* samples, std::size_t count) {
	for (std::size_t i = 0; i < count; ++i) {
		// As a 16-bit sound card would deliver it (USDX analyses only S16). x 32768 undoes the app's / 32768, so the
		// microphone's own 16-bit samples come back exactly.
		long const s16 = std::clamp(std::lround(static_cast<double>(samples[i]) * 32768.0), -32768L, 32767L);
		// ProcessNewBuffer: average each group of fAnalysisDecimation samples (integer division, as Pascal's div)
		m_decimationSum += static_cast<int>(s16);
		if (++m_decimationCount < m_decimation) continue;
		auto const sample = static_cast<std::int16_t>(m_decimationSum / m_decimation);
		m_decimationSum = 0;
		m_decimationCount = 0;
		m_ring[m_next] = sample;
		m_next = (m_next + 1) % kBufferSize;
	}
}

PitchDetector::Result PitchDetector::analyze(double threshold) const {
	// AnalysisBuffer, oldest first, newest last, as ProcessNewBuffer leaves it. The order matters: CAMDF wraps around.
	std::array<std::int16_t, kBufferSize> buf;
	for (std::size_t i = 0; i < kBufferSize; ++i) buf[i] = m_ring[(m_next + i) % kBufferSize];

	Result r;
	// AnalyzeBuffer: find maximum volume across the analysis buffer
	for (std::int16_t s: buf) {
		double const volume = std::abs(static_cast<int>(s)) / 32768.0;  // Abs(sample) / -Low(Smallint)
		if (volume > r.maxVolume) r.maxVolume = volume;
	}
	// Check if signal has an acceptable volume (ignore background noise)
	if (r.maxVolume < threshold) return r;

	// AnalyzePitch(PDA_CAMDF): CircularAverageMagnitudeDifference, then ArrayIndexOfMinimum
	std::size_t const mask = kBufferSize - 1;
	std::array<double, kNumHalftones> correlation{};
	for (std::size_t tone = 0; tone < kNumHalftones; ++tone) {
		double sum = 0.0;
		auto const delay = static_cast<std::size_t>(std::trunc(m_fractionalDelays[tone]));
		double const frac = m_fractionalDelays[tone] - static_cast<double>(delay);
		for (std::size_t n = 0; n < kBufferSize; ++n) {
			// x(n + tau), linearly interpolated between its two neighbouring samples
			double const delayed = (1.0 - frac) * buf[(n + delay) & mask] + frac * buf[(n + delay + 1) & mask];
			sum += std::abs(delayed - buf[n]);
		}
		correlation[tone] = sum / static_cast<double>(kBufferSize);
	}
	// ArrayIndexOfMinimum: "<=", so of equal values the last (highest) wins
	std::size_t best = 0;
	for (std::size_t i = 1; i < kNumHalftones; ++i)
		if (correlation[i] <= correlation[best]) best = i;
	r.toneAbs = static_cast<int>(best);
	return r;
}

}  // namespace usdx
