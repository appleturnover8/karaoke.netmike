# UltraStar Deluxe's pitch detection

A C++ port of the pitch detection in UltraStar Deluxe (USDX, https://github.com/UltraStar-Deluxe/USDX), so that a
phone can give a USDX hub the same notes a wired microphone in USDX would. The phone runs it when the hub asks for
`"usdx-analyzer"` (`HubOptions::analyzer = PitchAnalyzer::Usdx`); otherwise it runs Performous' (`../performous`).

| File | What it is |
|---|---|
| `usdx_pitch.hh`, `usdx_pitch.cc` | `usdx::PitchDetector`: the newest 4096 samples, a volume gate, and the CAMDF (circular average magnitude difference) over the 49 semitones from C2 to C6 |

Ported on 2026-12-06 from USDX's `src/base/URecord.pas` (branch `master`), class `TCaptureBuffer`:
`ProcessNewBuffer` (16-bit samples, averaged down to 44.1-88.2 kHz), `AnalyzeBuffer`, `AnalyzePitch` with
`PDA_CAMDF` (USDX's default), `SetFrequenciesAndDelays`, `CircularAverageMagnitudeDifference` and
`ArrayIndexOfMinimum`. The arithmetic is the same and in the same order, so it picks the same semitone from the
same samples. It was checked against a separate, literal translation of the Pascal on 120 test signals (pure and
voice-like tones, noise, quiet input; 44.1, 48 and 96 kHz): every result matched.

Not ported, because they stay in the game: USDX's microphone boost (`BoostBuffer`) and its threshold setting. The
phone sends the window's peak level instead, and reports no tone only below -50 dBFS (under USDX's lowest threshold,
5%, even at its strongest boost, +18 dB). The game applies its own threshold and boost to that level.

Built as the `usdx_pitch` library (see `../../cmake/NetMikeTargets.cmake`). Only the phone side links it.

UltraStar Deluxe is licensed under the GNU GPL, version 2 or (at your option) any later version, and so are these
files. The copyright in the algorithm belongs to the UltraStar Deluxe developers (see USDX's COPYRIGHT file).
