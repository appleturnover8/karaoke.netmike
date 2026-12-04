# Net Mike in Performous

How Performous uses the hub library: a complete, working integration to copy from. `../../docs/API.md` walks
through it ("How Performous does it").

| File | What it does |
|---|---|
| `netmikes.hh`, `netmikes.cc` | Runs the hub as the `audio/net_mikes` setting says, gives each slot a microphone (an `Analyzer` fed by the hub), and gives the main menu its pairing code and QR code |
| `NetMikeGame.cmake` | Adds the above to the `performous` target as `ENABLE_NETMIKE` says (AUTO, ON or OFF) |

These build only inside Performous, because they use its `Audio`, `Analyzer`, configuration and logging.

Performous currently keeps its own copy of Net Mike in `game/netmike/` (branch `phone-microphone`). These files are
already arranged for Performous to use this repository instead, for example as a submodule:

```cmake
# game/CMakeLists.txt, after the performous target
include("${CMAKE_SOURCE_DIR}/3rdparty/netmike/integrations/performous/NetMikeGame.cmake")
```

Performous then calls into it from three places:

| Where | Call |
|---|---|
| `game/screen_intro.cc`, every frame the main menu is shown | `netmike::updateMicrophones(m_audio)` |
| `game/screen_intro.cc`, drawing the main menu's notices | `netmike::menuNotice()`: the pairing code and the `netmike://pair?...` URI for the QR code |
| `game/main.cc`, at exit | `netmike::shutdownHub()` |
