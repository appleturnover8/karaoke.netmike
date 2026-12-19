// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import android.Manifest
import android.annotation.SuppressLint
import android.app.WallpaperManager
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.AudioTimestamp
import android.media.MediaRecorder
import android.media.audiofx.NoiseSuppressor
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Process
import android.provider.Settings
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.result.contract.ActivityResultContracts
import kotlin.math.abs

/** Construct in Activity.onCreate: it registers the permission request with the activity. */
class AndroidPlatform(private val activity: ComponentActivity) : Platform {
    private var permissionCallback: ((Boolean) -> Unit)? = null
    private val permissionLauncher =
        activity.registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            permissionCallback?.invoke(granted)
            permissionCallback = null
        }
    private val prefs = activity.getSharedPreferences("netmike", Context.MODE_PRIVATE)
    private var registration: NsdManager.RegistrationListener? = null
    private var wifiLock: WifiManager.WifiLock? = null

    override val nativeAdvertising = false

    override val deviceName: String =
        Settings.Global.getString(activity.contentResolver, Settings.Global.DEVICE_NAME)?.takeIf { it.isNotBlank() }
            ?: Build.MODEL

    /**
     * The device name. Android keeps a name for each user, but UserManager.getUserName() needs a system permission
     * (it returned nothing usable on a Galaxy Tab S7+), and the owner's "Me" contact card would need READ_CONTACTS.
     */
    override val defaultName: String = deviceName

    /** Android 12 and later: the theme's accent colour. Android 8.1 to 11, which have none: the wallpaper's main colours. */
    override val themeColours: List<Long>
        get() = when {
            Build.VERSION.SDK_INT >= 31 -> listOf(activity.getColor(android.R.color.system_accent1_500))
            Build.VERSION.SDK_INT >= 27 -> try {
                activity.getSystemService(WallpaperManager::class.java)?.getWallpaperColors(WallpaperManager.FLAG_SYSTEM)
                    ?.let { listOfNotNull(it.primaryColor, it.secondaryColor, it.tertiaryColor).map { c -> c.toArgb() } }.orEmpty()
            } catch (_: RuntimeException) {
                emptyList()  // Whatever a device's own wallpaper service does: not worth failing to start for
            }
            else -> emptyList()
        }.map { it.toLong() and 0xFFFFFFFF }

    override fun hasMicPermission() =
        activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    override fun requestMicPermission(onResult: (Boolean) -> Unit) {
        permissionCallback = onResult
        permissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
    }

    override val canSuppressNoise: Boolean = NoiseSuppressor.isAvailable()

    override fun openMic(suppressNoise: Boolean): MicSource {
        if (suppressNoise) {
            // The source for calls: the one devices suppress noise on (on others the effect may do nothing)
            openMic(MediaRecorder.AudioSource.VOICE_COMMUNICATION, "noise suppression", suppressNoise = true)?.let { return it }
        }
        val audio = activity.getSystemService(AudioManager::class.java)
        // UNPROCESSED skips noise suppression and AGC, which smear pitch; VOICE_RECOGNITION is the next least processed
        val unprocessed = audio.getProperty(AudioManager.PROPERTY_SUPPORT_AUDIO_SOURCE_UNPROCESSED) == "true"
        val source = if (unprocessed) MediaRecorder.AudioSource.UNPROCESSED else MediaRecorder.AudioSource.VOICE_RECOGNITION
        return openMic(source, if (unprocessed) "unprocessed" else "voice recognition", suppressNoise = false)
            ?: throw IllegalStateException("no 48 or 44.1 kHz float input")
    }

    @SuppressLint("MissingPermission")  // Checked by MikeController before opening
    private fun openMic(source: Int, sourceName: String, suppressNoise: Boolean): MicSource? {
        for (rate in intArrayOf(48000, 44100)) {
            val minBytes = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_FLOAT)
            if (minBytes <= 0) continue
            val record = AudioRecord(source, rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_FLOAT,
                maxOf(minBytes, rate / 10 * 4))  // At least 100 ms of buffer
            if (record.state == AudioRecord.STATE_INITIALIZED) return AndroidMic(record, "$rate Hz, $sourceName", suppressNoise)
            record.release()
        }
        return null
    }

    override fun advertise(name: String, port: Int, log: (String) -> Unit) {
        stopAdvertising()
        val nsd = activity.getSystemService(NsdManager::class.java)
        val info = NsdServiceInfo().apply {
            serviceName = name.ifBlank { "Net Mike" }
            serviceType = SERVICE_TYPE
            setPort(port)
            setAttribute("netmike", "1")
        }
        val listener = object : NsdManager.RegistrationListener {
            override fun onServiceRegistered(info: NsdServiceInfo) =
                log("Advertising $SERVICE_TYPE as \"${info.serviceName}\"")
            override fun onRegistrationFailed(info: NsdServiceInfo, error: Int) =
                log("mDNS advertising failed (error $error): give the computer this device's address")
            override fun onServiceUnregistered(info: NsdServiceInfo) {}
            override fun onUnregistrationFailed(info: NsdServiceInfo, error: Int) {}
        }
        registration = listener
        nsd.registerService(info, NsdManager.PROTOCOL_DNS_SD, listener)
    }

    override fun stopAdvertising() {
        val listener = registration ?: return
        registration = null
        try {
            activity.getSystemService(NsdManager::class.java).unregisterService(listener)
        } catch (_: IllegalArgumentException) {
            // Registration had failed, so there is nothing to unregister
        }
    }

    override fun keepAwake(on: Boolean) {
        if (on) {
            activity.window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            // Wi-Fi power saving batches packets for 100 ms or more, which would make pitch arrive in lumps
            if (wifiLock == null) {
                val wifi = activity.applicationContext.getSystemService(WifiManager::class.java)
                @Suppress("DEPRECATION")
                val mode = if (Build.VERSION.SDK_INT >= 29) WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                    else WifiManager.WIFI_MODE_FULL_HIGH_PERF
                wifiLock = wifi.createWifiLock(mode, "NetMike").apply { setReferenceCounted(false); acquire() }
            }
        } else {
            activity.window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            wifiLock?.release()
            wifiLock = null
        }
    }

    override val canDimScreen = true

    override fun dimScreen(on: Boolean) {
        // Only this window's brightness, not the device's setting. Not 0: that turns some screens off.
        activity.window.attributes = activity.window.attributes.apply {
            screenBrightness = if (on) 0.01f else WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        }
    }

    override fun localAddresses(): List<String> = jvmLocalAddresses()

    override fun loadSettings() = MikeSettings(
        name = prefs.getString("name", "") ?: "",
        colour = prefs.getString("colour", DEFAULT_COLOUR) ?: DEFAULT_COLOUR,
        code = prefs.getString("code", "") ?: "",
        hub = prefs.getString("hub", "") ?: "",
        nameChosen = prefs.getBoolean("nameChosen", false),
        colourChosen = prefs.getBoolean("colourChosen", prefs.contains("colour")),  // Saved by an older version: kept
        highBitrate = prefs.getBoolean("highBitrate", false),
        noiseSuppression = prefs.getBoolean("noiseSuppression", false),
        dimWhenSinging = prefs.getBoolean("dimWhenSinging", true),
        micOffWhenIdle = prefs.getBoolean("micOffWhenIdle", false),
        minLevelDb = prefs.getInt("minLevelDb", MIN_LEVEL_OFF),
    )

    override fun saveSettings(settings: MikeSettings) {
        prefs.edit().putString("name", settings.name).putString("colour", settings.colour)
            .putString("code", settings.code).putString("hub", settings.hub)
            .putBoolean("nameChosen", settings.nameChosen).putBoolean("colourChosen", settings.colourChosen)
            .putBoolean("highBitrate", settings.highBitrate)
            .putBoolean("noiseSuppression", settings.noiseSuppression)
            .putBoolean("dimWhenSinging", settings.dimWhenSinging)
            .putBoolean("micOffWhenIdle", settings.micOffWhenIdle).putInt("minLevelDb", settings.minLevelDb).apply()
    }

    private companion object {
        const val SERVICE_TYPE = "_netmike._tcp"  // netmike::kServiceType
    }
}

