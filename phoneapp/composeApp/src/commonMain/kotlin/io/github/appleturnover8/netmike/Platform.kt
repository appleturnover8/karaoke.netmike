// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

/** A microphone delivering mono float samples on its own thread. */
interface MicSource {
    val sampleRate: Int
    val description: String

    /** [onAudio] gets (samples, count, capture time of the last sample on the System.nanoTime() clock). */
    fun start(onAudio: (FloatArray, Int, Long) -> Unit)

    /**
     * Stops and waits for the capture thread, so no further [start] callback runs afterwards, and releases the
     * microphone. Also releases a source that was never started.
     */
    fun stop()
}

/**
 * Saved as soon as they change. [code]: as scanned or typed (normalised when used); [hub]: the name of the computer it
 * pairs with, if known; [nameChosen]: the user has edited [name], so it is never replaced by a default, and
 * [colourChosen] the same for [colour]. The options [highBitrate] and [noiseSuppression] are for voice mode only; [dimWhenSinging] is for both modes;
 * [micOffWhenIdle] for neither; [minLevelDb] is for pitch mode only.
 */
data class MikeSettings(
    val name: String = "",
    val colour: String = DEFAULT_COLOUR,  // A colour id ("darkslategray"); sent as its "#rrggbb"
    val code: String = "",
    val hub: String = "",
    val nameChosen: Boolean = false,
    val colourChosen: Boolean = false,
    val highBitrate: Boolean = false,
    val noiseSuppression: Boolean = false,
    val dimWhenSinging: Boolean = true,
    val micOffWhenIdle: Boolean = false,
    val minLevelDb: Int = MIN_LEVEL_OFF,  // Quieter notes are ignored
)

/** [MikeSettings.minLevelDb] for ignoring nothing: the bottom of the level meter */
const val MIN_LEVEL_OFF = -60
/** The most [MikeSettings.minLevelDb] can be: above it, hardly anyone's singing would count */
const val MIN_LEVEL_MAX = -6

/** What differs between Android and the desktop. All calls happen on the UI thread. */
interface Platform {
    /** True where native code advertises over mDNS itself (desktop Linux with Avahi). */
    val nativeAdvertising: Boolean
    /** The player name to start with, until the user edits it: the login name on the desktop, else [deviceName]. */
    val defaultName: String
    /** This device's name (the default player name before [defaultName] could be the user's). */
    val deviceName: String
    /** This device's theme or wallpaper colours (ARGB), most important first, for [defaultColour]; empty if it has none to give. */
    val themeColours: List<Long>

    fun hasMicPermission(): Boolean
    fun requestMicPermission(onResult: (Boolean) -> Unit)

    /** Whether [openMic] can suppress noise on this device */
    val canSuppressNoise: Boolean

    /**
     * [suppressNoise]: processed by the device, for talking; without, as little processed as it can be, for singing.
     * @throws Exception with a readable message if no microphone can be opened
     */
    fun openMic(suppressNoise: Boolean): MicSource

    fun advertise(name: String, port: Int, log: (String) -> Unit)
    fun stopAdvertising()
    fun keepAwake(on: Boolean)

    /** Whether [dimScreen] does anything on this device */
    val canDimScreen: Boolean

    /** The screen as dark as it goes while still showing something, or (false) as bright as the user has it. */
    fun dimScreen(on: Boolean)

    /** This device's LAN addresses, for connecting by hand when mDNS does not get through. */
    fun localAddresses(): List<String>

    fun loadSettings(): MikeSettings
    fun saveSettings(settings: MikeSettings)
}
