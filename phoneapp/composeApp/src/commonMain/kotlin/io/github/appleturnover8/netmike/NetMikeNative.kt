// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

/**
 * The native Net Mike library (phoneapp/native): Performous' pitch analysis plus the Net Mike protocol.
 * A handle is a native PhoneSession; stop feeding audio before calling [destroy].
 */
expect object NetMikeNative {
    /**
     * A scanned pairing QR code (netmike://pair?...) or a typed pairing code: [normalised code, hub name, error].
     * The code is empty, and error says why, if [text] is neither.
     */
    fun parsePairing(text: String): Array<String>

    /** Net Mike's version, "x.y.z" (the repository's VERSION file) */
    fun version(): String

    /** The colours the app offers (netmike::kColours), in order: [id, label, RRGGBB, ...]. Sent as "#rrggbb". */
    fun colours(): Array<String>

    /**
     * Starts listening for a hub (a karaoke game, or a Microphone Receiver). [port] 0 picks any free port. [advertise]: advertise with mDNS from native
     * code (desktop Linux); Android advertises through NsdManager instead. [muted]: start muted.
     * @throws IllegalArgumentException for a bad code or option
     * @throws IllegalStateException if it cannot listen
     */
    fun create(code: String, name: String, colour: String, port: Int, sampleRate: Double, advertise: Boolean, muted: Boolean): Long
    fun destroy(handle: Long)

    /** Mono samples; [lastSampleNanos]: capture time of the last one, on the System.nanoTime() clock. */
    fun feed(handle: Long, samples: FloatArray, count: Int, lastSampleNanos: Long)

    /** Muted: send nothing, in either mode. Tells the hub at once. */
    fun setMuted(handle: Long, muted: Boolean)

    /** Sends the voice at 96 instead of 32 kbit/s. Off until set; it can change at any time. */
    fun setHighBitrate(handle: Long, high: Boolean)

    /** Pitch mode: sends notes while the level is below [db] as silence. -200, none, until set; it can change at any time. */
    fun setMinLevel(handle: Long, db: Float)

    /** [state, hub, assigned colour, last error, mode ("pitch"/"audio"/"idle"), muted ("true"/"false")] */
    fun statusText(handle: Long): Array<String>

    /** [port, slot, freq Hz, stable dB, peak dB, pitch frames sent, audio packets sent, too quiet (1/0)] */
    fun statusNumbers(handle: Long): DoubleArray

    /** Log lines since the last call. */
    fun drainLog(handle: Long): Array<String>
}
