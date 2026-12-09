# Vocaluxe's pitch detection

Vocaluxe's own pitch detection (https://github.com/Vocaluxe/Vocaluxe), so that a phone can give a Vocaluxe hub the
same notes a wired microphone in Vocaluxe would. The phone runs it when the hub asks for `"vocaluxe-analyzer"`
(`HubOptions::analyzer = PitchAnalyzer::Vocaluxe`); otherwise it runs Performous' (`../performous`).

| File | What it is |
|---|---|
| `PitchTracker/ptAKF.h`, `PitchTracker/ptAKF.cpp` | `PtAKF`, Vocaluxe's default pitch tracker: autocorrelation over AMDF (Kobayashi and Shimamura) for the 57 semitones from C2 to G#6, a volume gate and a median over the last three results. **Unchanged.** |
| `PitchTracker/FFT/` | The FFT `PtAKF` computes its autocorrelation with, from Audacity, and its licence note (`License.txt`). **Unchanged.** |
| `PitchTracker/performous/pitch.hh` | Stands in for Vocaluxe's file of that name, which `ptAKF.h` includes: only the `RingBuffer` it uses, copied from it (see below) |
| `vocaluxe_pitch.hh`, `vocaluxe_pitch.cc` | `vocaluxe::PitchDetector`, Net Mike's: what Vocaluxe does around `PtAKF` |

Copied on 2026-12-06 from Vocaluxe's `develop` branch, commit eeb19bf7 (`PitchTracker/`, keeping its layout). The
unchanged files are byte for byte Vocaluxe's.

**What `vocaluxe::PitchDetector` does**, as Vocaluxe does it (Vocaluxe's `Lib/Sound/Record/`, `Base/CGame.cs`):

- Vocaluxe records 16-bit mono at 44.1 kHz, and `PtAKF`'s tables assume 44.1 kHz. A phone's microphone at another
  rate is resampled to 44.1 kHz (windowed sinc), then rounded to 16 bits, as a sound card asked for 44.1 kHz 16-bit
  would deliver it. The samples reach `PtAKF` as Vocaluxe's `PtAKF_InputByte` gives them: `short / 32767`.
- `PtAKF(1024)`, as `CPtAKF` makes it; volume threshold 0.02, as `CBuffer` sets it (Vocaluxe never changes it).
- Vocaluxe calls `PtAKF::GetNote` once a beat (`CGame.UpdatePoints`), which analyses every 2048-sample window
  completed since, 1024 samples apart, and returns the median of the last three. Here it is called once each new
  window is in, so every window's result is sent; the frames between (the phone sends one every 10 ms) repeat it.
- The result is `ToneAbs`, 0 (C2, 65.4064 Hz) to 56 (G#6). It is sent as the semitone's exact frequency, computed
  by `PtAKF`'s own `GetFrequencyFromTone`; the game gets `ToneAbs` back as `round(12 * log2(freq / 65.4064))`.
  Vocaluxe's scoring uses `ToneAbs % 12`. The level sent is `GetNote`'s `maxVolume`, in dBFS.

To save the phone the resampling while another analysis runs, it is fed only while the hub wants it, and starts
afresh when switched to: its first result comes 2048 samples (46 ms) later.

**`performous/pitch.hh`** has the `RingBuffer` of Vocaluxe's copy of Performous' `pitch.hh`, unchanged, and leaves
out the rest (Vocaluxe's copy of Performous' analyser, which `PtAKF` does not use and which would clash with
`../performous`). Two differences, neither of which changes what `PtAKF` computes:

- `RingBuffer` is in a namespace, brought into the global one: `../performous` has another `RingBuffer`.
- `std::abs` is brought into the global namespace. `ptAKF.cpp` measures the volume with an unqualified
  `abs(float)`. Visual C++ (Vocaluxe's Windows build) and LLVM's libc++ (Android) declare that globally; GCC's
  libstdc++ declares there only C's `abs(int)`, which turns every sample into 0. Built with GCC as it is, `PtAKF`
  never finds a tone.

**Checked** against Vocaluxe's original files (all of `PtAKF`'s, with Vocaluxe's own `Helper.cpp` for the
conversion), called as Vocaluxe calls them, on 60 test signals at 44.1 kHz: sines from 55 Hz to 2.5 kHz at three
levels, voice-like tones with and without vibrato, a missing fundamental, a sweep, a chord, a melody, noise,
silence, and levels around the threshold. All 5865 windows gave the same note and the same volume, bit for bit,
whether fed 1 or 441 samples at a time. The same signals at 16, 48 and 96 kHz, resampled, gave the same note as
the original at 44.1 kHz in every window.

Known in the original and kept: `PtAKF`'s tables, and the FFT's cache of tables, are shared and not thread-safe
(make and use `PitchDetector`s on one thread at a time, as the phone does), and `PtAKF` does not free one of them
(8 KB) when the last `PtAKF` goes.

Built as the `vocaluxe_ptakf` library (Vocaluxe's files, without Net Mike's warnings) and `vocaluxe_pitch` (see
`../../cmake/NetMikeTargets.cmake`). Only the phone side links them.

**Licences.** Vocaluxe is licensed under the GNU GPL, version 3 or (at your option) any later version (Vocaluxe's
`LICENSE.txt`, and the notice in `ptAKF.cpp`), and so are these files, except:

- `PitchTracker/FFT/`: from Audacity, under the GNU GPL, version 2 or (at your option) any later version.
  `RealFFTf.cpp` says so itself (Philip Van Baren); `FFT.cpp` and `FFT.h` (Dominic Mazzoni) say nothing, and come
  under Audacity's licence, which said the same (Audacity's `README.txt`, and today's `LICENSE.txt` for files that
  name no other). Vocaluxe's note on it is `FFT/License.txt`.
- `PitchTracker/performous/pitch.hh`: from Performous, under the GNU GPL, version 2 or later.
