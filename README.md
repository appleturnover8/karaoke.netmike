# Net Mike

**Phones as karaoke microphones, over the local network.**

<img src="docs/images/phone-app.png" alt="The Net Mike app on a phone: connected and sending pitch data, with the player's name and colour, and the note being sung (B2, 124.4 Hz) drawn as a pitch trace" width="300" align="right">

Net Mike turns a phone or tablet into a microphone for a karaoke game. Each singer opens the app, scans the QR code
the game shows, and sings. No cables, no receivers, no extra hardware.

Net Mike does not simply stream audio into the game. The app works out the pitch the singer is singing on the phone
itself, and sends only that analysis. This offloads the processing, and handles most latency issues. The phone runs
the same pitch analysis [Performous](https://github.com/performous/performous) uses for its wired microphones, so
phones and wired microphones score alike.

Between songs the game can switch a Net Mike to audio, for chatting: the phone then sends its microphone as Opus
instead of pitch, and the game plays it. The phone always shows what it is sending, and has a Mute button that only
its user controls.

Net Mike was written for Performous, and any karaoke game can use it: link the hub library, or implement the
documented protocol in your own language.

<br clear="right">

## Features

- **Scan and sing.** Pairing is one QR code on the game's screen; there is nothing to type and no address to find.
  The game finds the phone on the network by itself (mDNS).
- **Pitch, not audio.** 100 pitch frames a second, each one sent four times so that a lost packet costs nothing.
  Clocks are synchronised, so the game knows when each note was sung.
- **Voice between songs.** The game can ask a phone for its audio (Opus, 48 kHz), to talk through the speakers.
- **Player names and colours.** Each singer picks a name and a colour. If the colour looks too like another
  microphone's, the game gives the nearest one that does not, and the phone shows it.
- **Secure by default.** See below.

## Security

- The game only accepts connections from the local network.
- Accepting connections is off by default.
- The game's user configures a fixed number of Net Mike slots, and only these can be used.
- Any/all data is encrypted during transit, and both ends prove they know the pairing code the game shows before
  anything else is sent.
- The game needs no inbound firewall rule: it connects out to the phones.

## How it works

```
  Karaoke game (hub)                               Phone (Net Mike app)
  ------------------                               --------------------
  shows the pairing QR code  - - - (camera) - - ->  scans it
                                                    listens, and advertises itself (mDNS)
  finds the phone            <- - - - - - - - - -
  connects; both prove they know the code   <---->
  encrypted WebRTC data channels            <====>  pitch frames, or voice between songs
```

The full protocol, the C++ API and a step-by-step integration guide are in **[docs/API.md](docs/API.md)**.

## Try it

Build the test hub and the example (Linux; the packages needed are listed in [docs/API.md](docs/API.md#3-building-the-hub-library)):

    cmake -S . -B build
    cmake --build build -j
    build/testhub/testhub

Build the phone app and install it on an Android phone connected with USB (needs the Android SDK and NDK; see
[phoneapp/README.md](phoneapp/README.md)):

    cd phoneapp
    ./gradlew :androidApp:assembleDebug
    adb install -r androidApp/build/outputs/apk/debug/androidApp-debug.apk

In the app, tap Scan to Connect and scan the QR code `testhub` opened. `testhub` finds the phone and graphs its pitch
as you sing.

## Adding Net Mike to a karaoke game

With CMake, add this repository and link the hub:

```cmake
add_subdirectory(3rdparty/netmike)
target_link_libraries(mygame PRIVATE netmike::hub)
```

```cpp
netmike::HubOptions options;
options.pairingCode = netmike::generatePairingCode();
options.initialSlots = 4;
netmike::Hub hub(options);
// Show netmike::pairingUri({options.pairingCode, "My Karaoke"}) as a QR code. Then, in the scoring loop:
if (auto p = hub.latestPitch(slot); p && netmike::nowUs() - p->hubUs < 250'000 && p->freq > 0)
	score(slot, p->freq, p->stableDb);
```

[docs/API.md](docs/API.md) covers the rest: the pairing code, colours, players joining and leaving, voice between
songs, threading, and how Performous does it. For a game not written in C++, it specifies the wire protocol in full,
with test vectors.

## What is here

| Directory | What it is |
|---|---|
| [`hub/`](hub) | **The hub library** (`netmike::hub`): the game's side. Finds phones, connects to them, and gives the game each phone's pitch. |
| [`common/`](common) | The wire protocol, mDNS discovery, and the phone side of a connection |
| [`testhub/`](testhub) | `testhub`, a console test hub with a live monitor, for trying phones without a game |
| [`examples/`](examples) | `minimal_hub`, the smallest useful hub (about 100 lines) |
| [`phoneapp/`](phoneapp) | The phone app: Kotlin Multiplatform with Compose |
| [`analyzer/`](analyzer) | Performous' pitch analysis, which the phone runs |
| [`integrations/performous/`](integrations/performous) | How Performous uses the hub: a complete integration to copy from |
| [`cmake/`](cmake) | Dependency lookup and pinned, SHA-256-verified downloads, and the library targets |
| [`docs/`](docs) | [API.md](docs/API.md): adding Net Mike to a karaoke game |

## Platforms

| | |
|---|---|
| **Phone app** | Android 8 or later (64-bit ARM). A desktop build (Linux, Windows, macOS) is for testing. iOS is not done yet. |
| **Hub library** | C++17. Linux, with mDNS through Avahi. Builds elsewhere, but finds phones by itself only on Linux so far: elsewhere, give it the phones' addresses. |

## Version

`VERSION` holds Net Mike's version (currently 1.0.0); the libraries, `testhub` and the app all read it. The wire
protocol has its own version number (1), which changes only when the protocol does.

## Licence

[`analyzer/`](analyzer) is copied from Performous, which is licensed under the GNU GPL, version 2 or later.
