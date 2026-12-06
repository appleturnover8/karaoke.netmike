// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Vocaluxe's pitch detection for a phone, so that a phone can give a Vocaluxe hub the same notes a wired microphone
// in Vocaluxe would. The analysis is Vocaluxe's own code, unchanged: PtAKF (ptAKF.h, ptAKF.cpp, with Audacity's FFT
// in FFT/), which Vocaluxe uses by default (Vocaluxe/Lib/Sound/Record/CBuffer.cs). This class does what Vocaluxe
// does around it:
//
//   Vocaluxe                                          Here
//   records 16-bit mono at 44.1 kHz (PortAudio,       input(): resamples to 44.1 kHz and rounds to 16 bits, as a
//     NAudio)                                           sound card asked for 44.1 kHz 16-bit would
//   PtAKF_InputByte: short / 32767                    input(): the same
//   CPtAKF: PtAKF_Create(1024)                        kStep
//   CBuffer: VolTreshold = 0.02 (never changed)       kVolumeThreshold
//   CBuffer.AnalyzeBuffer: PtAKF_GetNote, once a      analyze(): PtAKF::GetNote once a new window is in, so every
//     beat (CGame.UpdatePoints)                         result is the median over the newest three windows
//   ToneAbs: 0 = C2 (65.4064 Hz) ... 56 = G#6         Result::toneAbs; toneFrequency()
//
// Vocaluxe's scoring then uses only ToneAbs % 12 (CBuffer.Tone, CGame.UpdatePoints).

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

class PtAKF;  // ptAKF.h

namespace vocaluxe {

class PitchDetector {
  public:
	static constexpr double kRate = 44100.0;          ///< What PtAKF's tables assume, and what Vocaluxe records at
	static constexpr unsigned kStep = 1024;           ///< Samples between analyses (CPtAKF's default)
	static constexpr std::size_t kWindow = 2048;      ///< Samples per analysis (PtAKF::_SampleCt)
	static constexpr int kNumHalftones = 57;          ///< C2 to G#6 (PtAKF::GetNumHalfTones())
	static constexpr float kVolumeThreshold = 0.02f;  ///< Quieter windows have no tone (CBuffer's VolTreshold)

	/// sampleRate: of what input() is given; anything other than 44.1 kHz is resampled.
	explicit PitchDetector(double sampleRate);
	~PitchDetector();
	PitchDetector(PitchDetector const&) = delete;
	PitchDetector& operator=(PitchDetector const&) = delete;

	/// Mono samples in [-1, 1]. Until analyze() takes them, it keeps no more than the newest window's worth.
	void input(float const* samples, std::size_t count);

	struct Result {
		int toneAbs = -1;        ///< 0 = C2 ... 56 = G#6, the median of the newest three windows; -1: none
		float maxVolume = 0.0f;  ///< The newest window's loudest sample in its newer half, 0..1 (as PtAKF measures it)
	};
	/// Hands what input() was given to PtAKF and, if that completes a window, returns PtAKF::GetNote(): with each
	/// call it analyses every window completed since the last, kStep samples apart. Nothing if no window was completed.
	/// Call it at least every kWindow samples (at 44.1 kHz), as the phone does every 10 ms; else the oldest are lost.
	std::optional<Result> analyze();
	/// Starts afresh, as if just made: no samples, no windows, no earlier tones for the median.
	void reset();

	/// The frequency of semitone toneAbs, as Vocaluxe computes it: 65.4064 Hz * 1.05946309436^toneAbs
	static double toneFrequency(int toneAbs);
	/// Input samples from what a result describes to the newest sample analysed: the resampler's delay, plus the
	/// centre of the middle of the three windows the median is taken from (half a window and one step).
	double latencySamples() const;

  private:
	// Resampling to 44.1 kHz: windowed sinc, Blackman window
	double m_step;                 // Input samples per output sample
	double m_halfWidth = 0.0;      // Input samples on each side of an output that it is computed from
	std::vector<float> m_kernel;   // The filter at kKernelSteps points per input sample, from 0 to m_halfWidth
	std::vector<float> m_in;       // Input samples kept; m_in[0] is input sample number m_inBase
	double m_inBase = 0.0;
	double m_next = 0.0;           // Input sample number (fractional) of the next output sample
	std::vector<float> m_pending;  // 44.1 kHz samples, as Vocaluxe would read them, not yet given to PtAKF
	std::unique_ptr<PtAKF> m_akf;
	std::size_t m_buffered = 0;    // Samples in PtAKF's buffer: the same arithmetic as its RingBuffer
	std::array<float, kNumHalftones> m_weights{};

	void output(float sample);
};

}  // namespace vocaluxe
