# Net Mike in Performous

How Performous uses the hub library: a complete, working integration to copy from. `../../docs/API.md` walks
through it ("How Performous does it").

| File | What it does |
|---|---|
| `netmikes.hh`, `netmikes.cc` | Runs the hub as the `audio/net_mikes` setting says, gives each slot a microphone (an `Analyzer` fed by the hub), switches the phones between pitch (while someone sings), voice (otherwise, played with the microphone pass-through) and idle (with the pass-through off, unless a song is only paused), and gives the main menu its pairing code and QR code |
| `NetMikeGame.cmake` | Adds the above to the `performous` target as `ENABLE_NETMIKE` says (AUTO, ON or OFF) |

These build only inside Performous, because they use its `Audio`, `Analyzer`, configuration and logging. They need
Performous' branch `phone-microphone`, which has what they use from it: remote microphones
(`Analyzer::setRemoteSource()`, `Analyzer::setId()`), `Audio::setSinging()` and `Audio::isSinging()`, and `Audio::setPassThroughSource()`.

That branch has this repository as the submodule `3rdparty/netmike`, and includes these files from there:

```cmake
# game/CMakeLists.txt, after the performous target
include("${NETMIKE_SOURCE_DIR}/integrations/performous/NetMikeGame.cmake")
```

`NETMIKE_SOURCE_DIR` is the submodule unless set: `-DNETMIKE_SOURCE_DIR=/path/to/karaoke.netmike` builds
Performous with another checkout, for working on both at once.

Performous then calls into it from five places:

| Where | Call |
|---|---|
| `game/screen_intro.cc`, every frame the main menu is shown | `netmike::updateMicrophones(m_audio)` |
| `game/screen_intro.cc`, drawing the main menu's notices | `netmike::menuNotice()`: the pairing code and the `netmike://pair?...` URI for the QR code |
| `game/main.cc`, every frame, after any screen change | `netmike::updateColours(audio)`, then `netmike::updateSendMode(audio)` |
| `game/main.cc`, at exit | `netmike::shutdownHub()` |
