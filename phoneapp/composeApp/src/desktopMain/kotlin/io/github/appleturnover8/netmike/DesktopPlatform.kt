// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import java.net.InetAddress
import java.util.prefs.Preferences
import javax.sound.sampled.AudioFormat
import javax.sound.sampled.AudioSystem
import javax.sound.sampled.TargetDataLine
import kotlin.math.PI
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

/**
 * The desktop build, for trying Net Mike without a phone. NETMIKE_MIC=tone (or -Dnetmike.mic=tone) replaces the
 * microphone with a synthesised voice singing a scale. The native library advertises over mDNS where it has Avahi
 * (Linux); elsewhere connect with testhub --peer.
 */
class DesktopPlatform : Platform {
    private val prefs = Preferences.userRoot().node("io/github/appleturnover8/netmike")

    override val nativeAdvertising = true

    override val deviceName: String =
        runCatching { InetAddress.getLocalHost().hostName }.getOrNull()?.takeIf { it.isNotBlank() } ?: "Net Mike"

    /** The login name */
    override val defaultName: String = System.getProperty("user.name")?.takeIf { it.isNotBlank() } ?: deviceName

    override val themeColours: List<Long> = emptyList()

    override fun hasMicPermission() = true
    override fun requestMicPermission(onResult: (Boolean) -> Unit) = onResult(true)

    override val canSuppressNoise = false

    override fun openMic(suppressNoise: Boolean): MicSource {
        val choice = System.getProperty("netmike.mic") ?: System.getenv("NETMIKE_MIC")
        if (choice == "tone") return ToneMic(48000, 57)
        val format = AudioFormat(48000f, 16, 1, true, false)
        val line = AudioSystem.getTargetDataLine(format)
        line.open(format, 48000 / 10 * 2)  // 100 ms
        return LineMic(line)
    }

    override fun advertise(name: String, port: Int, log: (String) -> Unit) {}
    override fun stopAdvertising() {}
    override fun keepAwake(on: Boolean) {}
    override val canDimScreen = false
    override fun dimScreen(on: Boolean) {}
    override fun localAddresses(): List<String> = jvmLocalAddresses()

    override fun loadSettings() = MikeSettings(
        name = prefs.get("name", ""),
        colour = prefs.get("colour", DEFAULT_COLOUR),
        code = prefs.get("code", ""),
        hub = prefs.get("hub", ""),
        nameChosen = prefs.getBoolean("nameChosen", false),
        colourChosen = prefs.getBoolean("colourChosen", prefs.get("colour", null) != null),  // Saved by an older version: kept
        highBitrate = prefs.getBoolean("highBitrate", false),
        noiseSuppression = prefs.getBoolean("noiseSuppression", false),
        dimWhenSinging = prefs.getBoolean("dimWhenSinging", true),
        micOffWhenIdle = prefs.getBoolean("micOffWhenIdle", false),
        minLevelDb = prefs.getInt("minLevelDb", MIN_LEVEL_OFF),
    )

    override fun saveSettings(settings: MikeSettings) {
        prefs.put("name", settings.name)
        prefs.put("colour", settings.colour)
        prefs.put("code", settings.code)
        prefs.put("hub", settings.hub)
        prefs.putBoolean("nameChosen", settings.nameChosen)
        prefs.putBoolean("colourChosen", settings.colourChosen)
        prefs.putBoolean("highBitrate", settings.highBitrate)
        prefs.putBoolean("noiseSuppression", settings.noiseSuppression)
        prefs.putBoolean("dimWhenSinging", settings.dimWhenSinging)
        prefs.putBoolean("micOffWhenIdle", settings.micOffWhenIdle)
        prefs.putInt("minLevelDb", settings.minLevelDb)
        prefs.flush()
    }
}

/** A capture thread that reads 10 ms at a time. */
private abstract class ThreadMic(final override val sampleRate: Int) : MicSource {
    @Volatile protected var running = false
    private var thread: Thread? = null
    protected val hop = sampleRate / 100

    override fun start(onAudio: (FloatArray, Int, Long) -> Unit) {
        running = true
        thread = Thread({ capture(onAudio) }, "NetMike mic").apply { priority = Thread.MAX_PRIORITY; start() }
    }

    protected abstract fun capture(onAudio: (FloatArray, Int, Long) -> Unit)

    protected open fun interrupt() {}

    override fun stop() {
        running = false
        interrupt()
        thread?.join()
        thread = null
    }
}

private class LineMic(private val line: TargetDataLine) : ThreadMic(line.format.sampleRate.toInt()) {
    override val description = "${line.format.sampleRate.toInt()} Hz system default input"

    override fun capture(onAudio: (FloatArray, Int, Long) -> Unit) {
        line.start()
        val bytes = ByteArray(hop * 2)
        val samples = FloatArray(hop)
        while (running) {
            val n = line.read(bytes, 0, bytes.size)
            if (n <= 0) continue
            val now = System.nanoTime()
            val count = n / 2
            for (i in 0 until count) {
                val v = (bytes[2 * i].toInt() and 0xFF) or (bytes[2 * i + 1].toInt() shl 8)
                samples[i] = v / 32768f
            }
            onAudio(samples, count, now)
        }
    }

    override fun interrupt() {
        line.stop()
        line.close()
    }
}

/** A voice-like tone singing a looping phrase with vibrato, produced in real time. */
private class ToneMic(rate: Int, private val baseNote: Int) : ThreadMic(rate) {
    override val description = "test tone (NETMIKE_MIC=tone)"

    override fun capture(onAudio: (FloatArray, Int, Long) -> Unit) {
        val phrase = intArrayOf(0, 2, 4, 5, 7, 5, 4, 2)
        val noteSec = 0.35
        val phraseSec = noteSec * phrase.size + 0.7
        val buf = FloatArray(hop)
        var t = 0.0
        var phase = 0.0
        var next = System.nanoTime()
        while (running) {
            next += 10_000_000L
            val wait = next - System.nanoTime()
            if (wait > 0) Thread.sleep(wait / 1_000_000, (wait % 1_000_000).toInt())
            for (i in 0 until hop) {
                val inPhrase = t % phraseSec
                val idx = (inPhrase / noteSec).toInt()
                var amp = 0.0
                var midi = baseNote.toDouble()
                if (idx < phrase.size) {
                    val inNote = inPhrase - idx * noteSec
                    amp = min(1.0, min(inNote / 0.02, (noteSec - inNote) / 0.03))
                    midi = baseNote + phrase[idx] + if (inNote > 0.15) 0.25 * sin(2 * PI * 5.5 * t) else 0.0
                }
                val freq = 440.0 * 2.0.pow((midi - 69) / 12)
                phase = (phase + freq / sampleRate) % 1.0
                var s = 0.0
                for (k in 1..10) s += sin(2 * PI * k * phase) / k
                buf[i] = (0.2 * amp * s).toFloat()
                t += 1.0 / sampleRate
            }
            onAudio(buf, hop, System.nanoTime())
        }
    }
}
