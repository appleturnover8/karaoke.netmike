# Adding Net Mike to a karaoke game

Net Mike lets singers use their phones as microphones. The phone app listens to the singer, finds the pitch with
Performous' own pitch analysis, and sends the pitch (not the audio) over the local network to the game. Between songs
the game can ask a phone for its audio instead, so that players can talk through the speakers.

This document is for developers of a karaoke game who want to accept Net Mikes. Performous already does; its
integration is in `integrations/performous/` and is described in [How Performous does it](#7-how-performous-does-it).

**Contents**

1. [Concepts](#1-concepts)
2. [Three ways to integrate](#2-three-ways-to-integrate)
3. [Building the hub library](#3-building-the-hub-library)
4. [A minimal hub](#4-a-minimal-hub)
5. [What a game has to do](#5-what-a-game-has-to-do)
6. [C++ API reference](#6-c-api-reference)
7. [How Performous does it](#7-how-performous-does-it)
8. [Wire protocol, version 1](#8-wire-protocol-version-1)
9. [The phone side](#9-the-phone-side)
10. [Testing](#10-testing)
11. [Security](#11-security)
12. [Limitations](#12-limitations)
13. [Constants](#13-constants)
14. [C API](#14-c-api)

---

## 1. Concepts

| Term | Meaning |
|---|---|
| **Hub** | The game's side. It finds phones on the network, connects to them, and receives their pitch. One per game. |
| **Net Mike**, **phone** | A device running the Net Mike app. It listens for a hub, analyses the microphone, and sends pitch or audio. |
| **Slot** | A place for one Net Mike in the hub, numbered from 0 in the API (from 1 on screen and on the wire). The game chooses how many: 0 (the default) accepts none, at most 11. A slot is a microphone, as the game sees it. |
| **Pairing code** | 26 random characters (128 bits) that the game shows, as a QR code and as text. A phone that has it can connect; one that does not cannot. Both sides prove that they know it before anything else is sent. |
| **Pitch mode** | The phone sends what it hears as pitch frames: a frequency and a level, 100 times a second. For singing. Every connection starts in pitch mode. |
| **Audio mode** | The phone sends its microphone as Opus audio. For chatting between songs. |
| **Idle mode** | The phone sends nothing, and analyses nothing, until the game asks for pitch or audio. For when the game has no use for either: menus, for example. The phone's user can choose that it turns the microphone off too, which then takes a moment to come back, so do not idle where singing can resume at once (a paused song). |
| **Mute** | The phone sends nothing. Only the phone's user can mute or unmute it; the game is told. |

Who connects to whom is the reverse of what one might expect:

- **The phone listens.** It runs a TLS WebSocket server (port 47300 by default) and advertises itself on the local
  network with mDNS as `_netmike._tcp`.
- **The hub connects out to the phone.** So the game needs no inbound firewall rule. The pairing QR code holds no
  address, only the code: the hub finds the phone, not the other way round.

```
  Game (hub)                                      Phone (Net Mike app)
  ----------                                      --------------------
  shows the pairing QR code  - - - - (camera) - - ->  scans it: now knows the code
                                                      listens on 47300, advertises _netmike._tcp
  browses mDNS, finds the phone  <- - - - - - - - -   (mDNS)
  connects: wss://phone:47300/netmike/1  -------->
  <---- both prove they know the code (HMAC) ---->
  <---- WebRTC offer / answer, authenticated ---->
  <==== DTLS-encrypted data channels ============>
        control: hello, welcome, ping, mode, state
        pitch:   pitch frames   <================    (100 a second, while singing)
        audio:   Opus packets   <================    (only in audio mode)
```

---

## 2. Three ways to integrate

**A. Link the hub library (recommended for C++).** The game links `netmike::hub` (C++17) and calls a handful of methods:
create a `Hub`, tell it how many slots, read each slot's newest pitch in the scoring loop, and show the pairing code.
Everything in section 8 is done for you. Sections 3 to 7 describe this route.

**B. Call the hub library through its C API (recommended for other languages).** `libnetmike` is the same hub as a
shared library with ten plain C functions, which Pascal, C#, Rust, Python and most other languages
can call. [Section 14](#14-c-api) describes it; read section 5 too, for what a game has to do.

**C. Implement the protocol yourself.** For a game that cannot take these dependencies. You need: an mDNS browser, a TLS WebSocket client, HMAC-SHA256, a WebRTC implementation with data
channels (for example libdatachannel, Pion, aiortc or webrtc-rs), and Opus if you want audio mode. Section 8 is
the complete specification, with test vectors in [8.15](#815-test-vectors). Test your hub against the real phone app,
and compare it with `testhub` (section 10).

In every case, the phone side is the Net Mike app in `phoneapp/`, unchanged.

---

## 3. Building the hub library

### Dependencies

| Library | Used for | Found as | If it is missing |
|---|---|---|---|
| OpenSSL 3 | HMAC, random numbers, and TLS and DTLS inside libdatachannel | `find_package(OpenSSL 3)` | Configuring fails: OpenSSL is never downloaded, so that it keeps getting security updates. `-DNETMIKE_TLS=MbedTLS` builds a downloaded Mbed TLS instead. |
| libdatachannel 0.25 | WebRTC data channels, and the WebSocket client | `find_package(LibDataChannel 0.25 CONFIG)` | Downloaded (Debian does not package it) |
| nlohmann/json 3.11 | Signalling and control messages | `find_package(nlohmann_json 3.11 CONFIG)` | Downloaded |
| Opus 1.3 or later | Decoding audio mode | pkg-config `opus` | Downloaded |
| Avahi client | mDNS discovery (Linux) | pkg-config `avahi-client` | Built without mDNS: phones are found only by the fallback network scan and `HubOptions::manualPeers` |
| DNS-SD in `dnsapi.dll` | mDNS discovery (Windows 10 version 1809 or later). **NOT tested yet.** | Part of Windows; loaded at run time | On older Windows, no mDNS: the fallback network scan and `manualPeers` only |
| `ws2_32`, `iphlpapi` | The fallback network scan (Windows) | Part of Windows | |
| Threads | | `find_package(Threads)` | |
| qrcodegen (C++) | The pairing QR code, in the C library ([14](#14-c-api)) and `testhub`. The C++ hub library does not need it. | pkg-config `qrcodegencpp` | Downloaded |

Each download is a fixed release archive fetched over HTTPS, and its SHA-256 is checked before it is used (see
`cmake/NetMikeDeps.cmake`, which records how each hash was verified). `-DNETMIKE_ALLOW_DOWNLOADS=OFF` forbids
downloads. Verified archives are kept in `NETMIKE_DOWNLOAD_DIR` (default `<build>/netmike-downloads`).

On Debian or Ubuntu, everything but libdatachannel is packaged:

    sudo apt install build-essential cmake pkg-config libssl-dev libopus-dev nlohmann-json3-dev libavahi-client-dev
    # For the C library (capi/) as well:
    sudo apt install libqrcodegencpp-dev
    # For testhub as well:
    sudo apt install libncurses-dev portaudio19-dev libqrcodegencpp-dev
    # For the Net Mike Daemon (daemon/) as well:
    sudo apt install libpipewire-0.3-dev libqrcodegencpp-dev

CMake 3.28 or later is needed.

### Inside a game's CMake build

The repository is a CMake project. Added to a game with `add_subdirectory()` or `FetchContent`, it builds only the
libraries the hub needs (`netmike_common` and `netmike_hub`): no C library, no test hub, no example, no phone code.

```cmake
include(FetchContent)
FetchContent_Declare(netmike
	GIT_REPOSITORY https://github.com/<owner>/<netmike repository>.git
	GIT_TAG        <release tag or commit>)
FetchContent_MakeAvailable(netmike)

target_link_libraries(mygame PRIVATE netmike::hub)
```

or, with the repository as a submodule:

```cmake
add_subdirectory(3rdparty/netmike)
target_link_libraries(mygame PRIVATE netmike::hub)
```

`netmike::hub` brings its include directories with it: `#include "hub.hh"` (which includes `protocol.hh`).

### CMake options

| Option | Default | Meaning |
|---|---|---|
| `NETMIKE_ALLOW_DOWNLOADS` | ON | Download missing dependencies (pinned, SHA-256 verified) |
| `NETMIKE_DOWNLOAD_DIR` | `<build>/netmike-downloads` | Where verified archives are kept |
| `NETMIKE_TLS` | `OpenSSL` (`MbedTLS` on Android) | The crypto library |
| `NETMIKE_BUILD_TESTHUB` | ON on its own, OFF as a subproject | Build `testhub` (needs ncursesw, PortAudio and qrcodegen) |
| `NETMIKE_BUILD_EXAMPLES` | ON on its own, OFF as a subproject | Build `minimal_hub`, and `minimal_hub_c` if the C library is built |
| `NETMIKE_BUILD_CAPI` | ON on its own, OFF as a subproject | Build `libnetmike`, the hub as a shared library with a C API (`netmike::c`, see [14](#14-c-api)) |
| `NETMIKE_BUILD_DAEMON` | ON on its own on Linux, else OFF | Build `netmiked`, the Net Mike Daemon ([daemon/README.md](../daemon/README.md)). Left out, with a warning, if PipeWire's development files are missing. It runs only where PipeWire is the sound server |
| `NETMIKE_BUILD_PHONE` | ON on its own, OFF as a subproject | Build the phone side's libraries too (`netmike::phone` and its pitch analyses: `performous_analyzer`, `usdx_pitch`, `vocaluxe_pitch`) |
| `NETMIKE_BUILD_TESTS` | ON on its own, OFF as a subproject | Build the automatic tests ([10.5](#105-automatic-tests)). Needs `NETMIKE_BUILD_PHONE` |

### Built on its own

    cmake -S . -B build
    cmake --build build -j --config Release

This builds `build/testhub/testhub`, `build/examples/minimal_hub`, `build/examples/minimal_hub_c`, the C library in
`build/capi/`, on Linux `build/daemon/netmiked`, and every other library. `cmake --install build` installs the C library
([14.1](#141-building-and-installing)) and the daemon.

---

## 4. A minimal hub

`examples/minimal_hub.cc` is a complete hub in about 100 lines. Its core:

```cpp
#include "hub.hh"
#include "protocol.hh"
#include <rtc/rtc.hpp>  // For rtc::Cleanup() at exit

netmike::HubOptions options;
options.pairingCode = netmike::generatePairingCode();  // Already normalised
options.initialSlots = 4;                              // 0 (the default) accepts no phones
options.onPlayer = [](std::size_t slot, std::string const& name, bool joined) { /* from the hub's thread */ };
options.log = [](std::string const& line) { /* from the hub's thread */ };

// Show this as a QR code, with the code as text under it for typing:
std::string uri = netmike::pairingUri({options.pairingCode, "My Karaoke"});
std::string text = netmike::formatPairingCode(options.pairingCode);  // "XXXX-XXXX-...-XX"

{
	netmike::Hub hub(options);  // Starts browsing and connecting at once
	// In the scoring loop, for each slot:
	if (auto p = hub.latestPitch(slot); p && netmike::nowUs() - p->hubUs < 250'000) {
		// p->freq: Hz (0 = no tone), p->stableDb: level
	}
}  // ~Hub disconnects every phone and stops its thread
rtc::Cleanup().wait_for(std::chrono::seconds(2));  // Once, at exit
```

Run it, scan the URI it prints (as a QR code: for example `qrencode -t ansiutf8 '<uri>'`), or type the code into the
app, and sing:

    build/examples/minimal_hub
    Pairing code: 7K3M-9XQ2-HD4W-R8TN-B6FY-C1ZA-PM
    Pairing URI (show as a QR code): netmike://pair?v=1&code=7K3M9XQ2HD4WR8TNB6FYC1ZAPM&hub=Minimal%20hub

It then prints the hub's log lines, "Slot N: "NAME" joined" and "left" as phones come and go, and a line of every
slot's note (such as `A3 +12`, in cents), `silent` or `-` (no phone) whenever one changes.

---

## 5. What a game has to do

This is the checklist. Section 7 shows how Performous does each step.

### 5.1 A setting for how many Net Mikes

Accepting Net Mikes must be off until the user turns it on. Performous has one setting, "Network Microphones": Off,
1, 2, 3 or 4. Off means no `Hub` at all. That way nothing listens to the network and nothing is advertised.

The number of slots is the number of phones that can be connected at once. A phone that finds every slot taken
waits: the hub connects to it as soon as a slot is free. Change it at any time with `Hub::setSlotCount()`; lowering
it disconnects the phones in the highest slots. A phone gets its slot once it has proved that it knows the pairing
code, so nothing else on the network can use one up.

Give each slot a microphone in the game. Most games have a fixed list of microphones, each with a colour; add one
per slot, after the wired ones, and keep it there while the slot exists, whether or not a phone is connected.

### 5.2 The pairing code

Generate it with `generatePairingCode()`. It is a secret: anyone on the network who has it can connect a phone, as far
as there are free slots, and nobody without it can.

- **When to make a new one.** Performous makes one each time the game starts, and keeps it while the game runs, so
  that turning the setting off and on again does not make everyone scan again. A game could also keep one in its
  settings, so that phones stay paired across restarts; then give the user a way to make a new one.
- **Show it while the hub accepts phones** (slots > 0), and only then: as a QR code of `pairingUri()`, and as text
  from `formatPairingCode()` for typing when the camera cannot scan it. Performous shows both on the main menu, as
  "Net Microphones Active".
- **The hub name** in the URI (`PairingInfo::hubName`) is for display only; Performous uses the computer's host name.
  It is cut to 40 characters.

The QR code must hold exactly the URI: the app's scanner accepts only `netmike://pair?...` and a typed code. Any QR
code library will do (Performous uses Nayuki's qrcodegen, testhub too). The URI is short: 55 characters plus the hub name.

### 5.3 Start the hub

```cpp
netmike::HubOptions options;
options.pairingCode = code;            // Normalised: as generatePairingCode() returns, or normalisePairingCode()
options.initialSlots = slots;
options.reservedColours = wiredColours; // 0xRRGGBB of every wired microphone (see 5.6)
options.log = ...;
options.onPlayer = ...;
hub = std::make_unique<netmike::Hub>(std::move(options));
```

The constructor starts mDNS browsing and the hub's worker thread, and returns at once. It can throw
`std::exception` (for example when a thread cannot be created): catch it, log it, and carry on without Net Mikes.

### 5.4 Read the pitch in the scoring loop

For each slot, every time the game analyses its microphones:

```cpp
std::optional<netmike::PitchPoint> p = hub->latestPitch(slot);
bool const fresh = p && netmike::nowUs() - p->hubUs < 250'000;
if (fresh && p->freq > 0.0f) {
	// The singer is singing p->freq Hz at level p->stableDb (dB)
} else {
	// Silence, or no phone
}
```

- `latestPitch()` is cheap (one mutex) and safe from any thread. It returns nothing while the slot has no phone, or
  while its phone is muted, or in audio or idle mode.
- **Freshness.** A phone sends a packet of frames every 20 ms, so a newest frame much older than usual means the
  phone has stopped sending: it went out of Wi-Fi range, or its app went to the background. Performous treats a
  frame older than 250 ms as silence.
- **`freq`** is the fundamental frequency in Hz of the tone the analyser found, between 20 and 5000; 0 means no tone
  (silence, noise, or a sound with no clear pitch).
- **`stableDb`** is the analyser's level of that tone, in dB (0 is full scale, so values are negative; -200 means
  nothing). Use it like the level of a wired microphone: Performous feeds both into the same scoring.
- **Which analysis** made them is the game's choice, `HubOptions::analyzer` (6.2): Performous' (the default),
  UltraStar Deluxe's or Vocaluxe's. With USDX's, `freq` is always exactly the frequency of a semitone from C2 to C6 (USDX's
  `ToneAbs`: `round(12 * log2(freq / 440)) + 33`), and `stableDb` is the loudest sample of USDX's 4096-sample window
  in dBFS (`20 * log10(MaxVolume)`). Apply USDX's threshold and microphone boost to that level as USDX does:
  `MaxVolume * boost >= threshold`, else no tone. The phone itself reports no tone only below -50 dBFS, under USDX's
  lowest threshold even at its strongest boost.
  With Vocaluxe's, `freq` is always exactly the frequency of a semitone from C2 to G#6 (Vocaluxe's `ToneAbs`:
  `round(12 * log2(freq / 65.4064))`; its scoring uses `ToneAbs % 12`). It is what Vocaluxe's `AnalyzeBuffer` would
  give: the median of the newest three analyses, a new one every 1024 samples at 44.1 kHz (23 ms), which the frames
  in between repeat. Vocaluxe's threshold is already applied (0.02 of full scale, -34 dBFS, which Vocaluxe never
  changes): no tone means none. `stableDb` is the newest window's `MaxVolume` in dBFS.
- **`hubUs`** is when the sound was sung, on the hub's `nowUs()` clock (the steady clock, in microseconds), worked
  out from the phone's capture time and the clock offset measured with pings (see [8.10](#810-clocks-and-latency)).
  The difference `nowUs() - hubUs` is how old the frame is. It adds up half the analyser's window (about 11 ms),
  the phone's audio buffering, up to 10 ms waiting for the next packet, and the network. A game that compensates for
  microphone latency can use it; `SlotView::ageMs` is its running average.

If the game's scoring wants every frame rather than the newest, `Hub::view()` holds each slot's frames from the last
12 seconds (`SlotView::history`). It copies all of them, so call it a few times a second at most, not per frame.

### 5.5 Players joining and leaving

`HubOptions::onPlayer(slot, playerName, joined)` is called when a phone has said hello (joined) and when its
connection ends (left), including when the hub stops. It is called from the hub's worker thread: hand the event over
to the game's own thread, and do not block in it. `playerName` is the name the phone's user chose (at most 24
characters, see [8.14](#814-names)); a phone that gives none gets "Player N".

Performous only logs these. A game could put the name on the player's score.

### 5.6 Colours

Each phone asks for a colour (the user picks one in the app); the hub gives it that colour, unless it looks too like
another microphone's. Then it gives the phone the nearest colour that does not (see [8.13](#813-colours)), and the
phone shows the user the colour it was given.

- Tell the hub which colours the wired microphones use: `HubOptions::reservedColours`, and
  `Hub::setReservedColours()` when they change. Only phones that connect afterwards are affected.
- Show each slot's microphone in the colour the hub gave its phone: `Hub::slotColour(slot)` returns it as `"#rrggbb"`
  once the phone has said hello, and `""` until then and after it has gone.

### 5.7 Chatting between songs (optional)

To let players talk through the speakers between songs:

```cpp
hub->setMode(slot, netmike::SendMode::Audio);   // after the song
hub->setMode(slot, netmike::SendMode::Pitch);   // before the next one
```

and mix the phones' audio into the game's output, from the audio callback:

```cpp
// out: mono, 48000 Hz, frames samples. Overwritten: silence when no phone is sending audio.
hub->mixAudio(out, frames);
```

The mode is kept per slot: a phone that connects later gets the slot's mode. The phone's user can always mute.

If the game does not play their voice, ask for `netmike::SendMode::Idle` between songs instead: the phones then send
nothing, which saves their batteries.

`SlotView::sending` and `SlotView::muted` (from `view()`) say what each phone is actually sending, for showing on
screen. While a slot is in audio or idle mode `latestPitch()` returns nothing for it.

To play or record each phone separately, call `hub->readAudio(slot, out, frames)` for each slot instead of `mixAudio()`.

Both keep a jitter buffer per phone, of `HubOptions::audioBufferMs` (60 ms). Mind feedback: a phone near the speakers will howl. The app
warns its user with a red "Sending Voice" button.

A phone with an app from before idle mode does not know it. The hub asks such a phone for pitch instead, so it never goes
on sending its voice; `SlotView::sending` then says `Pitch`.

### 5.8 Logging

`HubOptions::log` receives one line per event: phones found, each handshake step, connections and disconnections
with their reason, and every 5 seconds per connection a statistics line (frames, lost, round trip, clock offset,
frame age). Performous logs the statistics lines (they contain `" stats: "`) at debug level and the rest at info.

`HubOptions::logWithLevel`, when set, gets the same lines instead, each with how much it matters (`LogLevel`):

| Level | Lines |
|---|---|
| `Detail` | Most of them: each handshake step, the statistics, mDNS and network scan progress, what a phone sends, and a failure that happened the same way last time (a phone that cannot be reached is tried every 3 seconds) |
| `Info` | The hub starting and stopping, phones found and no longer advertised, disconnections with their reason, a phone muting or unmuting, a phone saying it is busy with another hub, a network scan starting and finishing |
| `Problem` | A phone failing to connect (the first time for each reason): wrong pairing code, no answer, a refused address; mDNS unavailable; an error in the hub's thread |

Players joining and leaving are `onPlayer`'s: hello is a `Detail` line. A game that shows its log to players can show
`Info` and `Problem` and keep `Detail` for a file, as `netmiked` does without `--verbose`.

### 5.9 Shutting down

Destroy the `Hub`: it closes every connection, tells `onPlayer` that each player left, and joins its thread. Keep
the callbacks' targets alive until the destructor returns, and do not destroy the hub from inside one of its
callbacks (the destructor joins the thread the callback runs on).

At exit, after the last hub is gone, call `rtc::Cleanup().wait_for(std::chrono::seconds(2))` once (from
`<rtc/rtc.hpp>`): libdatachannel keeps global threads until then.

---

## 6. C++ API reference

All in namespace `netmike`. `hub.hh` includes `protocol.hh` and `colour_spacing.hh`.

### 6.1 `Hub` (`hub.hh`)

```cpp
class Hub {
  public:
	static constexpr std::size_t kMaxSlots = 11;
	static constexpr std::uint32_t kDefaultColour = 0x0000FF;
	explicit Hub(HubOptions options);
	~Hub();
	void setSlotCount(std::size_t count);
	void setReservedColours(std::vector<std::uint32_t> colours);
	void setMode(std::size_t slot, SendMode mode);
	void mixAudio(float* out, std::size_t frames);
	void readAudio(std::size_t slot, float* out, std::size_t frames);
	HubView view() const;
	std::optional<PitchPoint> latestPitch(std::size_t slot) const;
	std::string slotColour(std::size_t slot) const;
	void scanNow();
};
```

| Member | Description |
|---|---|
| `kMaxSlots` | The most slots a hub has (11, as many as Performous has microphones). Larger counts are cut to this. |
| `kDefaultColour` | Blue: given to a phone that asks for no colour, or not as `#rrggbb`. |
| `Hub(options)` | Starts the hub: mDNS browsing (if `options.mdns`), the worker thread, and connecting to phones as soon as there are slots. May throw `std::exception`. |
| `scanNow()` | Runs the fallback network scan now ([8.2.1](#821-fallback-scanning-the-network)), unless one is running, whatever mDNS has found: for a "Find microphones" button. Asynchronous; logged. |
| `~Hub()` | Stops discovery, closes every connection (telling `onPlayer` each player left), joins the worker thread. |
| `setSlotCount(n)` | Accept `n` phones at once (0 to `kMaxSlots`; 0: none). Lowering it disconnects the phones in slots `n` and above. Asynchronous. |
| `setReservedColours(c)` | Replaces `HubOptions::reservedColours`, for phones that connect from now on. Asynchronous. |
| `setMode(slot, mode)` | What the phone in `slot` should send: `SendMode::Pitch`, `SendMode::Audio` or `SendMode::Idle` (nothing; an older phone, which does not know it, is asked for pitch). Kept for the slot, so a phone that connects later is asked too. Asynchronous. |
| `mixAudio(out, frames)` | Overwrites `out` with the mix of every phone in audio mode: mono, 48000 Hz, clamped to [-1, 1]; silence when there is none. Call from the audio output callback. |
| `readAudio(slot, out, frames)` | Overwrites `out` with the audio of the phone in `slot` alone: mono, 48000 Hz; silence while it sends none. Use this or `mixAudio()`, not both: each takes the audio it returns. |
| `view()` | A snapshot of the hub and every slot, at most 50 ms old. Copies about 12 s of pitch history per slot. For the UI and diagnostics. |
| `latestPitch(slot)` | The newest pitch frame of the phone in `slot`, if it is connected and sending pitch, and has sent a frame since it connected or last unmuted. Cheap. For the scoring loop. |
| `slotColour(slot)` | The colour (`"#rrggbb"`) given to the phone in `slot`; `""` until it has said hello, and after it has gone. Cheap. |

Slots are 0-based in the API. They are shown and sent on the wire 1-based.

**Threading.** One worker thread owns all connection state. libdatachannel's and the mDNS service's callbacks only
queue work for it. A fallback network scan runs on a thread of its own and hands its result to the worker.

| Call | From which thread |
|---|---|
| `setSlotCount`, `setReservedColours`, `setMode`, `scanNow` | Any. They queue the change for the worker thread, which makes it at once. |
| `view`, `latestPitch`, `slotColour` | Any |
| `mixAudio` | One thread at a time (the audio callback). It holds a lock only briefly. |
| `readAudio` | One thread at a time for each slot. It holds a lock only briefly. |
| `HubOptions::log`, `logWithLevel` | Called from the worker thread, and from the thread that constructs or destroys the hub (for "starting" and "stopped" lines). |
| `HubOptions::onPlayer` | Called from the worker thread, including during `~Hub()`. |

### 6.2 `HubOptions`

| Field | Default | Description |
|---|---|---|
| `std::string pairingCode` | | The pairing code, normalised (26 characters, as `generatePairingCode()` or `normalisePairingCode()` return it). Required. |
| `std::vector<std::pair<std::string, std::uint16_t>> manualPeers` | empty | Phones to connect to besides those mDNS finds: numeric local addresses and ports. For testing. |
| `bool mdns` | `true` | Look for phones with mDNS |
| `PitchAnalyzer analyzer` | `Performous` | The pitch analysis phones are asked to run: `PitchAnalyzer::Performous`, `PitchAnalyzer::Usdx` (UltraStar Deluxe's) or `PitchAnalyzer::Vocaluxe`. The game's own, so a phone scores as its wired microphones do. A phone that cannot run it (an older app) goes on with Performous'; `SlotView::analyzer` says which each phone runs. See [8.8](#88-control-channel). |
| `bool scanFallback` | `true` | Whether the hub may scan the local network for phones by itself while mDNS has found none and a slot is free: a last resort ([8.2.1](#821-fallback-scanning-the-network)). `scanNow()` works either way. |
| `int audioBufferMs` | `60` | Jitter buffer for phones in audio mode, 20 to 300 ms ([8.11](#811-audio-packets)). Shorter means less delay, and gaps when the network holds packets back for longer. |
| `std::size_t initialSlots` | `0` | Slots at start. 0 accepts no phones. |
| `std::vector<std::uint32_t> reservedColours` | empty | Colours (`0xRRGGBB`) other microphones show; phones are kept apart from them |
| `std::function<void(std::string const&)> log` | none | Log lines |
| `std::function<void(LogLevel, std::string const&)> logWithLevel` | none | Log lines with their level ([5.8](#58-logging)); when set, called instead of `log` |
| `std::function<void(std::size_t slot, std::string const& playerName, bool joined)> onPlayer` | none | A player joined (said hello) or left |

### 6.3 `PitchPoint`

| Field | Description |
|---|---|
| `std::int64_t hubUs` | When the sound was sung, on the hub's `nowUs()` clock. Before the first ping's reply (the first 0.5 s of a connection or so), when the frame arrived. |
| `float freq` | Hz, 20 to 5000; 0 = no tone |
| `float stableDb` | The analyser's level of the tone, dB; -200 = nothing. With USDX's or Vocaluxe's analysis: the window's peak, dBFS |

### 6.4 `HubView` and `SlotView`

`HubView`:

| Field | Description |
|---|---|
| `slotCount` | Slots accepted now |
| `slots` | One `SlotView` per slot |
| `pairingCode` | Formatted for display (`XXXX-XXXX-...`) |
| `discovery` | One line on discovery: `"mDNS: browsing for _netmike._tcp"`, `"mDNS off"`, or why mDNS is unavailable; then, once the fallback scan has run, `"; fallback network scan running"` or `"; fallback network scan found N, S s ago"` |
| `peersKnown` | Phones currently known (advertised, found by the fallback scan, or given in `manualPeers`) |

`SlotView`:

| Field | Description |
|---|---|
| `index` | 0-based slot |
| `state` | `Waiting` (no phone), `Connecting` (opening the WebSocket), `Authenticating`, `Negotiating` (WebRTC), `Connected`. While `Connecting` or `Authenticating` the slot is still free: it only shows an attempt, and the phone may get another slot. |
| `status` | One line for people, such as `"Waiting for a Net Mike (last: phone refused: [busy])"`. Text in `[` and `]` is what the phone (or something posing as one) sent, not the hub's words: show it so that nobody takes it for the game's, in another colour say. The hub makes sure no other `[` or `]` is in it. |
| `address` | The phone's `host:port` |
| `playerName`, `colour` | As the phone said hello; colour as given (`#rrggbb`) |
| `rttMs` | Round trip of the control channel (best of the last 20) |
| `ageMs` | How old pitch frames are on arrival, capture to receipt (smoothed) |
| `frames`, `lost` | Pitch frames received, and missing from the sequence |
| `last`, `history` | The newest pitch frame, and the frames of the last 12 s (oldest first) |
| `requested` | What the slot asks its phone to send |
| `sending` | What the phone says it is sending; empty until it has said |
| `analyzer` | The pitch analysis the phone says it runs (`PitchAnalyzer`); empty until it has said hello |
| `muted` | The phone is muted |
| `audioPackets`, `audioLost` | Audio packets received and missing |
| `audioUnderruns` | How often the audio ran out while the phone was sending: `audioBufferMs` is too short for the network |
| `audioDb` | Level of the received audio, while some arrives |

`toString(SlotState)` gives each state's name.

### 6.5 Helpers in `protocol.hh`

| Function | Description |
|---|---|
| `char const* version()` | Net Mike's version, `"x.y.z"`, for logs. Not the protocol version (`kProtocolVersion`, 1). |
| `std::string generatePairingCode()` | A new random 128-bit pairing code: 26 Crockford base32 characters, normalised |
| `std::optional<std::string> normalisePairingCode(std::string_view)` | Upper-cases, drops `-` and spaces, maps O to 0 and I and L to 1; nothing unless 26 valid characters remain |
| `std::string formatPairingCode(std::string_view)` | Groups of 4 with dashes, for showing: `7K3M-9XQ2-HD4W-R8TN-B6FY-C1ZA-PM` |
| `std::string pairingUri(PairingInfo const&)` | `netmike://pair?v=1&code=CODE&hub=NAME`, for the QR code |
| `std::optional<PairingInfo> parsePairing(std::string_view, std::string& error)` | The reverse: accepts a URI or a bare code (the phone app uses it). `error` says why not, if it is neither; leave it out if that does not matter |
| `std::int64_t nowUs()` | Microseconds on the steady (monotonic) clock: the clock of `PitchPoint::hubUs` |
| `std::optional<std::uint32_t> parseColour(std::string_view)`, `std::string formatColour(std::uint32_t)` | `"#rrggbb"` and `0xRRGGBB` |
| `std::string sanitiseName(std::string_view, std::size_t maxChars = 24)` | Valid UTF-8 only, no control or bidirectional-override characters, at most `maxChars` code points, trimmed |
| `bool isLocalAddress(std::string const&)` | Loopback, private, link-local or unique-local address (see [8.12](#812-local-addresses-only)) |
| `toString(SendMode)`, `parseSendMode()` | `"pitch"`, `"audio"` and `"idle"` |

### 6.6 Colours (`colour_spacing.hh`)

| Function | Description |
|---|---|
| `double colourDistance(std::uint32_t a, std::uint32_t b)` | How different two sRGB colours look: the distance in OKLab, 0 for the same, 1 for black and white |
| `std::uint32_t distinctColour(std::uint32_t wanted, std::vector<std::uint32_t> const& taken, double minDistance = kMinColourDistance)` | `wanted` if it is at least `minDistance` from every colour in `taken`; else the nearest colour that is. Takes about 25 ms. |
| `kMinColourDistance` | 0.1 |

A game can use `distinctColour()` for its own colours too. Performous uses it to give empty slots a grey that no
other microphone looks like.

---

## 7. How Performous does it

`integrations/performous/netmikes.cc` (about 300 lines) is Performous' whole integration. It adds five functions
to the game, called from five places:

| Function | Called from | What it does |
|---|---|---|
| `updateMicrophones(Audio&)` | The main menu, every frame | Starts, resizes or stops the hub to match the setting, and keeps one microphone per slot |
| `updateColours(Audio&)` | The main loop, every frame, after any screen change | Shows each microphone in its phone's colour, except while someone sings |
| `updateSendMode(Audio&)` | The main loop, every frame, after any screen change | Asks the phones for pitch while someone sings, else for their voice, or nothing |
| `menuNotice()` | The main menu, when drawing | The pairing code and URI, while the hub accepts phones |
| `shutdownHub()` | `main()`, at exit | Stops the hub, then `rtc::Cleanup()` |

**The setting.** `audio/net_mikes` (Off, 1 to 4, default Off). It can only be changed in the main menu, and only the
main menu calls `updateMicrophones()`, so microphones are never added or removed while a song is using them.

**`updateMicrophones()`**, cheap when nothing has changed:

1. Reads the setting. Off: removes the Net Mike microphones, destroys the hub, and returns.
2. Works out how many slots fit: Performous has at most 11 microphones (`AUDIO_MAX_ANALYZERS`), and the wired ones
   come first. If the setting asks for more than fit, it logs a warning and uses what fits.
3. The first time, makes the pairing code (`generatePairingCode()`, kept until the game exits) and takes the
   computer's host name as the hub name.
4. If the hub is not running, creates it with the code, the slot count, the wired microphones' colours as
   `reservedColours`, and its log and `onPlayer` callbacks. If the constructor throws, it logs the error and does not
   try again until the setting changes.
5. If the wired microphones' colours changed (an audio restart), calls `setReservedColours()`; if the number of slots
   changed, calls `setSlotCount()`.
6. Brings the microphones up to date (`syncAnalyzers()`, below).
7. Logs "Network Microphones: Accepting up to N network players" when that number changes, and "Disabled" for none.

**One microphone per slot.** Each Performous microphone is an `Analyzer` named after its colour. For each slot,
`syncAnalyzers()` appends an `Analyzer` after the wired ones and sets its remote source:

```cpp
Analyzer::RemoteSource remoteSource(std::size_t slot) {
	return [slot]() -> std::optional<Analyzer::RemoteTone> {
		auto hub = currentHub();
		if (!hub) return std::nullopt;
		auto const point = hub->latestPitch(slot);
		if (!point || nowUs() - point->hubUs > kStaleUs || point->freq <= 0.0f) return std::nullopt;  // kStaleUs: 250 ms
		return Analyzer::RemoteTone{point->freq, point->stableDb};
	};
}
```

During a song Performous calls each singer's `Analyzer::process()` every time step. For a microphone with a remote
source, `process()` calls the source instead of analysing audio, and reports its tone as one stable tone (frequency
`freq`, level `stableDb`). From there on, Performous scores the phone exactly like a wired microphone.

The microphone's name is its colour as `#rrggbb`: the phone's colour once it has said hello (from `slotColour()`),
else a grey that looks like no other microphone (`distinctColour(0x808080, ...)`). When a phone
connects, leaves or comes back with another colour, `updateColours()` renames the microphones on whatever screen is
shown (`Analyzer::setId()`), but not while someone sings: each singer keeps the colour the song started with, and the
change shows once the song is over. Only a change in the number of slots replaces the microphones, in the main menu.

**The main menu.** While the hub accepts phones, the main menu shows "Net Microphones Active", the formatted code
under it in a smaller font, and the QR code of the pairing URI beside it. When the webserver is on as well, the two
notices take turns, 7 seconds each.

**Events.** `onPlayer` logs "Network Player "NAME" joined the game" or "left the game".

**Pitch while singing, voice or nothing the rest of the time.** Performous marks when someone sings: a song from its start
until the score screen, and the practice screen (`Audio::setSinging()`). `updateSendMode()` asks every slot for
`SendMode::Pitch` while someone sings and the song is not paused. The rest of the time (the menus, the song browser,
a paused song, the score screen) it asks for `SendMode::Audio` if `audio/pass-through` (Microphone pass-through) is
on, so phones send their voice only when it will be played. With it off, it asks for `SendMode::Idle`, since nothing would
use what they send; but a paused song stays in pitch mode, because an idle phone may turn its microphone off, which would
cost the first notes after the pause. It calls `setMode()` only when the mode changes, or when the number of slots does.

The practice screen counts as singing, so phones send pitch there: the screen shows the pitch each microphone
hears, and a phone sending its voice sends no pitch. The voice would also come too late to sing along with: the
jitter buffer alone holds 60 to 200 ms.

**Playing the voice.** While the hub runs, Performous' audio output plays the phones' voice with the wired
microphones' pass-through, by the same rules: only while `audio/pass-through` is on, the music turned down by
`audio/pass-through_ratio`, and at the same gain as a wired microphone (5x: the phone sends its microphone
unprocessed). `updateMicrophones()` gives Performous a `VoicePlayer` (`Audio::setPassThroughSource()`), which the
audio callback calls: it takes `mixAudio()`'s mono 48 kHz, resamples it linearly to the output's rate, and adds it
to both channels. It never waits there: if the hub is being started or stopped, it plays nothing for that callback.

**Building.** `integrations/performous/NetMikeGame.cmake` adds all of this to the `performous` target as
`ENABLE_NETMIKE` says: `AUTO` (the default) builds it if every dependency is installed and downloads nothing; `ON`
downloads what is missing; `OFF` leaves it out. The code is inside `#ifdef USE_NETMIKE`.

---

## 8. Wire protocol, version 1

Everything a hub must do, for implementing one without the library. `common/protocol.hh` has the same description in
brief, and `hub/hub.cc` is the reference implementation. "Phone" means the Net Mike app; "hub" means the game.

### 8.1 Overview

1. The phone listens on a TLS WebSocket port and advertises it with mDNS.
2. The hub finds it and connects to `wss://<phone>:<port>/netmike/1`.
3. **Signalling** on the WebSocket (JSON text messages): the two sides prove to each other that they know the
   pairing code, then exchange a WebRTC offer and answer, each authenticated with the code.
4. **WebRTC.** The hub's peer connection has three data channels: `control`, `pitch` and `audio`. Once they are open,
   both sides close the WebSocket.
5. **Streaming.** The phone says hello on `control`; the hub replies with a welcome, pings every 500 ms and says
   which mode it wants; the phone sends pitch or audio, or nothing when idle.

```mermaid
sequenceDiagram
    participant H as Hub (game)
    participant P as Phone (Net Mike app)
    P-->>H: mDNS: _netmike._tcp, port, TXT netmike=1
    H->>P: TLS WebSocket connect wss://phone:port/netmike/1
    P->>H: {"t":"challenge","v":1,"nonce":Np}
    H->>P: {"t":"auth","nonce":Nh,"mac":MAC("hub-auth",Np,Nh)}
    P->>H: {"t":"auth-ok","mac":MAC("phone-auth",Np,Nh)}
    Note over H: creates peer connection and 3 data channels, gathers candidates
    H->>P: {"t":"offer","sdp":S,"mac":MAC("offer",Np,Nh,S)}
    Note over P: gathers candidates
    P->>H: {"t":"answer","sdp":A,"mac":MAC("answer",Np,Nh,A)}
    H-->P: ICE + DTLS + SCTP; data channels open; both close the WebSocket
    P->>H: control: {"t":"hello","name":...,"colour":"#rrggbb","analyzer":...,"analyzers":[...],"modes":[...]}
    P->>H: control: {"t":"state","mode":"pitch","muted":false}
    H->>P: control: {"t":"welcome","slot":1,"colour":"#rrggbb"}
    loop every 500 ms
        H->>P: control: {"t":"ping","id":n,"t1":hubUs}
        P->>H: control: {"t":"pong","id":n,"t1":hubUs,"t2":phoneUs}
    end
    loop every 20 ms, in pitch mode
        P->>H: pitch: binary packet, the last 8 frames
    end
```

### 8.2 Discovery (mDNS / DNS-SD)

| Item | Value |
|---|---|
| Service type | `_netmike._tcp` (domain `local`) |
| Port | The phone's WebSocket port. 47300 unless that port was taken, in which case the app takes any free port: always use the advertised port. |
| TXT record | `netmike=1` |
| Instance name | The player name (or "Net Mike"); the system renames it if it collides |

A hub browses for the service type, resolves each instance to an IPv4 address and port, and connects. Notes from
the reference hub:

- Resolve to IPv4. An IPv6 link-local address would need a zone index (`%wlan0`) in the WebSocket URL.
- A service is seen once per network interface. When the same instance resolves to a loopback and a LAN address
  (the phone app running on the hub's own computer), prefer the LAN address.
- When an instance disappears, do not connect to it again; but leave an open connection alone until it ends.
- Resolving can fail when a reply is lost: try again (the reference hub tries 3 times).
- A phone's address can change while its service stays: go on resolving for as long as it is advertised (Avahi's
  resolvers do, until freed).
- The system's mDNS service can restart: browse afresh when it is back.

Use the operating system's mDNS service (Avahi, Bonjour, Windows DNS-SD), not a responder of your own: the system's
already has a firewall allowance.

The reference hub uses Avahi on Linux and, on Windows, `DnsServiceBrowse` and `DnsServiceResolve` (Windows 10
version 1809 or later, loaded from `dnsapi.dll` at run time). **The Windows code is NOT tested yet.** Windows does
not report a service going away, so it restarts the browse every 15 s and forgets a phone not heard from for 50 s
(or at once, if the phone sends an mDNS goodbye). macOS (`dns_sd`) is not done yet.

#### 8.2.1 Fallback: scanning the network

mDNS does not always get through: some routers, mesh systems and guest networks drop its multicast traffic, and a
platform may have no mDNS service. A user cannot be expected to find and type in the phone's address, so the
reference hub has a last resort: it tries TCP port 47300 on every address of the local network.

Scanning a network is not what good software does: it touches every device on the network, most of which have
nothing to do with Net Mike, and network monitoring tools may flag it. A hub that scans should keep it to the
minimum. The reference hub (`hub/network_scan.hh`, `HubOptions::scanFallback`):

| Rule | Reference hub |
|---|---|
| When | Only while a slot is free and mDNS has found no phone at all (mDNS off, unavailable, or blocked). First after 10 s, then 30 s, 1 minute, and every 2 minutes after the scan before. Stops as soon as mDNS finds a phone or every slot is taken. Or when the game asks (`Hub::scanNow()`). |
| Where | IPv4 interfaces that are up, not loopback, with a private address (10/8, 172.16/12, 192.168/16). Never link-local or public addresses. A network larger than /24: only the /24 around the hub's own address. At most 1024 addresses in all. The hub's own address is included (a phone app running on the same computer). |
| What | A TCP connection attempt to port 47300, closed at once: no data is sent. 64 attempts at a time, each given 1 s. About 4 s for a /24. No other port, no ICMP. |
| Then | An open port is only a candidate. The hub connects to it as to any phone; the phone's first message (`challenge`, or an `error` such as `busy`) shows it is a Net Mike. Anything else is dropped and not tried again for 10 minutes. A candidate the next scan does not find again is forgotten. |
| Logged | Every run: why it ran, each network and how many addresses, how long it took, what answered, and when the next scan will be. |

A phone that could not get port 47300 (another app had it) uses another port, which a scan cannot find. mDNS
still finds it. A bare connection that is closed without a TLS handshake does not disturb the phone: it starts a
session only once a WebSocket opens.

### 8.3 The pairing code and pairing URI

**The code.** 16 random bytes (from a cryptographic random number generator) in Crockford base32: 26 characters from
`0123456789ABCDEFGHJKMNPQRSTVWXYZ`. The 128 bits are taken 5 at a time from the most significant end, and the
last character holds the final 3 bits followed by two zero bits.

**Normalising** what a user types: drop `-` and spaces, upper-case, then O becomes 0 and I and L become 1. The result
must be 26 characters, all from the alphabet. The normalised code is the HMAC key.

**Displaying:** groups of 4 separated by `-`: `7K3M-9XQ2-HD4W-R8TN-B6FY-C1ZA-PM`.

**The pairing URI** (the content of the QR code):

    netmike://pair?v=1&code=<normalised code>&hub=<percent-encoded hub name>

| Parameter | Required | Meaning |
|---|---|---|
| `v` | yes | Protocol version: `1`. The app refuses a QR code with a higher version ("update the app") or a lower one. |
| `code` | yes | The pairing code |
| `hub` | no | The game's name for display, percent-encoded (UTF-8; unreserved characters `A-Z a-z 0-9 - . _ ~` as they are). The app cuts it to 40 characters. |

The `netmike://pair?` prefix is matched without regard to case. Unknown parameters are ignored, so that later
versions can add some; a `#fragment` is ignored. The phone needs no address: the hub connects to it.

### 8.4 Signalling connection

| Item | Value |
|---|---|
| URL | `wss://<phone address>:<port>/netmike/1` (IPv6: `wss://[addr]:port/netmike/1`) |
| TLS | The phone's certificate is self-signed, made when its session starts. **Do not verify it**: authenticity comes from the HMAC handshake, which also binds the WebRTC session. TLS still hides the signalling from passive listeners. |
| Messages | JSON objects as WebSocket text messages, at most 64 KiB. Every message has a string field `t`, its type. |
| Before connecting | Check that the address is a local one ([8.12](#812-local-addresses-only)) |
| Timeouts (reference hub) | 5 s to open the WebSocket; 15 s from starting to connect until the data channels are open |

The phone accepts one hub at a time: the first to authenticate. Any other gets `{"t":"error","message":"busy"}`, and the
WebSocket is closed. A connection that does not send a valid `auth` within 10 s is dropped, as is an authenticated one
whose data channels are not open 10 s later. The phone keeps at most 8 connections that have not authenticated; for
another, it drops the oldest from the address with the most.

### 8.5 Handshake messages

`Np` is the phone's nonce and `Nh` the hub's: each is 32 random bytes as 64 lowercase hex characters, new for each
connection. `MAC(label, parts...)` is defined in [8.6](#86-mac-construction).

| # | Direction | Message | Receiver checks |
|---|---|---|---|
| 1 | phone to hub | `{"t":"challenge","v":1,"nonce":Np}` | `v` is 1 (an integer); `nonce` is 64 lowercase hex characters |
| 2 | hub to phone | `{"t":"auth","nonce":Nh,"mac":MAC("hub-auth",Np,Nh)}` | `nonce` is 64 characters; `mac` matches. Else the phone sends `{"t":"error","message":"authentication failed"}` and closes. |
| 3 | phone to hub | `{"t":"auth-ok","mac":MAC("phone-auth",Np,Nh)}` | `mac` matches. Else the hub closes: the phone has a different code. |
| 4 | hub to phone | `{"t":"offer","sdp":S,"mac":MAC("offer",Np,Nh,S)}` | `mac` matches over the exact SDP text |
| 5 | phone to hub | `{"t":"answer","sdp":A,"mac":MAC("answer",Np,Nh,A)}` | `mac` matches over the exact SDP text |

Any other message, or one out of order, ends the connection. Either side may send `{"t":"error","message":TEXT}`
before closing. The phone sends `"authentication failed"` and `"busy"`.

The hub creates its peer connection only after message 3, so a phone that does not know the code never sees an SDP.
The SDP of each side carries the fingerprint of its DTLS certificate; because messages 4 and 5 are authenticated, a
man in the middle without the code can neither read nor change anything sent over the data channels.

**When a connection fails**, the reference hub waits before connecting to that phone again: 3 s after an ordinary
failure, 15 s when the phone has said twice in a row that it is busy with another hub, 30 s after an authentication failure
(the phone has another hub's code, or an old one), and 60 s after a non-local address.

### 8.6 MAC construction

```
MAC(label, part1, part2, ...) = lowercase hex of HMAC-SHA256(key, message)

key     = the normalised pairing code, as its 26 ASCII bytes
message = field("netmike1") || field(label) || field(part1) || field(part2) || ...
field(x) = the length of x in bytes as a 32-bit unsigned big-endian integer, followed by the bytes of x (UTF-8)
```

The nonces go in as their 64 hex characters, and the SDP as the exact string sent in the `sdp` field. Compare MACs in
constant time. The result is 64 hex characters.

Labels: `hub-auth`, `phone-auth`, `offer`, `answer`.

### 8.7 WebRTC peer connection

| Item | Value |
|---|---|
| Roles | The hub is the offerer and creates every data channel; the phone answers |
| ICE servers | None: host candidates only, so traffic cannot leave the local network |
| Candidates | Not trickled. Each side sends its description only once candidate gathering is complete, so the SDP holds every candidate that may be used. |
| Candidates left out | Those with an address that is not local ([8.12](#812-local-addresses-only)), and those of the other IP version than the signalling connection. Each side leaves them out of the SDP it sends, and ignores them in the one it gets (after checking its MAC). ICE prefers IPv6: with public IPv6 addresses in the SDP it would connect over those, and both sides would then refuse the connection. |
| SCTP maximum message size | 16 KiB |
| After connecting | Check that the remote address is a local one; else close |

Data channels, created by the hub before it makes the offer:

| Label | Reliability | Content |
|---|---|---|
| `control` | Reliable, ordered | JSON text messages ([8.8](#88-control-channel)) |
| `pitch` | Unordered, no retransmissions (`maxRetransmits` 0) | Binary pitch packets ([8.9](#89-pitch-packets)) |
| `audio` | Unordered, no retransmissions | Binary audio packets ([8.11](#811-audio-packets)) |

The phone closes any data channel with another label. When it has all three, it closes the WebSocket. The hub counts
the connection as up when the peer connection is connected and all three channels are open; then it closes its end of
the WebSocket too, sends a first ping, and, if the slot wants audio, a `mode` message. Phones start every connection
in pitch mode. If the slot wants idle, the hub sends that once hello has said that the phone knows it.

If the WebSocket closes before the hub has the authenticated answer, the connection has failed. After that, a closing
WebSocket is expected.

### 8.8 Control channel

JSON text messages. Receivers ignore types they do not know.

| Direction | Message | Meaning |
|---|---|---|
| phone to hub | `{"t":"hello","name":N,"colour":C,"analyzer":A,"analyzers":[A,...],"modes":[M,...]}` | Sent when `control` opens. `N`: the player name. `C`: the colour the player chose, `"#rrggbb"` (sRGB). `A`: the pitch analysis it runs now, always `"performous-analyzer"` at first. `"analyzers"`: every analysis it can run, `"performous-analyzer"`, `"usdx-analyzer"` and `"vocaluxe-analyzer"`; older phones leave it out and run Performous' only. `"modes"`: every mode it knows, `"pitch"`, `"audio"` and `"idle"`; older phones leave it out and know only the first two. |
| hub to phone | `{"t":"welcome","slot":I,"colour":C}` | The reply to hello. `I`: the slot, from 1. `C`: the colour the game shows for this player, `"#rrggbb"`: the one asked for, or the nearest that is distinct enough ([8.13](#813-colours)). |
| hub to phone | `{"t":"ping","id":I,"t1":T}` | At least once a second (the reference hub: every 500 ms). `I`: an integer, increasing. `T`: the hub's clock, µs. |
| phone to hub | `{"t":"pong","id":I,"t1":T,"t2":U}` | The reply, sent at once. `I` and `T` copied from the ping; `U`: the phone's clock when it replied, µs. |
| hub to phone | `{"t":"mode","mode":"pitch"\|"audio"\|"idle"}` | What to send while not muted. `"idle"`: nothing. Send that only to a phone that listed it in hello: an older one ignores it, and goes on sending what it was sending, which may be its voice. Ask it for `"pitch"` instead. |
| hub to phone | `{"t":"analyzer","name":A}` | Which pitch analysis to run, one the phone listed in hello: `"performous-analyzer"`, `"usdx-analyzer"` or `"vocaluxe-analyzer"`. Every connection starts with Performous'; the reference hub sends this after welcome only when the game wants another. The phone switches at its next frame. |
| phone to hub | `{"t":"state","mode":"pitch"\|"audio"\|"idle","muted":B,"analyzer":A}` | What the phone is doing: sent right after hello, in reply to every `mode` and `analyzer` (even one that changes nothing, or that it does not know), and whenever the user mutes or unmutes. `A`: the pitch analysis it runs; older phones leave it out (Performous'). |

The hub should sanitise the name ([8.14](#814-names)) and give one to a phone that sends none (the reference hub:
`"Player N"`). A colour that is not `#rrggbb` counts as blue (`#0000ff`).

**Keepalive.** A phone that receives no ping for 3 s ends the session: the hub crashed, or the phone went out of
range, and neither closes anything. The app then goes back to "Scan to Connect" and turns the microphone off. The
reference hub likewise ends a connection on which nothing at all has arrived for 4 s: a little longer, so that the phone
is listening again by the time the hub tries to reconnect.

### 8.9 Pitch packets

Sent on the `pitch` channel in pitch mode, while not muted. Little-endian throughout.

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 1 | u8 | Version: 1 |
| 1 | 1 | u8 | Type: 1 (pitch) |
| 2 | 2 | u16 | Frame count `n`, 1 to 32 |
| 4 | 4 | u32 | Sequence number of the first frame |
| 8 | 16 × `n` | | Frames |

Each frame:

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 8 | i64 | `captureUs`: when the sound was captured, on the phone's clock (µs): the centre of the analysis window (Performous': 2048 samples; USDX's: 4096; Vocaluxe's: the middle of the three windows of its median, 2048 samples at 44.1 kHz each, 1024 apart) |
| 8 | 4 | f32 (IEEE 754) | `freq`: Hz; 0 = no tone |
| 12 | 4 | f32 | `stableDb`: the analyser's stable level, dB (USDX's and Vocaluxe's analyses: the window's peak, dBFS) |

The packet is `8 + 16 × n` bytes exactly. Frame `i` has sequence number `first + i` (wrapping at 2^32).

**Validation** (the reference hub drops the whole packet if any of these fails; after 50 bad packets it ends the
connection):

- version 1, type 1, `1 <= n <= 32`, and the size matches;
- `freq` is finite, and either 0 or between 20 and 5000;
- `stableDb` is not NaN and at most 50. Below -200 (the analyser reports silence as minus infinity) counts as -200.

**What the app sends.** The analyser makes a frame every 10 ms (100 a second). Every second frame (every 20 ms) the
app sends a packet holding the last 8 frames, so each frame is sent 4 times. A lost packet costs nothing as long as
one of the next three arrives. When it resumes sending after muting, audio mode or idle mode, its first packet holds only new
frames.

**Receiving.** Keep the highest sequence number seen. Skip frames at or below it (duplicates); a jump of more than 1
means frames were lost. The reference hub counts a jump of 1000 or more as a restart rather than as lost frames.
After the phone has stopped sending pitch (muted, or audio or idle mode), start the sequence check afresh when it resumes.

### 8.10 Clocks and latency

Each side uses its own monotonic clock in microseconds. The hub estimates the offset with the pings:

```
t1 = hub clock when the ping was sent
t2 = phone clock when the pong was sent      (from the pong)
t3 = hub clock when the pong arrived
rtt    = t3 - t1
offset = t2 - (t1 + t3) / 2                  (phone clock minus hub clock)
```

Keep the last 20 samples and use the offset of the one with the smallest round trip: it had the least room for
uneven delay. A frame was then captured at `captureUs - offset` on the hub's clock. Until the first pong arrives,
use the time the frame arrived. Also use that for a frame that seems to have been captured after it arrived, so that a
phone with a wrong clock cannot make an old note look current.

On the phone, `captureUs` is the centre of the analysis window that produced the frame: the analyser's FFT covers
1024 samples, so this is about 10.7 ms (at 48 kHz) before the newest sample analysed. The app takes the capture time
from Android's audio timestamps.

### 8.11 Audio packets

Sent on the `audio` channel in audio mode, while not muted. Little-endian.

| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 1 | u8 | Version: 1 |
| 1 | 1 | u8 | Type: 2 (audio) |
| 2 | 2 | u16 | 0 (reserved) |
| 4 | 4 | u32 | Sequence number |
| 8 | 8 | i64 | `captureUs`: the phone's clock at the frame's first sample |
| 16 | 1 to 1275 | | One Opus packet |

The Opus stream is 48000 Hz, mono, 20 ms per packet (960 samples). The app encodes with the VoIP application at
32 kbit/s, with in-band forward error correction (expecting 10 % loss): each packet also carries a coarse copy of the
previous frame. With its Higher Bitrate Sound option on, it encodes with the audio application at 96 kbit/s, without error
correction. Its user can switch at any time, also in the middle of a stream; a decoder needs to do nothing about it, and
asked for the error-correction data of a packet that has none, conceals the loss instead.

The reference hub, receiving:

- drops packets that arrive late (sequence number not above the last one);
- for a gap of up to 3 packets, conceals the missing audio: the decoder's packet-loss concealment for all but the
  last missing frame, then the last one from this packet's error-correction data. It skips longer gaps;
- buffers each phone's audio (`hub/voice_buffer.cc`) and starts playing once 60 ms (`HubOptions::audioBufferMs`) are
  queued, besides what the audio callback takes at once; if 140 ms more than that build up, it drops back. If a phone's
  buffer runs dry, it waits for as much again;
- plays up to 0.3 % faster or slower to keep the buffer at that level: the phone's clock and the sound card's never run
  at quite the same speed, so it would fill up or run dry in time.

### 8.12 Local addresses only

Both sides refuse anything but local network addresses, before connecting and again once the peer connection is up:

| IPv4 | IPv6 |
|---|---|
| 10.0.0.0/8, 127.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, 169.254.0.0/16 | ::1, fe80::/10, fc00::/7, and IPv4-mapped forms of the IPv4 ranges |

Names are refused: resolve them first.

### 8.13 Colours

The hub gives each phone the colour it asked for, unless that looks too like a colour that another phone, or a
microphone of the game's own, already has. "Too like" is measured in OKLab (Björn Ottosson's perceptual colour
space): two colours are distinct enough when the straight-line distance between them there is at least 0.1. Red and
crimson (0.077 apart) are too close; dodger blue and deep sky blue (0.127) are far enough.

When the colour asked for is too close, the reference hub searches every fifth sRGB level (52³ colours) for the
nearest one that is far enough from all the others, counting a change of hue three times as much as a change of
lightness or saturation. So ivory beside white becomes a stronger yellow (`#f5f5af`), and red beside red a darker red
(`#cd140a`). If no colour is far enough from them all, it takes the one farthest from its nearest. See
`hub/colour_spacing.cc`.

A hub of your own need not use the same method, but should give each player a distinct colour and send it in
`welcome`: the app shows its user the colour the game gave.

### 8.14 Names

The hub accepts a player name as valid UTF-8 only: invalid bytes and overlong forms are dropped, as are control
characters (U+0000 to U+001F, U+007F to U+009F) and bidirectional overrides (U+202A to U+202E, U+2066 to U+2069),
which could make the name display misleadingly. Then it keeps at most 24 code points and trims spaces at both ends.
`sanitiseName()` does this.

### 8.15 Test vectors

Generated with the code in `common/protocol.cc`, and checked against an independent implementation (Python's `hmac`
and `struct`).

**Pairing code**

| | |
|---|---|
| Typed | `7k3m-9xq2-hd4w-r8tn-b6fy-c1za-pm` |
| Normalised | `7K3M9XQ2HD4WR8TNB6FYC1ZAPM` |
| Formatted | `7K3M-9XQ2-HD4W-R8TN-B6FY-C1ZA-PM` |
| URI, hub "Living Room PC" | `netmike://pair?v=1&code=7K3M9XQ2HD4WR8TNB6FYC1ZAPM&hub=Living%20Room%20PC` |

**MACs**, key `7K3M9XQ2HD4WR8TNB6FYC1ZAPM`, with
`Np = 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef` and
`Nh = fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210`:

| MAC | Value |
|---|---|
| `MAC("hub-auth", Np, Nh)` | `06c11d58230af7062fa7ab9822a3292dd98c108f1362beff74e2a3c80a325e4a` |
| `MAC("phone-auth", Np, Nh)` | `b1cdfe7b70f570d568935609f86790b856fef95a0fdacee8b78295cba39bfdbe` |
| `MAC("offer", Np, Nh, "v=0\r\n")` | `7973310b47e686f53a55567c0226492945a74c0930995a4ca31802e76c3598d8` |

**Pitch packet**: first sequence number 41; frames (1000000 µs, 220 Hz, -30.5 dB) and (1010000 µs, 0 Hz, -200 dB):

    010102002900000040420f000000000000005c430000f4c150690f000000000000000000000048c3

**Audio packet**: sequence number 7, capture time 123456789 µs, Opus bytes `f8 ff fe`:

    010200000700000015cd5b0700000000f8fffe

### 8.16 Compatibility

- The protocol version is 1 in the challenge (`v`), in the pairing URI (`v`), and in the first byte of every binary
  packet. A hub that does not support a phone's version ends the connection.
- Receivers ignore unknown control message types, unknown fields in JSON messages, and unknown pairing URI
  parameters. Later versions of version 1 may add those; anything else changes the version.
- Signalling has no room for additions: an unexpected message ends the connection.

---

## 9. The phone side

The app (`phoneapp/`, Kotlin Multiplatform with Compose; Android, and a desktop build for testing) is a thin UI around
`PhoneSession` (`common/phone_session.hh`), which does all the networking and analysis in C++ through JNI. A game
does not need to change it. For someone writing another client (a desktop microphone, or iOS), `PhoneSession` is the
reference:

```cpp
netmike::PhoneOptions o;
o.code = *netmike::normalisePairingCode(scanned);  // Or parsePairing(scanned)->code
o.name = "Alice";
o.colour = "#ff8c00";
o.sampleRate = 48000.0;                              // The microphone's rate, 8000 to 192000
netmike::PhoneSession session(o);                    // Listens on 47300 and advertises (Avahi builds)
// From the audio capture thread: mono float samples, and when the last one was captured (nowUs() clock)
session.feed(samples, count, lastSampleUs);
session.setMuted(true);                              // Any thread; tells the hub at once
session.setHighBitrate(true);                        // Any thread; the voice at 96 instead of 32 kbit/s
session.setMinLevel(-35.0f);                         // Any thread; notes below this input level (dB) are sent as silence
netmike::PhoneStatus s = session.status();           // State, hub, slot, colour, mode, pitch, level, counters
```

| `PhoneOptions` field | Default | Meaning |
|---|---|---|
| `code` | | The normalised pairing code |
| `name` | `"Net Mike"` | The player name sent in hello |
| `colour` | `"#0000ff"` | The colour asked for |
| `port` | 47300 | The WebSocket port; 0 = any free port |
| `sampleRate` | 48000 | Of the samples given to `feed()` |
| `advertise` | `true` | Advertise with mDNS from native code (Avahi builds; Android advertises with `NsdManager` instead) |
| `muted` | `false` | Start muted |
| `serviceName` | the player name | The mDNS instance name |

In pitch mode the session runs Performous' `Analyzer` on the samples, one frame per 10 ms. In audio mode it skips the
analysis, resamples to 48 kHz if need be (linear interpolation), and encodes 20 ms Opus frames. In idle mode it only
measures the level, for the app's meter; the app can also turn the microphone off then. Muted, it sends nothing.

What the app adds around it, on Android: capture with `AudioRecord` (the UNPROCESSED source where the device has one,
else VOICE_RECOGNITION; in audio mode with Noise Suppression on, VOICE_COMMUNICATION), mDNS advertising with `NsdManager`, a low-latency Wi-Fi lock, the QR scanner (CameraX and
ZXing), and, while it runs (from Scan to Connect until Disconnect), keeping the screen on and holding a low-latency
Wi-Fi lock. Android silences the microphone of an app in the background, so the app must stay
on screen while singing.

---

## 10. Testing

### 10.1 The phone app

Build and install it (needs JDK 17, CMake 3.28 and Ninja on `PATH`, and the Android SDK with platform 37 and NDK
29.0.14206865; see `phoneapp/README.md`):

    cd phoneapp
    ./gradlew :androidApp:assembleRelease
    adb install -r androidApp/build/outputs/apk/release/androidApp-release.apk

In the app: choose a player name and colour, tap Scan to Connect, and scan the game's QR code (or tap "QR code
failed? Type code"). The app then listens until a hub connects, and shows what it is sending: "Sending Pitch Data"
(green), "Sending Voice" (red), "Idle" (grey: nothing) or "Off" (amber, muted). The log is in the ⋮ menu.

The desktop build runs the same native code on a computer, with its microphone or a synthesised voice:

    NETMIKE_MIC=tone ./gradlew :composeApp:run --args="--code <pairing code> --name Tone --start"

It advertises with mDNS only on Linux, and every hub on the network will see it.

### 10.2 testhub

`testhub` is a hub with a console monitor: the reference for what a game should see. Use it to try phones without a
game, and to compare with a hub of your own.

    build/testhub/testhub

At start it shows the pairing QR code (a PNG in `$TMPDIR`, opened with `xdg-open`, deleted at exit) and puts the
code in the status bar. It accepts 4 phones. Each slot's box shows the phone's address, player name and colour, round
trip, frame age, frames and losses, and its pitch over the last seconds as a graph.

| Option | Meaning |
|---|---|
| `--slots N` | Phones to accept at start (default 4; 0: none) |
| `--code CODE` | Use this pairing code (default: a new one each run). Reusing one saves scanning again. |
| `--name NAME` | The hub name in the QR code (default: the host name) |
| `--no-qr` | Do not open the QR code at start |
| `--speakers-off` | Receive audio-mode phones without playing them |
| `--peer HOST[:PORT]` | Also connect to this phone (numeric local address; repeatable) |
| `--no-mdns` | Do not browse with mDNS (use with `--peer`) |
| `--log FILE` | Log file (default `testhub.log` in the current directory) |
| `--verbose` | Include libdatachannel's debug output in the log |

In the monitor, F10 (or Alt+F, Alt+M, or the mouse) opens the menu: Microphones > Add/Remove changes the number of
slots, Microphones > Pairing QR code shows the QR code again, and Audio switches every phone between Pitch Data,
Voice and Idle and turns the speakers on or off. Each box's `[ Pitch Data ]` / `[ Voice ]` / `[ Idle ]` button, or the slot's number key,
switches that phone. The log has every handshake step, the clock estimates, and frame statistics every 5 seconds.

### 10.3 minimal_hub and minimal_hub_c

`build/examples/minimal_hub` prints the pairing code and URI, then each slot's note whenever one changes. It takes
`--slots N`, `--code CODE` and `--peer HOST[:PORT]`.

`build/examples/minimal_hub_c [performous|usdx|vocaluxe] [PEERS]` does the same through the C API, and draws the QR code
in the terminal. It is the quickest way to try a phone with another game's pitch analysis.

### 10.4 Testing a hub of your own

1. Run your hub and pair the phone app with its QR code.
2. Check the handshake against `testhub.log` from a run with the same phone: the same steps should appear in the same
   order.
3. Sing a scale and compare your hub's frequencies with testhub's graph, or the note the app shows.
4. Check failure handling: a wrong pairing code (the app logs "hub failed authentication"), turning the phone's Wi-Fi
   off (your hub should see the connection end; the phone gives up after 3 s without pings), and muting.
5. Use the test vectors in [8.15](#815-test-vectors) for the MACs and packet formats.

### 10.5 Automatic tests

`tests/` runs a real hub against a real phone session on one computer, with a synthesised voice: no phone, microphone or
mDNS needed, only a network interface that is up. It is built with the rest (`-DNETMIKE_BUILD_TESTS=OFF` leaves it out):

    ctest --test-dir build --output-on-failure

`send_modes_test` changes between pitch, audio and idle mode and checks what the phone sends and what the game gets,
that an idle phone stays connected, and that a phone which does not know idle mode is asked for pitch.
`min_level_test` checks that a phone with a minimum level (`setMinLevel()`) hears its own singer and not a quieter one nearby.

### 10.6 Troubleshooting

| Symptom | Likely cause |
|---|---|
| The hub never finds the phone | Not on the same network or VLAN; a guest Wi-Fi with client isolation; mDNS blocked. Try `--peer <address>:47300` with an address the app shows. On Linux, is `avahi-daemon` running? |
| "phone failed authentication (different pairing code?)" | The phone has another code: scan again |
| "phone refused: [busy]" | The phone is connected to another hub |
| Connected, but no pitch | The app went to the background (Android silences it); the phone is muted, or in audio or idle mode (`SlotView::sending`) |
| "Refusing ...: not a local network address" | The phone's address is not private or link-local, for example on a network that uses public addresses internally |
| Pitch arrives late or in bursts | Wi-Fi power saving, which can hold packets back for 100 ms or more; compare `ageMs` and `rttMs`. The app holds a low-latency Wi-Fi lock while it runs. |

---

## 11. Security

- **Off by default.** With no slots, a hub connects to nothing; with no `Hub`, nothing listens and nothing is
  advertised. The phone listens only while its user has started it.
- **No inbound port on the game's computer.** The hub only connects out.
- **Local network only.** Both sides check every address, and WebRTC has no ICE servers, so no relay and no
  connection through the internet.
- **Mutual authentication** with the 128-bit pairing code (HMAC-SHA256 with fresh nonces from both sides), before
  any WebRTC is set up. 128 bits cannot be guessed, not even offline from a captured MAC.
- **Encryption.** The signalling is TLS; everything after it is DTLS, with both sides' certificate fingerprints
  authenticated by the code. The TLS certificate is not checked, and need not be.
- **Fixed slots.** The game's user decides how many phones can connect; no phone can take more, and only a phone that
  knows the code takes one.
- **Strangers cannot keep a phone busy** by connecting to it and saying nothing: it goes on listening until a hub has
  authenticated, and limits how many unauthenticated connections there are, and for how long.
- **The phone's user controls the microphone.** It is on only while a hub is connected, and, if the user
  chose so in Options, off in idle mode; Mute is always available,
  and only the phone's user can use it. The app always shows what it is sending.
- **Untrusted input.** Names, and other text that is logged or shown, are sanitised, colours parsed strictly, packets checked for size and range, and
  signalling messages limited to 64 KiB. Text another device sent, other than a player's name, is shown in `[` and `]`
  (`quoteForeign`), so that it cannot pass for the game's or the app's own words; testhub and the app show it in
  another colour.
- **Only what the game asked for.** Voice from a phone is played only while its slot is in audio mode, whatever the
  phone says it sends.
- **Fair to real phones.** The hub tries at most 16 phones at once that have not authenticated, and at most 2 of them
  at one address, so one device advertising many fake phones cannot keep the real ones waiting. An address that never
  answers as a Net Mike is tried less and less often, down to once a minute.
- **Bounded work.** At most 256 messages from one connection wait for the hub's thread; more are dropped (and logged),
  so a phone that sends too fast cannot fill the game's memory.

The pairing code is the only secret, and it proves **both** sides: a phone knows a hub by the code alone. So anyone
on the local network who has seen it (on the screen, or in a photo of it) can, until the game makes a new code:

- connect a phone while there is a free slot, and sing or talk into the game; and
- **pose as the hub** to phones on the network: a phone that is listening (its app started, and not connected to the
  real hub) takes the first hub that knows the code. That hub can ask for the phone's voice, and gets it. The phone shows
  that it is sending its voice (the red "Sending Voice"), and its user can mute it or disconnect.

This is accepted: Net Mike is for a room of people singing together, who see the screen anyway. Where that is not
enough, show the QR code only while phones are being paired, and make a new code (every phone then scans again)
when people who should not have it have seen it.

---

## 12. Limitations

- **mDNS only on Linux** in the libraries (Avahi). On Windows and macOS a hub built from this code finds no phones by
  itself: use `HubOptions::manualPeers`, or browse with Bonjour or DNS-SD and pass the results in. Windows
  (`DnsServiceBrowse`) and macOS (`dns_sd`) support is still to do.
- **IPv4 only** from mDNS.
- **The C API covers singing only**: no voice between songs (`setMode`, `mixAudio`, `readAudio`), reserved colours or `scanNow()` yet.
- **One pairing code per hub.** Better would be a separate key for each phone once paired.
- **Android only** for phones. iOS would need an `AVAudioEngine` microphone, `NWListener` advertising and a Kotlin
  binding instead of JNI; the Kotlin and C++ code would carry over.
- **The app must stay on screen**: there is no foreground service yet.
- **arm64 only** in the Android build; add ABIs in `phoneapp/androidApp/build.gradle.kts`.

---

## 13. Constants

| Constant | Value | Where |
|---|---|---|
| `NETMIKE_API_VERSION` | 1: the C API's version | `netmike.h` |
| `kProtocolVersion` | 1 | `protocol.hh` |
| `kServiceType` | `_netmike._tcp` | `protocol.hh` |
| `kDefaultPort` | 47300 | `protocol.hh` |
| `kWebSocketPath` | `/netmike/1` | `protocol.hh` |
| `kMaxSignallingMessage` | 64 KiB | `protocol.hh` |
| Data channel labels | `control`, `pitch`, `audio` | `protocol.hh` |
| `kHubSilenceLimitUs` | 3 s: the phone ends a session without pings | `protocol.hh` |
| `kPhoneSilenceLimitUs` | 4 s: the hub ends a connection on which nothing arrives | `protocol.hh` |
| `kMaxFramesPerPacket` | 32 | `protocol.hh` |
| `kAudioRate`, `kAudioFrameSamples` | 48000 Hz, 960 (20 ms) | `protocol.hh` |
| `kMaxOpusPacket` | 1275 bytes | `protocol.hh` |
| `Hub::kMaxSlots`, `NETMIKE_MAX_SLOTS` | 11 | `hub.hh`, `netmike.h` |
| `Hub::kDefaultColour` | `0x0000FF` | `hub.hh` |
| `kMinColourDistance` | 0.1 (OKLab) | `colour_spacing.hh` |
| Ping interval | 500 ms | `hub.cc` |
| Handshake timeout, hub | 15 s | `hub.cc` |
| Connections at once to phones not authenticated yet | 16 | `hub.cc` |
| Retry after failure / busy again / authentication failure / non-local address | 3 s / 15 s / 30 s / 60 s | `hub.cc` |
| Clock samples kept | 20 | `hub.cc` |
| Pitch history | 12 s, at most 2400 frames | `hub.cc` |
| Bad packets before disconnecting | 50 | `hub.cc` |
| Audio jitter buffer | 60 ms (`audioBufferMs`), at most 140 ms more; speed change at most 0.3 % | `hub.hh`, `voice_buffer.cc` |
| Handshake timeout, phone | 10 s to authenticate, then 10 s to open the data channels | `phone_session.cc` |
| Unauthenticated connections to a phone | 8 | `phone_session.cc` |
| Frames per pitch packet sent | 8, every 20 ms | `phone_session.cc` |
| Opus bit rate | 32 kbit/s, FEC on, 10 % expected loss; Higher Bitrate Sound: 96 kbit/s, FEC off | `phone_session.cc` |
| Freshness threshold in Performous | 250 ms | `integrations/performous/netmikes.cc` |

---

## 14. C API

`libnetmike` is the hub library behind a plain C header, `capi/netmike.h`, for games not written in C++. It does what
`netmike::Hub` does, and adds nothing but the pairing QR code. The header documents every function in full; this section
is the overview. `examples/minimal_hub_c.c` is a complete program.

### 14.1 Building and installing

    cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/where/you/want/it
    cmake --build build -j --config Release
    cmake --install build --config Release

This installs `libnetmike.so` (macOS: `libnetmike.dylib`; Windows: `netmike.dll`), `netmike.h` and a pkg-config file, so
a game's build finds it with `pkg-config --cflags --libs netmike`. Give the prefix when configuring, as here: the
pkg-config file holds it. Add `-DNETMIKE_BUILD_TESTHUB=OFF` to build without ncurses and PortAudio.

Libraries that had to be downloaded are linked into it; installed ones (OpenSSL, and Opus, Avahi and qrcodegen if found)
stay shared, and have to be on the player's computer too. Only the `netmike_*` functions are visible from outside, so
nothing in it can clash with the game's own libraries.

Tested on Linux only so far. The Windows and macOS builds have never been tried.

### 14.2 Functions

| Function | C++ equivalent | What it does |
|---|---|---|
| `netmike_api_version()` | | The library's `NETMIKE_API_VERSION`. Check it once, at start. |
| `netmike_create(code, analyzer, slots, flags, peers, error, error_size)` | `Hub(options)` | Starts a hub. `NULL` on failure, with the reason in `error`. A `NULL` code makes a new one. |
| `netmike_destroy(hub)` | `~Hub()` | Stops it. After the last hub it also does the `rtc::Cleanup()` of [5.9](#59-shutting-down). |
| `netmike_set_slots(hub, slots)` | `setSlotCount()` | How many phones to accept |
| `netmike_latest_pitch(hub, slot, &pitch)` | `latestPitch()` | The newest pitch, for the scoring loop |
| `netmike_slot_info(hub, slot, &info)` | `view()` | State, player name, colour, mute, pitch analysis, latency and a status line |
| `netmike_pairing_code(hub, buffer, size)` | `formatPairingCode()` | The code, for reading and typing |
| `netmike_pairing_uri(hub, hub_name, buffer, size)` | `pairingUri()` | What the QR code holds |
| `netmike_pairing_qr(hub, hub_name, modules, size)` | | The QR code itself, one byte per square |
| `netmike_next_log(hub, buffer, size)` | `HubOptions::log` | The next log line, until it returns 0 |

### 14.3 Differences from the C++ API

- **No callbacks.** The game polls instead, so none of its code ever runs on the hub's threads. A player has joined when
  `netmike_slot.name` is no longer empty, and has left when it is empty again.
- **Age, not a timestamp.** `netmike_pitch.age_us` is `nowUs() - hubUs`, so the game needs no common clock. The
  250 ms rule of [5.4](#54-read-the-pitch-in-the-scoring-loop) is `age_us < 250000`.
- **No exceptions** leave the library, and the caller owns every buffer. Functions that return a string return its whole
  length, as `snprintf` does.
- **Floating-point exceptions.** Free Pascal and Delphi programs normally run with these on, and C++ code does not expect
  them. The library turns them off for its own threads and calls, and leaves the game's setting as it was.

### 14.4 Calling it from another language

The calling convention is C's (`cdecl`), and the structs have no padding: `netmike_pitch` is 16 bytes, `netmike_slot` 408.

| C | Free Pascal | C# |
|---|---|---|
| `int32_t`, `uint32_t`, `int64_t` | `Int32`, `UInt32`, `Int64` | `int`, `uint`, `long` |
| `float` | `Single` | `float` |
| `netmike_hub*` | `Pointer` | `IntPtr` |
| `char const*` (UTF-8, ends with a NUL) | `PAnsiChar` | `byte[]` |
| `char*` with a size | `PAnsiChar` | `byte[]` |
| `char name[128]` in a struct | `array[0..127] of AnsiChar` | `fixed byte name[128]` |

### 14.5 Scoring as UltraStar Deluxe does

With `NETMIKE_ANALYZER_USDX`, turn a fresh pitch with `freq > 0` into USDX's own values
([5.4](#54-read-the-pitch-in-the-scoring-loop) explains them):

```
MaxVolume = 10 ^ (level_db / 20)
ToneValid = min(MaxVolume * boost, 1) >= threshold      (boost: 1, 2, 4 or 8)
ToneAbs   = round(12 * log2(freq / 440)) + 33
Tone      = ToneAbs mod 12
```

An older phone app may not have USDX's analysis and goes on with Performous': `netmike_slot.analyzer` says which one it
runs. `freq` is then any frequency, so `ToneAbs` can fall outside USDX's 0 to 48, and `level_db` is a different measure.

### 14.6 Versions

`NETMIKE_API_VERSION` changes when existing callers would break, and is the number in the name `libnetmike.so.1`. New
functions do not change it. It is separate from Net Mike's version and from the wire protocol's.
