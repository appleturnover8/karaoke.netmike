# Performous' pitch analysis

The phone side of Net Mike runs the same pitch analysis Performous uses for its wired microphones, so a phone scores
the same as a wired microphone. These files are copies from Performous (https://github.com/performous/performous),
directory `game/`:

| File | What it is |
|---|---|
| `analyzer.cc`, `analyzer.hh` | `Analyzer`: FFT-based pitch detection, with harmonic matching and tone tracking |
| `tone.cc`, `tone.hh` | `Tone`: one detected tone (frequency, level, age) |
| `ringbuffer.hh` | The analyser's lock-free input buffer |
| `util.hh` | Small numeric helpers |
| `libda/fft.hpp`, `libda/sample.hpp` | The FFT and sample helpers |

Copied on 2026-12-04 from Performous' `phone-microphone` branch (based on commit f7286f47), which carries two
changes not yet in Performous' master:

- `Analyzer::setRemoteSource()` (`analyzer.cc`, `analyzer.hh`): lets a game feed an `Analyzer` with tones found
  elsewhere. The hub side of Performous uses it; the phone does not.
- `Tone::print()` removed (`tone.cc`, `tone.hh`): it depended on Performous' logging, so without it these files
  build on their own.

Built as the `performous_analyzer` library (see `../../cmake/NetMikeTargets.cmake`). Only the phone side links it; a
game's hub never does.

Performous is licensed under the GNU GPL, version 2 or later (see Performous' `LICENSE.md`), and so are these files.
