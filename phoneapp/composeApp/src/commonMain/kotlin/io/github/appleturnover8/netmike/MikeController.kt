// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

data class MikeUi(
    val running: Boolean = false,
    val state: String = "Stopped",
    val hub: String = "",
    val slot: Int = 0,
    val assignedColour: String = "",
    val error: String = "",
    val port: Int = 0,
    val mic: String = "",
    val freq: Float = 0f,
    val stableDb: Float = -200f,
    val peakDb: Float = -200f,
    /** What Performous asked for: "pitch" (singing) or "audio" (chatting) */
    val mode: String = "pitch",
    /** Sending nothing. Kept across sessions: the user's choice, not Performous'. */
    val muted: Boolean = false,
    /** Voice mode: someone is talking (the level is well above the background, or was a moment ago) */
    val chatting: Boolean = false,
    /** Latest pitch per poll (0 = no tone), oldest first. */
    val pitchHistory: List<Float> = emptyList(),
    val log: List<String> = emptyList(),
    val problem: String? = null,
)

/**
 * Runs one Net Mike session: microphone -> native analysis -> Performous. Use from the UI thread.
 * The session listens for Performous with the microphone off, turns it on when Performous connects, and ends as a
 * whole (back to Scan to Connect) when Performous goes away.
 */
class MikeController(private val platform: Platform, private val scope: CoroutineScope) {
    private val _ui = MutableStateFlow(MikeUi(log = listOf("Net Mike version ${NetMikeNative.version()}")))
    val ui: StateFlow<MikeUi> = _ui.asStateFlow()

    private val _settings = MutableStateFlow(platform.loadSettings().let {
        // A name the user never edited follows the default; the device name was the default before the user's name
        // could be, so an untouched one moves on to it
        if (!it.nameChosen && (it.name.isBlank() || it.name == platform.deviceName)) it.copy(name = platform.defaultName) else it
    })
    val settings: StateFlow<MikeSettings> = _settings.asStateFlow()

    private var handle = 0L
    private var mic: MicSource? = null
    /** The rate the native session analyses, from a trial opening of the microphone at [start] */
    private var micRate = 0
    private var poller: Job? = null
    /** Recent levels, one per poll: the quietest is the background noise that talking must rise above */
    private val levels = ArrayDeque<Float>()
    private var chattingPolls = 0

    fun toggleMute() {
        val muted = !_ui.value.muted
        _ui.update { it.copy(muted = muted) }
        if (handle != 0L) NetMikeNative.setMuted(handle, muted)
    }

    /** Changes the settings and saves them at once, so they survive the app being closed or killed. */
    fun updateSettings(transform: (MikeSettings) -> MikeSettings) {
        if (handle != 0L) return
        _settings.update(transform)
        platform.saveSettings(_settings.value)
    }

    /**
     * Pairs from a scanned QR code, or from a code typed by hand ([typed]). Returns null if it paired, else why not:
     * the scanner shows that and keeps looking, the code dialog shows it under the field.
     */
    fun pair(text: String, typed: Boolean): String? {
        if (handle != 0L) return "Stop before pairing again."
        val (code, hub, error) = NetMikeNative.parsePairing(text)
        if (code.isEmpty()) return if (typed || text.startsWith("netmike:", ignoreCase = true)) error.replaceFirstChar { it.uppercase() }
            else "That is not a Performous pairing QR code."
        _settings.update { it.copy(code = code, hub = hub) }
        platform.saveSettings(_settings.value)
        _ui.update { it.copy(problem = null) }
        return null
    }

    /** Pairs as [pair] does, then starts listening for that Performous. Returns null if it paired, else why not. */
    fun connect(text: String, typed: Boolean): String? {
        pair(text, typed)?.let { return it }
        start()
        return null
    }

    fun start() {
        if (handle != 0L) return
        val s = _settings.value
        val (code, _, error) = NetMikeNative.parsePairing(s.code)
        if (code.isEmpty()) {
            return problem(if (s.code.isBlank()) "Scan the pairing QR code that Performous shows." else "Pairing code: $error.")
        }
        if (!platform.hasMicPermission()) {
            platform.requestMicPermission { granted ->
                if (granted) start() else problem("Net Mike needs the microphone to hear you sing.")
            }
            return
        }
        // Opened only to learn its rate (and that it opens at all), and closed again unstarted: it stays off until
        // Performous connects
        val rate = try {
            platform.openMic().let { trial -> trial.sampleRate.also { trial.stop() } }
        } catch (e: Exception) {
            return problem("Cannot open the microphone: ${e.message}")
        }
        val h = try {
            createSession(code, s, rate)
        } catch (e: Exception) {
            return problem("Cannot start: ${e.message}")
        }
        handle = h
        micRate = rate
        val port = NetMikeNative.statusNumbers(h)[0].toInt()
        platform.saveSettings(s)
        _ui.value = MikeUi(running = true, state = "Listening", port = port, muted = _ui.value.muted)
        // For testhub --peer, when mDNS does not get through
        platform.localAddresses().takeIf { it.isNotEmpty() }?.let { addLog("This device: ${it.joinToString(", ") { a -> "$a:$port" }}") }
        if (!platform.nativeAdvertising) platform.advertise(s.name, port, ::addLog)
        platform.keepAwake(true)
        poller = scope.launch {
            while (isActive) {
                poll()
                followConnection()
                delay(50)
            }
        }
    }

