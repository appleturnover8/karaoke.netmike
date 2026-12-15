# Net Mike 1.0.2

**Released:** 2026-12-15, from the tag `v1.0.2` (commit `c40854fc521f740202db7bbd1bd9380c97ca323e`).

First release on F-Droid.

## Downloads

From the GitHub release [v1.0.2](https://github.com/appleturnover8/karaoke.netmike/releases/tag/v1.0.2):

| File | What it is | Size |
|---|---|---|
| [netmike-1.0.2.apk](https://github.com/appleturnover8/karaoke.netmike/releases/download/v1.0.2/netmike-1.0.2.apk) | The phone app, for Android 8 or newer (64-bit ARM phones and tablets) | 4.9MiB |
| [netmiked-1.0.2-x86_64.AppImage](https://github.com/appleturnover8/karaoke.netmike/releases/download/v1.0.2/netmiked-1.0.2-x86_64.AppImage) | `netmiked`, the Net Mike Daemon: phones as microphones for every application, through PipeWire | 8.1MiB |
| [testhub-1.0.2-x86_64.AppImage](https://github.com/appleturnover8/karaoke.netmike/releases/download/v1.0.2/testhub-1.0.2-x86_64.AppImage) | `testhub`: try phones without a game, with a live monitor of their pitch | 9.1MiB |
| [libnetmike-1.0.2-linux-x86_64.tar.gz](https://github.com/appleturnover8/karaoke.netmike/releases/download/v1.0.2/libnetmike-1.0.2-linux-x86_64.tar.gz) | `libnetmike`: the hub as a shared library with a C API, for games ([docs/API.md](https://github.com/appleturnover8/karaoke.netmike/blob/v1.0.2/docs/API.md)) | 1.3MiB |
| [netmiked.service](https://github.com/appleturnover8/karaoke.netmike/releases/download/v1.0.2/netmiked.service) | A systemd user service for `netmiked`, unpacked from the AppImage (see Installing) | 444B |
| [SHA256SUMS](https://github.com/appleturnover8/karaoke.netmike/releases/download/v1.0.2/SHA256SUMS) | The SHA-256 of each file, below | 463B |

## SHA-256

```
cb39b18618010e346cd983205a88cc9622c1deb4cf414628da8e953eee418262  netmike-1.0.2.apk
204997764e5506d957339c43d0c9cf79973b4c4ff3ac1ac14e01f97799cadf00  netmiked-1.0.2-x86_64.AppImage
050a1eafb140cec7866223bc499153ed07c4ea0113910b1d70091f633af0aad6  testhub-1.0.2-x86_64.AppImage
b0573bfdb7296a5322f4fc7f01d39be47e5fe0e2f2491783456374e4c5983d36  libnetmike-1.0.2-linux-x86_64.tar.gz
ec2e6adcdbbe920e080cb76e2c5dab67ac36cedd4a733a0bb8f50c118d89655e  netmiked.service
```

## Checking a download

A file is the one released here if its SHA-256 is the one above. In a terminal, in the folder with the download:

| System | Command |
|---|---|
| Linux | `sha256sum -c SHA256SUMS --ignore-missing` (with `SHA256SUMS` downloaded too): each file says `OK` |
| Linux, one file | `sha256sum netmike-1.0.2.apk` |
| macOS | `shasum -a 256 netmike-1.0.2.apk` |
| Windows (PowerShell) | `Get-FileHash netmike-1.0.2.apk -Algorithm SHA256` (it prints capitals; the letters are the same) |

Compare all 64 characters. A difference of even one means the file is damaged or is not this release: delete it.

A checksum shows that a download arrived as it was published. That it was published by Net Mike's author is
shown by where it comes from. The SHA-256 above are also kept in the repository, in
[`releases/v1.0.2/SHA256SUMS`](https://github.com/appleturnover8/karaoke.netmike/blob/master/releases/v1.0.2/SHA256SUMS), where any change to them shows
in its history. GitHub shows each download's SHA-256 too, on the release. And the app shows it by the key that
signed it.

**The app's signature.** Every Net Mike app is signed with the same key, whose certificate's SHA-256 is:

    5e70dba6a02850e11a1bcb92edaf10b35d5a7bc2d722e33c06af14b9b6738bd5

With the Android SDK's `apksigner`: `apksigner verify --print-certs netmike-1.0.2.apk` prints it, after
"certificate SHA-256 digest". Android itself checks it on every update: it will not install an update
signed with another key over the app. F-Droid builds the app from the same source and publishes it only if its
build is identical to this one.

## Installing

**The phone app.** Open `netmike-1.0.2.apk` on the phone, and allow your browser or file manager to install
apps when Android asks. Or, with the phone connected over USB: `adb install -r netmike-1.0.2.apk`.

**The AppImages** run on x86-64 Linux with glibc 2.39 or newer (`ldd --version` says which you have).
Make one executable and run it:

    chmod +x testhub-1.0.2-x86_64.AppImage
    ./testhub-1.0.2-x86_64.AppImage

An AppImage needs FUSE 2 (Debian, Ubuntu: `libfuse2`); without it, run it with `--appimage-extract-and-run`.

`netmiked` needs PipeWire as the sound server ([daemon/README.md](https://github.com/appleturnover8/karaoke.netmike/blob/v1.0.2/daemon/README.md)). To try it, run
the AppImage. To run it as a service, at every login, unpack it once: the service then runs without FUSE, which
its security settings would not allow, and in a third of the memory:

    chmod +x netmiked-1.0.2-x86_64.AppImage
    ./netmiked-1.0.2-x86_64.AppImage --appimage-extract     # unpacks into squashfs-root/
    rm -rf ~/.local/lib/netmiked && mkdir -p ~/.local/lib ~/.local/bin
    mv squashfs-root ~/.local/lib/netmiked
    ln -sf ~/.local/lib/netmiked/AppRun ~/.local/bin/netmiked
    install -D -m 644 netmiked.service ~/.config/systemd/user/netmiked.service
    systemctl --user daemon-reload
    systemctl --user enable --now netmiked
    ~/.local/bin/netmiked --pair      # the pairing QR code

To update it, do the same with the new AppImage, then `systemctl --user restart netmiked`.

**libnetmike** links OpenSSL 3, Opus and Avahi from the system (Debian, Ubuntu: `libssl3 libopus0
libavahi-client3`). `include/netmike.h` is its header. Unpacked anywhere, pkg-config finds it with
`PKG_CONFIG_PATH=<folder>/lib/pkgconfig pkg-config --cflags --libs netmike`.

[All releases](https://github.com/appleturnover8/karaoke.netmike/blob/master/releases/README.md)
