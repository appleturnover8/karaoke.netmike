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
import kotlin.time.Duration.Companion.minutes
import kotlin.time.Duration.Companion.seconds
import kotlin.time.TimeMark
import kotlin.time.TimeSource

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
    /** The highest [peakDb] of the last [MikeController.RECENT_POLLS] */
    val recentPeakDb: Float = -200f,
    /** Pitch mode: a note is heard, but ignored as quieter than [MikeSettings.minLevelDb] */
    val tooQuiet: Boolean = false,
    /** What the hub asked for: "pitch" (singing), "audio" (chatting) or "idle" (nothing, for now) */
    val mode: String = "pitch",
    /** Sending nothing. Kept across sessions: the user's choice, not the hub's. */
    val muted: Boolean = false,
    /** Voice mode: someone is talking (the level is well above the background, or was a moment ago) */
    val chatting: Boolean = false,
    /** Latest pitch per poll (0 = no tone), oldest first. */
    val pitchHistory: List<Float> = emptyList(),
    val log: List<String> = emptyList(),
    val problem: String? = null,
    /** The connection was lost, and the session waits for the same hub to connect again */
    val reconnecting: Boolean = false,
) {
    /** Neither singing (pitch mode) nor talking (voice mode, which has no pitch analysis). Idle is always silent: nothing is sent */
    val silent get() = when (mode) {
        "audio" -> !chatting
        "idle" -> true
        else -> freq <= 0f
    }
}

/**
 * Runs one Net Mike session: microphone -> native analysis -> the hub, which is a karaoke game or a Microphone Receiver
 * (the Net Mike Daemon). Use from the UI thread.
 * The session listens for the hub with the microphone off, and turns it on when the hub connects. When the connection is
 * lost it listens again, for [RECONNECT_LIMIT]: the hub looks for phones all the time, so it connects again by itself if
 * it can. Then, or when the user disconnects, the session ends.
 */
class MikeController(private val platform: Platform, private val scope: CoroutineScope) {
    private val _ui = MutableStateFlow(MikeUi(log = listOf("Net Mike version ${NetMikeNative.version()}")))
    val ui: StateFlow<MikeUi> = _ui.asStateFlow()

    private val _settings = MutableStateFlow(platform.loadSettings().let {
        // A colour the user never picked follows the device's theme
        if (it.colourChosen) it else it.copy(colour = defaultColour(platform.themeColours))
    }.let {
        // A name the user never edited follows the default; the device name was the default before the user's name
        // could be, so an untouched one moves on to it
        if (!it.nameChosen && (it.name.isBlank() || it.name == platform.deviceName)) it.copy(name = platform.defaultName) else it
    })
    val settings: StateFlow<MikeSettings> = _settings.asStateFlow()

    private var handle = 0L
    private var mic: MicSource? = null
    private var micSuppressesNoise = false
    /** The hub was connected at the last poll, with the microphone on or (see [MikeSettings.micOffWhenIdle]) off */
    private var connected = false
    private var lostAt: TimeMark? = null
    private var lastSound: TimeMark? = null
    private var lastTouch: TimeMark? = null
    private var dimmed = false
    /** The rate the native session analyses, from a trial opening of the microphone at [start] */
    private var micRate = 0
    private var poller: Job? = null
    /** Recent levels, one per poll: the quietest is the background noise that talking must rise above */
    private val levels = ArrayDeque<Float>()
    private var chattingPolls = 0

    val canSuppressNoise get() = platform.canSuppressNoise
    val canDimScreen get() = platform.canDimScreen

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

    fun setHighBitrate(on: Boolean) {
        saveOption { it.copy(highBitrate = on) }
        if (handle != 0L) NetMikeNative.setHighBitrate(handle, on)
    }

    /** While connected, [followConnection] changes the microphone */
    fun setNoiseSuppression(on: Boolean) = saveOption { it.copy(noiseSuppression = on) }

    fun setDimWhenSinging(on: Boolean) = saveOption { it.copy(dimWhenSinging = on) }