/** AudioRecord read on a dedicated audio-priority thread, 10 ms at a time. */
private class AndroidMic(
    private val record: AudioRecord,
    override val description: String,
    suppressNoise: Boolean,
) : MicSource {
    override val sampleRate: Int = record.sampleRate
    /** Most devices have it on for this source already; null if this one has none to give */
    private val suppressor = if (suppressNoise) NoiseSuppressor.create(record.audioSessionId)?.apply { enabled = true } else null
    @Volatile private var running = false
    private var thread: Thread? = null

    override fun start(onAudio: (FloatArray, Int, Long) -> Unit) {
        record.startRecording()
        if (record.recordingState != AudioRecord.RECORDSTATE_RECORDING) {
            record.release()
            throw IllegalStateException("the microphone is in use by another app")
        }
        running = true
        thread = Thread({ capture(onAudio) }, "NetMike mic").apply { start() }
    }

    private fun capture(onAudio: (FloatArray, Int, Long) -> Unit) {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
        val buf = FloatArray(sampleRate / 100)
        val ts = AudioTimestamp()
        var frames = 0L
        while (running) {
            val n = record.read(buf, 0, buf.size, AudioRecord.READ_BLOCKING)
            if (n < 0) break
            if (n == 0) continue
            frames += n
            val now = System.nanoTime()
            // When the last sample was captured, from the input's own timestamp if it gives a believable one
            var last = now
            if (record.getTimestamp(ts, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS) {
                val t = ts.nanoTime + (frames - 1 - ts.framePosition) * 1_000_000_000L / sampleRate
                if (abs(now - t) < 500_000_000L) last = minOf(t, now)
            }
            onAudio(buf, n, last)
        }
    }

    override fun stop() {
        running = false
        record.stop()  // Also wakes a blocked read()
        thread?.join()
        thread = null
        suppressor?.release()
        record.release()
    }
}