    /** The microphone is on exactly while Performous is connected; once it has gone, the session ends. */
    private fun followConnection() {
        val h = handle
        if (h == 0L) return
        val ui = _ui.value
        if (ui.state == "Streaming") {
            if (mic == null) micOn(h)
        } else if (mic != null) {
            stop()
            addLog(if (ui.error.isEmpty()) "Performous disconnected" else "Performous disconnected: ${ui.error}")
        }
    }

    private fun micOn(h: Long) {
        val source = try {
            platform.openMic()
        } catch (e: Exception) {
            stop()
            return problem("Cannot open the microphone: ${e.message}")
        }
        if (source.sampleRate != micRate) {
            source.stop()
            stop()
            return problem("The microphone changed to ${source.sampleRate} Hz since connecting: connect again.")
        }
        try {
            source.start { samples, count, nanos -> NetMikeNative.feed(h, samples, count, nanos) }
        } catch (e: Exception) {
            stop()
            return problem("Cannot start the microphone: ${e.message}")
        }
        mic = source
        _ui.update { it.copy(mic = source.description) }
        addLog("Microphone on: ${source.description}")
    }

    private fun createSession(code: String, s: MikeSettings, sampleRate: Int): Long = try {
        NetMikeNative.create(code, s.name, colourToSend(s.colour), DEFAULT_PORT, sampleRate.toDouble(), platform.nativeAdvertising, _ui.value.muted)
    } catch (e: IllegalStateException) {
        // The usual port is taken (another Net Mike on this device?): any free port works, mDNS tells Performous
        NetMikeNative.create(code, s.name, colourToSend(s.colour), 0, sampleRate.toDouble(), platform.nativeAdvertising, _ui.value.muted)
    }

    fun stop() {
        if (handle == 0L) return
        poller?.cancel()
        poller = null
        mic?.stop()  // Waits for the capture thread: no feed() after this
        mic = null
        micRate = 0
        levels.clear()
        chattingPolls = 0
        platform.stopAdvertising()
        poll()
        NetMikeNative.destroy(handle)
        handle = 0L
        platform.keepAwake(false)
        _ui.update {
            it.copy(running = false, state = "Stopped", hub = "", slot = 0, assignedColour = "", mic = "", freq = 0f,
                peakDb = -200f, mode = "pitch")
        }
    }

    private fun poll() {
        val h = handle
        if (h == 0L) return
        val text = NetMikeNative.statusText(h)
        val num = NetMikeNative.statusNumbers(h)
        val lines = NetMikeNative.drainLog(h)
        val chatting = isTalking(num[4].toFloat())
        _ui.update {
            it.copy(
                state = text[0], hub = text[1], assignedColour = text[2], error = text[3],
                port = num[0].toInt(), slot = num[1].toInt(), freq = num[2].toFloat(), stableDb = num[3].toFloat(),
                peakDb = num[4].toFloat(),
                mode = text[4], muted = text[5] == "true", chatting = chatting,
                pitchHistory = (it.pitchHistory + num[2].toFloat()).takeLast(HISTORY),
                log = if (lines.isEmpty()) it.log else (it.log + lines).takeLast(LOG_LINES),
                problem = null,
            )
        }
    }

    /**
     * Voice activity from the level alone (voice mode does no pitch analysis): talking is at least [TALK_DB] above
     * the quietest level of the last [BACKGROUND_POLLS] (which pauses between words keep at the background), and
     * counts for [HOLD_POLLS] after, so the display does not flicker between words.
     */
    private fun isTalking(peakDb: Float): Boolean {
        if (peakDb <= -100f) return false.also { chattingPolls = 0 }  // No input (the microphone is off)
        levels.addLast(peakDb)
        if (levels.size > BACKGROUND_POLLS) levels.removeFirst()
        val background = levels.min()
        if (peakDb > -60f && peakDb > background + TALK_DB) chattingPolls = HOLD_POLLS
        else if (chattingPolls > 0) chattingPolls--
        return chattingPolls > 0
    }

    private fun addLog(line: String) = _ui.update { it.copy(log = (it.log + line).takeLast(LOG_LINES)) }

    private fun problem(message: String) = _ui.update { it.copy(problem = message) }

    companion object {
        const val DEFAULT_PORT = 47300  // netmike::kDefaultPort
        const val HISTORY = 200         // 10 s at one poll per 50 ms
        const val LOG_LINES = 60
        const val BACKGROUND_POLLS = 200  // 10 s
        const val TALK_DB = 12f
        const val HOLD_POLLS = 8          // 0.4 s
    }
}
