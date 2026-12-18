===== Net Mike test hub =====

Console test hub: the karaoke game's side of Net Mike, with a monitor showing every slot, its connection and the pitch
arriving. Use it to try the phone app without a game, or to see what a phone sends while you write your own hub.

  * `../hub/hub.cc`: the hub library, the same code Performous links (slots, discovery, connect, authenticate, receive
    pitch and audio). No UI code.
  * `ui.cc`, `main.cc`: the ncurses monitor.
  * `audio_out.cc`: plays phones in audio mode through PortAudio.
  * `piano.cc`: plays the pitch data received as piano-like notes, mixed into the same output.
  * `pairing_qr.cc`: the pairing QR code, written as a PNG to the temporary directory and opened in the desktop's image
    viewer.

Shared with the phone app (`../phoneapp`):

  * `../common/protocol.hh`: the wire protocol, documented at the top.
  * `../common/phone_session.hh`: the phone side: listen, advertise, authenticate the hub, answer its WebRTC offer, and
    stream pitch from Performous' own `Analyzer` (`../analyzer/performous`, built as the `performous_analyzer` library).
  * `../common/discovery.hh`: mDNS browse and publish through Avahi.
  * `../cmake/`: dependency lookup and download (`NetMikeDeps.cmake`) and the library targets (`NetMikeTargets.cmake`).

==== Build ====

From the repository's top directory:

    cmake -S . -B build
    cmake --build build -j --config Release

Needs CMake 3.28+, a C++17 compiler, OpenSSL 3, ncursesw and PortAudio (`portaudio19-dev`); Avahi
(`libavahi-client-dev`) for mDNS on Linux. Installed copies of nlohmann/json, libdatachannel, Opus (`libopus-dev`)
and qrcodegen (`libqrcodegencpp-dev`) are used if present. Otherwise CMake downloads pinned release
archives over HTTPS and checks their SHA-256 before use (see `../cmake/NetMikeDeps.cmake`).
`-DNETMIKE_ALLOW_DOWNLOADS=OFF` forbids downloads. `-DNETMIKE_TLS=MbedTLS` uses a downloaded Mbed TLS instead of
the system OpenSSL, as the Android build does.

==== Run ====

    build/testhub/testhub                       # opens the pairing QR code; the code is also in the status bar

At start, testhub writes the pairing QR code to `$TMPDIR` (else `/tmp`) as `netmike-pairing-XXXXXX.png`, readable only by
you, and opens it with `xdg-open` (macOS: `open`). The pairing code is printed under the QR code, for typing into the
app if scanning fails. Microphones > Pairing QR code opens it again; `--no-qr` skips it at
start. The file is deleted when testhub exits. Scan it with the phone app. The QR code holds
`netmike://pair?v=1&code=<pairing code>&hub=<host name>` (`--name` changes the name).

Microphones > Add/Remove sets how many Net Mikes to accept: 4 at start (`--slots`; 0 accepts none). The Hub class
itself (`HubOptions::initialSlots`) accepts none until told to.
F10 opens the menu (also Alt+F, Alt+M, or the mouse). The connection log, including the handshake steps, clock
estimates and frame statistics, goes to `testhub.log` in the current directory.

Pitch Data, Voice or Idle: each slot asks its phone for Pitch Data (singing, the default), Voice (chatting) or nothing
(Idle). Click the `[ Pitch Data ]`, `[ Voice ]` or `[ Idle ]` button in the slot's border, or press the slot's number
(1-9) for the next of them; Audio > Everyone: Pitch Data / Everyone: Voice / Everyone: Idle switches them all. The tag in
each box's border shows what the phone reports it is sending, in the app's words: Sending Pitch Data, Sending Voice,
Idle or Off (muted), with `-> Voice` while it has not yet done what was asked. A phone with an older app does not
know Idle: it goes on with (or back to) Pitch Data, and shows `-> Idle`. Audio is played on the default output after a 60 ms jitter buffer; Audio > Speakers
on/off (or `--speakers-off` at start) silences it, e.g. when a phone near the speakers starts to howl. Only the phone
can mute itself.

Piano: pitch data is also played as piano-like notes, so you can hear what the hub receives. Each slot's pitch is
rounded to the nearest semitone and strikes a note when singing starts or moves to another note (it must hold for 40 ms,
and move 0.7 semitones from the sounding note, so vibrato does not retrigger it). Louder singing strikes harder. The note
is damped 80 ms after the tone stops. Audio > Piano on/off (or `--no-piano` at start) switches it; Speakers off silences
it too. With speakers near a phone, the phone can pick up the piano and send it back as pitch.

Finding phones: by mDNS (Avahi on Linux; on Windows the system's DNS-SD, Windows 10 version 1809 or later, NOT
tested yet). When mDNS has found no phone for 10 s and a slot is free, testhub falls back to scanning the local network
for port 47300, again after 30 s, 1 minute and every 2 minutes while that lasts. That is a last resort, not what good
software does: every run is logged with why, where and what it found (see `../hub/network_scan.hh` and the top-level
README's "Finding phones"). `--no-scan` turns it off; Microphones > Scan network now runs one at once, either way.

Pitch analysis: phones run Performous' by default; `--analyzer usdx` asks them for UltraStar Deluxe's instead (exact
semitones, C2 to C6), and `--analyzer vocaluxe` for Vocaluxe's (exact semitones, C2 to G#6, a new one every 23 ms).
Each box shows which one its phone runs, after the pitch: (Performous), (USDX) or (Vocaluxe).

Without mDNS or the scan: `testhub --no-mdns --no-scan --peer 192.168.1.20:47300`.
`testhub --code <code>` reuses a code across runs.

==== How a connection works ====

  - The phone listens; the hub connects out. The game therefore needs no inbound firewall rule.
  - Discovery uses the OS's mDNS service, which already has a firewall allowance.
  - Both sides prove they know the pairing code (HMAC-SHA256) before anything else. They then authenticate the WebRTC
    offer and answer, which binds the DTLS session, so everything after that is encrypted and authenticated.
  - Only local-network addresses are used: there are no ICE servers, and both ends check the peer address.
  - Pitch frames are stamped with the phone's capture time. The hub estimates the clock offset with pings and reports
    each frame's age on arrival.

==== Limitations of this proof of concept ====

  - One pairing code for the hub, new each run unless `--code` is given, so each run needs a new scan. Better: a
    separate key for each phone once paired.
  - mDNS through Avahi (Linux) and DNS-SD (Windows 10 1809+, NOT tested, browsing only). macOS (`dns_sd`) is still
    to do; there, and wherever mDNS is blocked, only the fallback network scan finds phones.
  - The UI uses POSIX `nl_langinfo`; on Windows it would need PDCurses and a small change.
  - IPv4 only from mDNS. IPv6 link-local addresses would need a zone index in the URL.
