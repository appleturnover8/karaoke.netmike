===== Net Mike phone app =====

Turns a phone or tablet into a microphone for a computer: for a karaoke game such as Performous, or, through the Net Mike
Daemon (`../daemon`, a Microphone Receiver), for any program. For a game, the app analyses the microphone itself, with the same pitch
analysis Performous uses (`../analyzer/performous`, copied from Performous), and sends only the pitch over the LAN. A game that asks for another analysis gets it: UltraStar Deluxe's (`../analyzer/usdx`) or Vocaluxe's (`../analyzer/vocaluxe`).

Kotlin Multiplatform with Compose: Android, and a desktop JVM build for trying it without a phone.

  * `composeApp/src/commonMain`: the UI (`App.kt`) and `MikeController`, which runs microphone → native analysis →
    network and polls the native status for the UI.
  * `composeApp/src/androidMain`: `AudioRecord` capture (UNPROCESSED source where the device has it, else
    VOICE_RECOGNITION), `NsdManager` mDNS advertising, a low-latency Wi-Fi lock, `MainActivity`, and the pairing QR
    scanner (CameraX preview, ZXing's decoder; `QrScanner.android.kt`).
  * `composeApp/src/desktopMain`: `javax.sound` capture, or a synthesised test voice.
  * `native/`: `libnetmike`, the JNI library: `../common/phone_session.cc` (listen, authenticate the hub, stream
    pitch or voice), the games' pitch analyses and libdatachannel. Built by CMake; see `../cmake/NetMikeDeps.cmake` for how its
    dependencies are found or downloaded (pinned, SHA-256 verified). Android uses Mbed TLS, the desktop OpenSSL.
  * `androidApp/`: the Android application shell, which also builds `native/` for arm64-v8a.

==== Build ====

Needs JDK 17+, CMake 3.28+ and Ninja on PATH (the Android SDK's CMake 3.22 is too old), and for Android the SDK with
platform 37 and NDK 29.0.14206865. Put `sdk.dir=...` in `local.properties`, or set `ANDROID_HOME`.

    ./gradlew :androidApp:assembleRelease         # ends "Android APK at <path>"
    adb install -r androidApp/build/outputs/apk/release/androidApp-release.apk

Release builds only: optimised native code (the pitch analysis runs in real time) and minified Kotlin. The debug
variant is switched off, so there is no assembleDebug. With no release key, the release APK is signed with the
debug key, which `adb install` accepts. See `../docs/RELEASING.md` for the release key and for publishing.

    ./gradlew :composeApp:run                     # desktop; builds native/ with the system CMake first
    NETMIKE_MIC=tone ./gradlew :composeApp:run --args="--code <pairing code> --name Tone --start"

    ./gradlew clean                               # deletes all build outputs and downloads, testhub's CMake builds too

The Gradle wrapper and distribution are pinned by SHA-256 (`gradle/wrapper/gradle-wrapper.properties`).

==== Use ====

Below, "the hub" is what the app connects to: `testhub`, a karaoke game such as Performous, or `netmiked`.

  1. Start `testhub`; it accepts 4 Net Mikes.
  2. In the app, choose a Player Name and a Player Colour (both remembered as soon as they are changed).
     Until you pick a colour, it is the bright one nearest to the device's theme (Android 12 and later) or wallpaper
     (Android 8.1 to 11), or Blue if that gives none.
  3. Tap Scan to Connect and point the camera at the QR code testhub opened (Microphones > Pairing QR code opens it
     again). The app asks for the camera permission the first time; it uses the camera for nothing else. If
     scanning fails, "QR code failed? Type code" in the scanner asks for the code printed under the QR code.
     A good scan pairs and starts at once; the button becomes Disconnect, which stops, back to Scan to Connect. Under it,
     Reconnect then connects to the same computer without scanning, for as long as its pairing code stays the same
     (`netmiked` keeps its code; Performous makes a new one each time it starts).
  4. The app listens on port 47300 and advertises `_netmike._tcp` over mDNS; testhub finds it, connects, and shows
     the pitch. If mDNS does not get through, use `testhub --peer <address>:47300` with an address the app shows.
     The microphone is on only while the hub is connected. When the connection is lost (the hub closes, or nothing is
     heard from it for 3 s: a crash, or Wi-Fi out of reach) the app turns the microphone off and waits for the hub to
     connect again, which it does by itself. After 1 minute the app goes back to Scan to Connect.
  5. While the hub is connected, Mute is at the top, and says under it what is leaving the device: Sending Pitch
     Data (green), Sending Voice (red: your voice can be heard), Idle (grey: nothing, until the hub asks) or Off
     (amber: muted). The hub chooses between the first three; Mute is yours alone. Without a connection it is hidden ("Waiting for" the computer, once scanned); a mute
     carries over to the next connection.
  6. Player Colour shows the colour the hub gave you. The app sends your colour as its RGB value; if it looked too
     like another player's, the hub moves it just far enough away (lighter, darker or more or less saturated,
     keeping its hue where it can). The field then shows the new colour, by name if it has one, else as Custom
     ("Red was too like another player's"); the saved preference stays as chosen.
  7. The meter shows the note sung, or "silent". In voice mode there is no pitch analysis (it would only waste
     battery), so it shows "chatting" or "quiet", from the level alone, and the pitch graph is hidden. The
     microphone is sent all the same while it is "quiet": only Mute stops that. While Idle it shows "waiting for a
     song": the microphone stays on, for the meter and so that the next song starts at once, but nothing is analysed
     or sent. An option turns it off (see 8).
  8. Options, in the ⋮ menu at the top right, has a slider and four switches. They work at once and are remembered.
     The first two switches, off at first, are for voice mode; pitch mode never uses them: they would change what the
     pitch analysis hears.
       - Ignore Quiet Notes, off at first, for pitch mode: notes are sent as silence while the level is below a marker on
         the meter, so that the phone does not pick up someone singing nearby. A note that has begun may fade 6 dB below
         it. The main screen's meter has the marker too, and says "too quiet"; tapping that meter opens Options.
       - Higher Bitrate Sound: Opus at 96 instead of 32 kbit/s, as music rather than speech, without error correction.
       - Noise Suppression: the device's own, on the microphone source Android has for calls (VOICE_COMMUNICATION). How
         well it works, and how loud it is, depends on the device. Greyed out if it has none.
       - Turn Microphone Off When Idle, off at first: the microphone is off while the hub asks for nothing (Idle), and
         there is no meter. It comes back on by itself when the hub asks for pitch or voice, which takes a moment.
         Android asks for permission only the first time, not each time.
       - Dim Screen When Singing, on at first: while connected, turns the app's brightness right down on the first sound,
         and back up after 5 s of "silent" or "quiet" (see 7). A touch lights the screen for 2 s.
  9. The log, for when something goes wrong, is in the ⋮ menu too.

The player name starts as the device name: Android does not let an app read its user's name without a system
permission (or READ_CONTACTS, for the owner's contact card).

The phone must be on the same network as the computer. Keep the app on screen: Android silences the microphone of
apps in the background.

==== Limitations ====

  - No foreground service, so the app stops hearing you when it is not on screen.
  - The desktop build advertises over mDNS only on Linux (Avahi). Elsewhere use `testhub --peer`.
  - The desktop build cannot scan: type the code, or pass `--code` the code or the QR code's `netmike://pair?...` text.
  - arm64-v8a only; add ABIs to `abiFilters` in `androidApp/build.gradle.kts` for others (x86_64 for the emulator).
  - iOS is not set up yet. The shared Kotlin and C++ code would carry over; it needs an `AVAudioEngine` microphone,
    `NWListener`/Bonjour advertising and a cinterop binding in place of JNI.