    /** While connected, [followConnection] turns the microphone off or on */
    fun setMicOffWhenIdle(on: Boolean) = saveOption { it.copy(micOffWhenIdle = on) }

    /** Works at once, also while connected. [MIN_LEVEL_OFF]: ignores nothing */
    fun setMinLevel(db: Int) {
        saveOption { it.copy(minLevelDb = db.coerceIn(MIN_LEVEL_OFF, MIN_LEVEL_MAX)) }
        if (handle != 0L) sendMinLevel(handle)
    }

    private fun sendMinLevel(h: Long) {
        val db = _settings.value.minLevelDb
        NetMikeNative.setMinLevel(h, if (db <= MIN_LEVEL_OFF) -200f else db.toFloat())
    }

    /** Never dims the screen, whoever sings: for setting the level, which takes singing while looking at the meter */
    var keepLit = false

    /** The user touched the screen: light it for [TOUCH_LIGHTS], also while singing. */
    fun userActive() {
        lastTouch = TimeSource.Monotonic.markNow()
        dim(false)
    }

    private fun dim(on: Boolean) {
        if (dimmed == on) return
        dimmed = on
        platform.dimScreen(on)
    }

    /** If the user wants it: the screen is dim from the first sound until it has been [MikeUi.silent] for [DIM_UNTIL_SILENT]. */
    private fun followSinging() {
        if (mic == null) lastSound = null
        else if (!_ui.value.silent) lastSound = TimeSource.Monotonic.markNow()
        val singing = lastSound?.let { it.elapsedNow() < DIM_UNTIL_SILENT } == true
        val touched = lastTouch?.let { it.elapsedNow() < TOUCH_LIGHTS } == true
        dim(_settings.value.dimWhenSinging && singing && !touched && !keepLit)
    }

    /** Unlike [updateSettings], also while connected */
    private fun saveOption(transform: (MikeSettings) -> MikeSettings) {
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
            else "That is not a Net Mike pairing QR code."
        _settings.update { it.copy(code = code, hub = hub) }
        platform.saveSettings(_settings.value)
        _ui.update { it.copy(problem = null) }
        return null
    }

    /** Pairs as [pair] does, then starts listening for that hub. Returns null if it paired, else why not. */
    fun connect(text: String, typed: Boolean): String? {
        pair(text, typed)?.let { return it }
        start()
        return null
    }

