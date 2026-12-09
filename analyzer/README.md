# Pitch analysis

The pitch analyses a phone can run. The phone sends the game only the pitch it finds, so a game asks for the one it
uses for wired microphones, and a phone then scores as a wired microphone would (`HubOptions::analyzer`, see
[docs/API.md](../docs/API.md)).

| Directory | Analysis | Library | Asked for as |
|---|---|---|---|
| [`performous/`](performous) | Performous', copied from Performous. The default | `performous_analyzer` | `"performous-analyzer"`, `PitchAnalyzer::Performous` |
| [`usdx/`](usdx) | UltraStar Deluxe's, ported to C++ from USDX | `usdx_pitch` | `"usdx-analyzer"`, `PitchAnalyzer::Usdx` |
| [`vocaluxe/`](vocaluxe) | Vocaluxe's, Vocaluxe's own code | `vocaluxe_pitch` | `"vocaluxe-analyzer"`, `PitchAnalyzer::Vocaluxe` |

Each directory's README says where its code comes from and what was changed. The libraries are defined in
[`cmake/NetMikeTargets.cmake`](../cmake/NetMikeTargets.cmake) and built only for the phone side
(`NETMIKE_BUILD_PHONE`); a hub does not link them.
