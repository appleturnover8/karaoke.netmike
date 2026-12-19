# Net Mike

**Phones as karaoke microphones, over the local network.**

**[Download](https://github.com/appleturnover8/karaoke.netmike/releases/latest)** the phone app (Android) and the Linux
programs, `netmiked` and `testhub` · [all releases, with their SHA-256](releases/README.md)

<img src="docs/images/phone-app.png" alt="The Net Mike app on a phone: connected and sending pitch data, with the player's name and colour, and the note being sung (B2, 124.4 Hz) drawn as a pitch trace" width="300" align="right">

Net Mike turns a phone or tablet into a microphone for a karaoke game. Each singer opens the app, scans the QR code
the game shows, and sings. No cables, no extra hardware.

Net Mike does not simply stream audio into the game. The app works out the pitch the singer is singing on the phone
itself, and sends only that analysis. This offloads the processing, and handles most latency issues. The phone runs
the same pitch analysis the game uses for its wired microphones, so phones and wired microphones score alike:
[Performous](https://github.com/performous/performous)' (the default),
[UltraStar Deluxe](https://github.com/UltraStar-Deluxe/USDX)'s or [Vocaluxe](https://github.com/Vocaluxe/Vocaluxe)'s,
whichever the game asks for.

Between songs the game can switch a Net Mike to audio, for chatting: the phone then sends its microphone as Opus
instead of pitch, and the game plays it. Or it can ask the phone to idle, and send nothing. The phone always shows what it is sending, and has a Mute button that only
its user controls.

Net Mike was written for Performous, and any karaoke game can use it: link the hub library (C++), call it
through its C API from another language, or implement the documented protocol yourself.

<br clear="right">

## Features

- **Scan and sing.** Pairing is one QR code on the game's screen; there is nothing to type and no address to find.
  The game finds the phone on the network by itself (mDNS). Where the network blocks mDNS, it falls back, as a last
  resort, to looking for phones on the local network itself ([Finding phones](#finding-phones)).
- **Pitch, not audio.** 100 pitch frames a second, each one sent four times so that a lost packet costs nothing.
  Clocks are synchronised, so the game knows when each note was sung.
- **The game's own pitch analysis.** The phone runs the analysis the game asks for, so it scores as the game's wired
  microphones do: Performous' (the default), UltraStar Deluxe's or Vocaluxe's.
- **Voice between songs.** The game can ask a phone for its audio (Opus, 48 kHz), to talk through the speakers,
  or for nothing at all until the next song.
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

The full protocol, the C++ and C APIs and a step-by-step integration guide are in **[docs/API.md](docs/API.md)**.

## Try it

**Ready to run:** [Releases](https://github.com/appleturnover8/karaoke.netmike/releases) has the phone app (APK), and
`testhub` and `netmiked` as AppImages for x86-64 Linux. [releases/](releases/README.md) keeps each release's page, with
the files' SHA-256 and how to check a download.

Or build them. Build the test hub, the examples and the libraries (Linux; the packages needed are listed in [docs/API.md](docs/API.md#3-building-the-hub-library)):

    cmake -S . -B build
    cmake --build build -j --config Release
    build/testhub/testhub

Build the phone app and install it on an Android phone connected with USB (needs the Android SDK and NDK; see
[phoneapp/README.md](phoneapp/README.md)):

    cd phoneapp
    ./gradlew :androidApp:assembleRelease
    adb install -r androidApp/build/outputs/apk/release/androidApp-release.apk

In the app, tap Scan to Connect and scan the QR code `testhub` opened. `testhub` finds the phone and graphs its pitch
as you sing.

## Phones as microphones for any application

On Linux, the **Net Mike Daemon** (`netmiked`) is a **Microphone Receiver**: like the receiver of a set of wireless
microphones, it picks up phones and passes their sound on, to every application and not only karaoke games. Each phone's
voice is a microphone in PipeWire, which applications use like any other. See [daemon/README.md](daemon/README.md).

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
songs, threading, and how Performous does it. It also specifies the wire protocol in full, with test vectors.

### Games not written in C++

`libnetmike` is the same hub as a shared library with a plain C API, [`capi/netmike.h`](capi/netmike.h), for Pascal
(UltraStar Deluxe), C# (Vocaluxe) and anything else that can call a C function. Build and install it with:

    cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/where/you/want/it
    cmake --build build -j --config Release
    cmake --install build --config Release

```c
netmike_hub* hub = netmike_create(NULL, NETMIKE_ANALYZER_USDX, 4, 0, NULL, error, sizeof error);
/* Show netmike_pairing_qr(hub, "My Karaoke", ...). Then, in the scoring loop: */
netmike_pitch p;
if (netmike_latest_pitch(hub, slot, &p) && p.age_us < 250000 && p.freq > 0)
	score(slot, p.freq, p.level_db);
```

See [API.md, section 14](docs/API.md#14-c-api), and [`examples/minimal_hub_c.c`](examples/minimal_hub_c.c) for a complete
program. The C API covers singing; voice between songs is only in the C++ one so far.

## What is here

| Directory | What it is |
|---|---|
| [`hub/`](hub) | **The hub library** (`netmike::hub`): the game's side. Finds phones (and, as a last resort, scans for them: `network_scan.hh`), connects to them, and gives the game each phone's pitch. |
| [`capi/`](capi) | `libnetmike`: the hub as a shared library with a C API, for games not written in C++ |
| [`common/`](common) | The wire protocol, mDNS discovery, and the phone side of a connection |
| [`daemon/`](daemon) | `netmiked`, the Net Mike Daemon, a Microphone Receiver: phones as microphones for every application, through PipeWire (Linux) |
| [`testhub/`](testhub) | `testhub`, a console test hub with a live monitor, for trying phones without a game |
| [`tests/`](tests) | Automatic tests, for `ctest`: a real hub and phone session on one computer, in every mode, and the phone ignoring quiet notes |
| [`examples/`](examples) | `minimal_hub`, the smallest useful hub (about 100 lines), and `minimal_hub_c`, the same through the C API |
| [`phoneapp/`](phoneapp) | The phone app: Kotlin Multiplatform with Compose |
| [`analyzer/`](analyzer) | The pitch analyses the phone runs: [Performous'](analyzer/performous), and, when the game asks for it, [UltraStar Deluxe's](analyzer/usdx) (ported to C++) or [Vocaluxe's](analyzer/vocaluxe) (Vocaluxe's own code) |
| [`integrations/performous/`](integrations/performous) | How Performous uses the hub: a complete integration to copy from |
| [`cmake/`](cmake) | Dependency lookup and pinned, SHA-256-verified downloads, and the library targets |
| [`docs/`](docs) | [API.md](docs/API.md): adding Net Mike to a karaoke game. [RELEASING.md](docs/RELEASING.md): releasing the Android app |
| [`fastlane/`](fastlane) | The app's description and pictures for F-Droid, which only looks there |

## Platforms

| | |
|---|---|
| **Phone app** | Android 8 or later (64-bit ARM). A desktop build (Linux, Windows, macOS) is for testing. iOS is not done yet. |
| **Hub library** | C++17. **Linux:** mDNS through Avahi. **Windows:** mDNS through the system's own DNS-SD (Windows 10 version 1809 or later). **NOT tested:** written and compiled for Linux only so far, never run on Windows. **macOS:** builds, but has no mDNS yet. Wherever mDNS is missing or blocked, the hub falls back to scanning the network ([Finding phones](#finding-phones)). |

## Finding phones

The hub finds phones with **mDNS**: each phone announces itself on the local network, and the hub listens through
the operating system's own mDNS service (Avahi on Linux, DNS-SD on Windows). Nothing is probed, and the game needs no
firewall rule. This is how it should work, and on most home networks it does.

**Fallback: scanning the network.** Some routers, mesh systems and guest networks block the multicast traffic mDNS
uses, and some platforms have no mDNS here yet. Typing in the phone's address is not a real answer (nobody knows
it), so as a **last resort** the hub tries TCP port 47300 on every address of the local network.

Scanning a network is not what good software does. It touches every device on the network, and network monitoring
tools may flag it. So it is tightly limited:

- **Only when needed:** while at least one slot is free and mDNS has found no phone at all. It waits 10 s for mDNS
  first, then scans again after 30 s, 1 minute, and every 2 minutes, for as long as that lasts. When mDNS finds a
  phone, or every slot is taken, the scanning stops.
- **Only the local networks**, only private IPv4 addresses (10/8, 172.16/12, 192.168/16), at most one /24 per
  network and 1024 addresses in all, 64 at a time.
- **Only a connection attempt** to port 47300, closed at once without sending anything. An open port is only a
  candidate: the hub then makes its normal, authenticated connection, and drops anything that does not answer as a
  Net Mike (for 10 minutes).
- **Always logged:** why it ran, which networks, how many addresses, how long it took and what it found.
- **Can be turned off:** `HubOptions::scanFallback = false` (`testhub --no-scan`). A game can also run one on request
  with `Hub::scanNow()` (testhub: Microphones > Scan network now), for a "Find microphones" button.

The details are at the top of [`hub/network_scan.hh`](hub/network_scan.hh) and in
[API.md 8.2](docs/API.md#82-discovery-mdns--dns-sd).

## Version

`VERSION` holds Net Mike's version, and the version code Android needs for it; the libraries, `testhub` and the app
all read it. The wire protocol has its own version number (1), which changes only when the protocol does.
[docs/RELEASING.md](docs/RELEASING.md) says how to make a release: `./publish.sh` builds it, for a GitHub
release.

## Licence

Copyright (C) 2026 appleturnover8

Net Mike is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [`LICENSE`](LICENSE) for the full text.

Each source file says so in its first two lines: `SPDX-License-Identifier: GPL-3.0-or-later` and
`SPDX-FileCopyrightText: 2026 appleturnover8`.

Parts that come from elsewhere keep their own licences, all of which can be combined with the GPL version 3:

| Part | Licence |
|---|---|
| [`analyzer/performous/`](analyzer/performous): Performous' pitch analysis, copied from Performous | GNU GPL, version 2 or later |
| [`analyzer/usdx/`](analyzer/usdx): UltraStar Deluxe's pitch detection, ported to C++ from USDX | GNU GPL, version 2 or later |
| [`analyzer/vocaluxe/PitchTracker/`](analyzer/vocaluxe/PitchTracker): Vocaluxe's pitch detection, copied from Vocaluxe | GNU GPL, version 3 or later |
| [`analyzer/vocaluxe/PitchTracker/FFT/`](analyzer/vocaluxe/PitchTracker/FFT): the FFT in it, from Audacity, and its `RingBuffer` (`performous/pitch.hh`), from Performous | GNU GPL, version 2 or later |
| The symbols in the phone app (`AppIcons.kt`), from Material Design | Apache License 2.0 |
| The Gradle wrapper (`phoneapp/gradlew`, `phoneapp/gradle/wrapper/`) | Apache License 2.0 |
| Libraries the build finds or downloads: libdatachannel, nlohmann/json, Opus, qrcodegen, OpenSSL or Mbed TLS | MPL 2.0, MIT, BSD, MIT, Apache 2.0 |
