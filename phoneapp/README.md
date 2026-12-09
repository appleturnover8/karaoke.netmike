===== Net Mike phone app =====

Turns a phone or tablet into a Performous microphone. The app analyses the microphone itself, with the same pitch
analysis Performous uses (`../analyzer`, copied from Performous), and sends only the pitch to the karaoke game over the
LAN. A game that asks for another analysis gets it: UltraStar Deluxe's (`../usdx`) or Vocaluxe's (`../vocaluxe`).

Kotlin Multiplatform with Compose: Android, and a desktop JVM build for trying it without a phone.

  * `composeApp/src/commonMain`: the UI (`App.kt`) and `MikeController`, which runs microphone → native analysis →
    network and polls the native status for the UI.
  * `composeApp/src/androidMain`: `AudioRecord` capture (UNPROCESSED source where the device has it, else
    VOICE_RECOGNITION), `NsdManager` mDNS advertising, a low-latency Wi-Fi lock, `MainActivity`, and the pairing QR
    scanner (CameraX preview, ZXing's decoder; `QrScanner.android.kt`).
  * `composeApp/src/desktopMain`: `javax.sound` capture, or a synthesised test voice.
  * `native/`: `libnetmike`, the JNI library: `../common/phone_session.cc` (listen, authenticate Performous, stream
    pitch), the games' pitch analyses and libdatachannel. Built by CMake; see `../cmake/NetMikeDeps.cmake` for how its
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

  1. Start `testhub` (later, Performous); it accepts 4 Net Mikes.
  2. In the app, choose a Player Name and a Player Colour (both remembered as soon as they are changed).
  3. Tap Scan to Connect and point the camera at the QR code testhub opened (Microphones > Pairing QR code opens it
     again). The app asks for the camera permission the first time; it uses the camera for nothing else. If
     scanning fails, "QR code failed? Type code" in the scanner asks for the code printed under the QR code.
     A good scan pairs and starts at once; the button becomes Disconnect, which stops, back to Scan to Connect.
  4. The app listens on port 47300 and advertises `_netmike._tcp` over mDNS; testhub finds it, connects, and shows
     the pitch. If mDNS does not get through, use `testhub --peer <address>:47300` with an address the app shows.
     The microphone is on only while Performous is connected. When Performous goes away (it closes, or nothing is
     heard from it for 3 s: a crash, or Wi-Fi out of reach) the app goes back to Scan to Connect by itself.
  5. While Performous is connected, Mute is at the top, and says under it what is leaving the device: Sending Pitch
     Data (green), Sending Voice (red: Performous can hear you) or Off (amber: muted). Performous chooses Pitch Data
     or Voice; Mute is yours alone. Without a connection it is hidden ("Waiting for Performous" once scanned); a mute
     carries over to the next connection.
  6. Player Colour shows the colour Performous gave you. The app sends your colour as its RGB value; if it looked too
     like another player's, Performous moves it just far enough away (lighter, darker or more or less saturated,
     keeping its hue where it can). The field then shows the new colour, by name if it has one, else as Custom
     ("Red was too like another player's"); the saved preference stays as chosen.
  7. The meter shows the note sung, or "silent". In voice mode there is no pitch analysis (it would only waste
     battery), so it shows "chatting" or "silent", from the level alone.
  8. The log, for when something goes wrong, is in the ⋮ menu at the top right.

The player name starts as the device name: Android does not let an app read its user's name without a system
permission (or READ_CONTACTS, for the owner's contact card).

The phone must be on the same network as Performous. Keep the app on screen: Android silences the microphone of
apps in the background.

==== Limitations ====

  - No foreground service, so the app stops hearing you when it is not on screen.
  - The desktop build advertises over mDNS only on Linux (Avahi). Elsewhere use `testhub --peer`.
  - The desktop build cannot scan: type the code, or pass `--code` the code or the QR code's `netmike://pair?...` text.
  - arm64-v8a only; add ABIs to `abiFilters` in `androidApp/build.gradle.kts` for others (x86_64 for the emulator).
  - iOS is not set up yet. The shared Kotlin and C++ code would carry over; it needs an `AVAudioEngine` microphone,
    `NWListener`/Bonjour advertising and a cinterop binding in place of JNI.