    /** Starts listening for the hub last paired with. */
    fun start() {
        if (handle != 0L) return
        val s = _settings.value
        val (code, _, error) = NetMikeNative.parsePairing(s.code)
        if (code.isEmpty()) {
            return problem(if (s.code.isBlank()) "Scan the pairing QR code on the computer's screen." else "Pairing code: $error.")
        }
        if (!platform.hasMicPermission()) {
            platform.requestMicPermission { granted ->
                if (granted) start() else problem("Net Mike needs the microphone to hear you.")
            }
            return
        }
        // Opened only to learn its rate (and that it opens at all), and closed again unstarted: it stays off until
        // the hub connects
        val rate = try {
            platform.openMic(suppressNoise = false).let { trial -> trial.sampleRate.also { trial.stop() } }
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
        NetMikeNative.setHighBitrate(h, s.highBitrate)
        sendMinLevel(h)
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
                followSinging()
                delay(50)
            }
        }
    }

    /**
     * The microphone is on exactly while the hub is connected (but off while the hub wants nothing, if the user
     * chose [MikeSettings.micOffWhenIdle]), and suppresses noise only in voice mode (it would spoil the
     * pitch). Once the hub has gone, waits for it for a while, then ends the session.
     */
    private fun followConnection() {
        val h = handle
        if (h == 0L) return
        val ui = _ui.value
        if (ui.state == "Streaming") {
            connected = true
            val idle = ui.mode == "idle" && _settings.value.micOffWhenIdle
            val suppressNoise = canSuppressNoise && _settings.value.noiseSuppression && ui.mode == "audio"
            if (mic != null && idle) addLog("Microphone off: idle")
            if (mic != null && (idle || micSuppressesNoise != suppressNoise)) micOff()
            if (mic == null && !idle) micOn(h, suppressNoise)
            lostAt = null
            if (ui.reconnecting) _ui.update { it.copy(reconnecting = false) }
        } else if (connected) {
            connected = false
            micOff()
            lostAt = TimeSource.Monotonic.markNow()
            _ui.update { it.copy(reconnecting = true, pitchHistory = emptyList()) }
            addLog("Connection lost${if (ui.error.isEmpty()) "" else ": ${ui.error}"}. Waiting to connect again")
        } else if (lostAt?.let { it.elapsedNow() > RECONNECT_LIMIT } == true) {
            stop()
            addLog("Stopped waiting to connect again")
            problem("The connection was lost.")
        }
    }

    private fun micOff() {
        mic?.stop()  // Waits for the capture thread: no feed() after this
        mic = null
        levels.clear()
        chattingPolls = 0
        _ui.update { it.copy(mic = "", peakDb = -200f, recentPeakDb = -200f, tooQuiet = false, chatting = false) }
    }

    private fun micOn(h: Long, suppressNoise: Boolean) {
        val source = try {
            platform.openMic(suppressNoise)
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
        micSuppressesNoise = suppressNoise
        _ui.update { it.copy(mic = source.description) }
        addLog("Microphone on: ${source.description}")
    }

    private fun createSession(code: String, s: MikeSettings, sampleRate: Int): Long = try {
        NetMikeNative.create(code, s.name, colourToSend(s.colour), DEFAULT_PORT, sampleRate.toDouble(), platform.nativeAdvertising, _ui.value.muted)
    } catch (e: IllegalStateException) {
        // The usual port is taken (another Net Mike on this device?): any free port works, mDNS tells the hub
        NetMikeNative.create(code, s.name, colourToSend(s.colour), 0, sampleRate.toDouble(), platform.nativeAdvertising, _ui.value.muted)
    }

    fun stop() {
        if (handle == 0L) return
        poller?.cancel()
        poller = null
        micOff()
        micRate = 0
        connected = false
        lostAt = null
        lastSound = null
        dim(false)
        platform.stopAdvertising()
        poll()
        NetMikeNative.destroy(handle)
        handle = 0L
        platform.keepAwake(false)
        _ui.update {
            it.copy(running = false, state = "Stopped", hub = "", slot = 0, assignedColour = "", mic = "", freq = 0f,
                peakDb = -200f, mode = "pitch", reconnecting = false)
        }
    }

    private fun poll() {
        val h = handle
        if (h == 0L) return
        val text = NetMikeNative.statusText(h)
        val num = NetMikeNative.statusNumbers(h)
        val lines = NetMikeNative.drainLog(h)
        // With the microphone off, the session still has the last it heard
        val freq = if (mic == null) 0f else num[2].toFloat()
        val peakDb = if (mic == null) -200f else num[4].toFloat()
        val chatting = isTalking(peakDb)
        _ui.update {
            it.copy(
                state = text[0], hub = text[1], assignedColour = text[2], error = text[3],
                port = num[0].toInt(), slot = num[1].toInt(), freq = freq, stableDb = num[3].toFloat(),
                peakDb = peakDb, recentPeakDb = levels.takeLast(RECENT_POLLS).maxOrNull() ?: -200f,
                tooQuiet = mic != null && num[7] != 0.0,
                mode = text[4], muted = text[5] == "true", chatting = chatting,
                pitchHistory = (it.pitchHistory + freq).takeLast(HISTORY),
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
        const val RECENT_POLLS = 60       // 3 s
        const val TALK_DB = 12f
        const val HOLD_POLLS = 8          // 0.4 s
        /** A game that was closed has another code when it starts again, so waiting for ever is no use */
        val RECONNECT_LIMIT = 1.minutes
        val DIM_UNTIL_SILENT = 5.seconds
        val TOUCH_LIGHTS = 2.seconds
    }
}
