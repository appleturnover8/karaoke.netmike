// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: UltraStar Deluxe developers (see the COPYRIGHT file distributed with USDX)
// SPDX-FileCopyrightText: 2026 appleturnover8 (this C++ port)
#pragma once

// UltraStar Deluxe's pitch detection, ported to C++ so that a phone can give a USDX hub the same notes a wired
// microphone in USDX would. From USDX's src/base/URecord.pas (https://github.com/UltraStar-Deluxe/USDX, master,
// fetched 2026-12-06), class TCaptureBuffer:
//
//   ProcessNewBuffer          input(): 16-bit samples, averaged down to 44.1-88.2 kHz, newest kBufferSize kept
//   AnalyzeBuffer             analyze(): the loudest sample; below the threshold, no tone
//   AnalyzePitch(PDA_CAMDF)   analyze(): the semitone whose period differs least from the signal
//   SetFrequenciesAndDelays   the semitones' frequencies and periods
//   CircularAverageMagnitudeDifference, ArrayIndexOfMinimum
//
// The same arithmetic in the same order, so it picks the same semitone from the same samples. What it does not
// port: USDX's microphone boost (BoostBuffer) and its threshold setting, which stay in the game (the phone sends
// the level instead; see analyze()), and USDX's locking.
//
// USDX is licensed under the GNU GPL, version 2 or (at your option) any later version, and so is this port.

#include <array>
#include <cstddef>
#include <cstdint>

namespace usdx {

class PitchDetector {
  public:
	static constexpr double kBaseToneFreq = 440.0;  ///< A4 (BaseToneFreq)
	static constexpr int kNumHalftones = 49;        ///< C2 (65.4 Hz) to C6 (1046.5 Hz) (NumHalftones)
	static constexpr std::size_t kBufferSize = 4096;  ///< Samples analysed (AnalysisBuffer); a power of two

	/// sampleRate: of what input() is given. As USDX does, 88.2 kHz and above is averaged down by a whole factor.
	explicit PitchDetector(double sampleRate);

	/// Mono samples in [-1, 1], converted to 16 bits as a sound card would deliver them to USDX.
	void input(float const* samples, std::size_t count);

	struct Result {
		int toneAbs = -1;        ///< 0 = C2 ... 48 = C6 (ToneAbs); -1: below the threshold
		double maxVolume = 0.0;  ///< The loudest sample of the window, 0..1 (as AnalyzeBuffer measures it)
	};
	/// AnalyzeBuffer over the newest kBufferSize samples: no tone below threshold (0..1 of full scale, USDX's
	/// IThresholdVals: 0.05 to 0.60), else the semitone with the smallest CAMDF.
	Result analyze(double threshold) const;

	/// The frequency of semitone toneAbs (Frequencies[ToneIndex]): 440 Hz * 2^((toneAbs - 33) / 12)
	static double toneFrequency(int toneAbs);
	/// Samples per second in the analysis buffer: the input rate divided by the decimation
	double analysisRate() const { return m_analysisRate; }
	/// Input samples averaged into one analysed sample (fAnalysisDecimation)
	int decimation() const { return m_decimation; }

  private:
	int m_decimation;
	double m_analysisRate;
	int m_decimationSum = 0, m_decimationCount = 0;
	std::array<std::int16_t, kBufferSize> m_ring{};  // Newest at m_next - 1; zeros until filled, as USDX clears
	std::size_t m_next = 0;
	std::array<double, kNumHalftones> m_fractionalDelays{};
};

}  // namespace usdx
