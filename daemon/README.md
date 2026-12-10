# Net Mike Daemon (`netmiked`)

A **Microphone Receiver** for phones, like the receiver of a set of wireless microphones. It makes phones microphones for
**every application** on a Linux computer: voice chat, recording and streaming programs, and games that know nothing of
Net Mike. The daemon accepts phones as a karaoke game does, asks them for their voice, and
gives each one a microphone in PipeWire: "Net Mike 1", "Net Mike 2" and so on. Applications find these where they find
any other microphone, whether they use PipeWire, PulseAudio, JACK or ALSA (through PipeWire's replacements for them).

A karaoke game that supports Net Mike itself should be used without the daemon: it gets the pitch from the phone, which
is more exact and does not depend on the delay.

## Build and install

**Needs PipeWire as the sound server**, as most Linux distributions now have it (Debian 12 and later, Ubuntu 22.10 and
later, Fedora). On a computer with PulseAudio alone (Ubuntu 22.04, Linux Mint 21, Debian 11), or ALSA alone, the daemon
cannot add its microphones. `pactl info | grep "Server Name"` says which one a computer has: "PulseAudio (on PipeWire …)"
is PipeWire.

Building needs PipeWire 0.3.50 or later, and what the hub library needs ([API.md, section 3](../docs/API.md#3-building-the-hub-library)).
On Debian or Ubuntu:

    sudo apt install build-essential cmake pkg-config libssl-dev libopus-dev nlohmann-json3-dev libavahi-client-dev \
        libqrcodegencpp-dev libpipewire-0.3-dev

From the repository's top directory, for your own user only, without root:

    cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local -DNETMIKE_BUILD_TESTHUB=OFF
    cmake --build build -j --config Release
    cmake --install build --config Release

This installs `netmiked`, a systemd user service for it, and the C library. Give the prefix when configuring, as here: the
service file holds it.

## Use

    netmiked                                    # in a terminal: shows the pairing QR code, then what happens;
                                                # Enter shows the QR code again
    systemctl --user enable --now netmiked      # or as a service, from now on at every login
    netmiked --pair                             # shows the pairing QR code while the service runs
    journalctl --user -u netmiked               # the service's log

Scan the QR code with the Net Mike app. The phone shows "Sending Voice", and its microphone is in the applications'
lists. The microphones are there, silent, while no phone is connected, so that applications do not lose them.

The pairing code is kept in `~/.local/state/netmike/pairing-code`, so it stays the same when the daemon restarts, and a
printed QR code goes on working. When the connection is lost (Wi-Fi out of reach, or the daemon restarting), the app waits
1 minute to be connected again. After that, or after Disconnect, its Reconnect button does without scanning. Anyone on the
local network who has the code can connect a phone, and so speak into these microphones (in a call, say), now or at
any later time while the daemon runs; they can also pose as the daemon to phones that are not connected
([API.md, section 11](../docs/API.md#11-security)). Show the QR code only to those who should have it.
`netmiked --new-code` makes a new code; then restart the daemon, and pair every phone again.

The log has what a person needs: phones found, joining, leaving and muting, PipeWire, and what went wrong, said once
however often it happens again. `--verbose` adds every step of each connection, statistics every 5 seconds and
libdatachannel's messages. The pairing code is never logged: as a service, `netmiked --pair` shows it.

## Settings

On the command line, or in `~/.config/netmike/netmiked.conf`:

```
# One phone each
mics = 4
# How much louder to make the phones' voices, in dB
gain = 14
# Sound to hold back against network hiccups, in ms
buffer = 40
```

| Setting | Default | |
|---|---|---|
| `mics` | 2 | Microphones, and so phones at once (1 to 11) |
| `gain` | 14 | dB (-40 to 40). Phones send their microphone unprocessed, which is quiet. What would be too loud is rounded off. Each microphone also has its own volume in the desktop's sound settings. |
| `buffer` | 40 | ms (20 to 300). See below |
| `name` | the host name | This computer's name in the QR code |
| `peer` | none | `HOST[:PORT]` of a phone to connect to besides those mDNS finds (repeatable) |
| `mdns` | yes | Look for phones with mDNS |
| `scan` | no | While mDNS finds no phone, scan the local network for them ([Finding phones](../README.md#finding-phones)). Off here, unlike in a game: the daemon would do it every 2 minutes for as long as it runs. For networks that block mDNS; `peer` is the better way if the phone's address does not change. |

## Delay

From the phone's audio code to the application it is about 50 ms with the default buffer, measured on one computer. The
phone's own microphone and the Wi-Fi add to that. It is fine for talking and recording; singers who hear themselves
through it will notice.

`buffer` is the largest part. `netmiked --verbose` logs how often the sound "ran dry" for each phone every 5 seconds: if
that goes up, use a larger buffer; if it stays at 0, try a smaller one.

## Sound

In the app, ⋮ > Options has two switches for the voice, both off at first:

- **Higher Bitrate Sound**: 96 instead of 32 kbit/s, above all for singing and music.
- **Noise Suppression**: the phone's own, as in a call. Phones also set their level differently then: change `gain`, or the
  microphone's volume in the desktop's sound settings, if it is too loud or too quiet.

## Limitations

- The app must stay on the phone's screen; Android silences it otherwise.
- Phones get the first free microphone, in the order they connect, not always the same one.
- A phone sends its voice for as long as it is connected, whether an application is recording or not. Mute it in the app.
- PipeWire only: not PulseAudio's, JACK's or ALSA's own servers without it. Linux only.

## The code

- [`main.cc`](main.cc): the command line, the QR code, and the hub (`../hub/hub.hh`) with every slot in audio mode.
- [`pipewire_mics.cc`](pipewire_mics.cc): the microphones. Another sound system would be another class like it.
- [`settings.cc`](settings.cc): the configuration file and the saved pairing code.
- [`../hub/voice_buffer.cc`](../hub/voice_buffer.cc): the jitter buffer, which also makes up for the phone's clock and the
  computer's not running at the same speed.
