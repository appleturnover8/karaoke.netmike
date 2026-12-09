// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "vocaluxe_pitch.hh"

#include <ptAKF.h>  // PitchTracker/, Vocaluxe's code

#include <algorithm>
#include <cmath>

double GetFrequencyFromTone(double toneIndex);  // ptAKF.cpp, which uses it for its tables (not in ptAKF.h)

namespace vocaluxe {

namespace {
	constexpr double kPi = 3.14159265358979323846;
	constexpr int kKernelSteps = 512;       // Filter table points per input sample
	constexpr double kZeroCrossings = 16.0;  // Of the sinc, on each side
	constexpr double kPassband = 0.95;      // Of the lower of the two Nyquist frequencies: 20.9 kHz at 44.1 kHz
}

PitchDetector::PitchDetector(double sampleRate): m_step(sampleRate / kRate), m_akf(std::make_unique<PtAKF>(kStep)) {
	m_akf->SetVolumeThreshold(kVolumeThreshold);
	m_pending.reserve(2 * kWindow);
	if (sampleRate == kRate) return;  // As it is
	// Low-pass below the lower Nyquist frequency, in input samples: fc * sinc(fc * x), Blackman-windowed
	double const fc = std::min(1.0, kRate / sampleRate) * kPassband;
	m_halfWidth = kZeroCrossings / fc;
	auto const points = static_cast<std::size_t>(std::ceil(m_halfWidth * kKernelSteps)) + 2;
	m_kernel.resize(points);
	for (std::size_t i = 0; i < points; ++i) {
		double const x = static_cast<double>(i) / kKernelSteps;
		if (x >= m_halfWidth) { m_kernel[i] = 0.0f; continue; }
		double const u = kPi * fc * x;
		double const sinc = x == 0.0 ? 1.0 : std::sin(u) / u;
		double const w = kPi * x / m_halfWidth;
		double const blackman = 0.42 + 0.5 * std::cos(w) + 0.08 * std::cos(2.0 * w);
		m_kernel[i] = static_cast<float>(fc * sinc * blackman);
	}
	m_in.reserve(8192);
}

PitchDetector::~PitchDetector() = default;

void PitchDetector::input(float const* samples, std::size_t count) {
	if (m_kernel.empty()) {
		for (std::size_t i = 0; i < count; ++i) output(samples[i]);
		return;
	}
	for (std::size_t i = 0; i < count; ++i) {
		m_in.push_back(samples[i]);
		auto const newest = static_cast<double>(m_in.size() - 1);
		// Each output once every input within m_halfWidth of it is in (before the first input: silence)
		for (; m_next + m_halfWidth <= newest; m_next += m_step) {
			auto first = static_cast<std::ptrdiff_t>(std::ceil(m_next - m_halfWidth));
			auto const last = static_cast<std::ptrdiff_t>(std::floor(m_next + m_halfWidth));
			first = std::max<std::ptrdiff_t>(first, 0);
			double sum = 0.0;
			for (std::ptrdiff_t k = first; k <= last; ++k) {
				double const x = std::abs(m_next - static_cast<double>(k)) * kKernelSteps;
				auto const j = static_cast<std::size_t>(x);
				double const h = m_kernel[j] + (m_kernel[j + 1] - m_kernel[j]) * (x - static_cast<double>(j));
				sum += h * m_in[static_cast<std::size_t>(k)];
			}
			output(static_cast<float>(sum));
		}
	}
	// Forget the inputs no output needs any more, now and then
	auto const unneeded = static_cast<std::ptrdiff_t>(std::floor(m_next - m_halfWidth));
	if (unneeded > 4096) {
		m_in.erase(m_in.begin(), m_in.begin() + unneeded);
		m_next -= static_cast<double>(unneeded);
	}
}

void PitchDetector::output(float sample) {
	// 16 bits, as the sound card delivers them to Vocaluxe; x 32768 undoes the app's / 32768
	long const s16 = std::clamp(std::lround(static_cast<double>(sample) * 32768.0), -32768L, 32767L);
	// short2FloatArray (Helper.cpp), as PtAKF_InputByte uses it: *in / maxShort, maxShort = 32767.0f
	m_pending.push_back(static_cast<float>(static_cast<short>(s16)) / 32767.0f);
	// Not analysed for a while (another analysis is running): keep only what the first window will need
	if (m_pending.size() >= 2 * kWindow) m_pending.erase(m_pending.begin(), m_pending.end() - kWindow);
}

std::optional<PitchDetector::Result> PitchDetector::analyze() {
	if (m_pending.size() > kWindow) m_pending.erase(m_pending.begin(), m_pending.end() - kWindow);
	// Now m_buffered + the new samples < 2 * kWindow, PtAKF's buffer: it never overflows
	m_akf->input(m_pending.begin(), m_pending.end());
	m_buffered += m_pending.size();
	m_pending.clear();
	if (m_buffered < kWindow) return std::nullopt;
	// GetNote analyses every window there is, each kStep after the last, and keeps the rest
	while (m_buffered >= kWindow) m_buffered -= kStep;
	Result r;
	r.toneAbs = m_akf->GetNote(&r.maxVolume, m_weights.data());
	return r;
}

void PitchDetector::reset() {
	m_in.clear();
	m_next = 0.0;
	m_pending.clear();
	// The new one first: PtAKF frees its shared tables when the last one goes
	m_akf = std::make_unique<PtAKF>(kStep);
	m_akf->SetVolumeThreshold(kVolumeThreshold);
	m_buffered = 0;
}

double PitchDetector::toneFrequency(int toneAbs) {
	return GetFrequencyFromTone(toneAbs);
}

double PitchDetector::latencySamples() const {
	return m_halfWidth + static_cast<double>(kWindow / 2 + kStep) * m_step;
}

}  // namespace vocaluxe
