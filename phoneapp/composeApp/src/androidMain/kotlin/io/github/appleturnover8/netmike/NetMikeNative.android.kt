// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

actual object NetMikeNative {
    init {
        System.loadLibrary("netmike")
    }

    actual external fun parsePairing(text: String): Array<String>
    actual external fun version(): String
    actual external fun colours(): Array<String>
    actual external fun create(code: String, name: String, colour: String, port: Int, sampleRate: Double, advertise: Boolean, muted: Boolean): Long
    actual external fun setMuted(handle: Long, muted: Boolean)
    actual external fun setHighBitrate(handle: Long, high: Boolean)
    actual external fun setMinLevel(handle: Long, db: Float)
    actual external fun destroy(handle: Long)
    actual external fun feed(handle: Long, samples: FloatArray, count: Int, lastSampleNanos: Long)
    actual external fun statusText(handle: Long): Array<String>
    actual external fun statusNumbers(handle: Long): DoubleArray
    actual external fun drainLog(handle: Long): Array<String>
}
