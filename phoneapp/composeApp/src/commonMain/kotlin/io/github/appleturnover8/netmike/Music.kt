// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import kotlin.math.abs
import kotlin.math.log2
import kotlin.math.roundToInt

/** A colour the app offers: [id] saved as the player's choice, [label] for people, [argb] to draw it, [hex] to send it. */
class MicColour(val id: String, val label: String, val argb: Long) {
    val hex: String get() = colourHex(argb)
}

/** Every X11 colour name, one per colour and four greys, in hue order: from the native library (native/colours.hh). */
val MIC_COLOURS: List<MicColour> by lazy {
    NetMikeNative.colours().toList().chunked(3).map { (id, label, rgb) -> MicColour(id, label, 0xFF000000 or rgb.toLong(16)) }
}

/** The colour a new install asks for, if the device's theme suggests none (see [defaultColour]) */
const val DEFAULT_COLOUR = "blue"

/** The offered colour with this id ("darkslategray"), if there is one. */
fun micColour(id: String): MicColour? = MIC_COLOURS.firstOrNull { it.id == id }

/** What to send the hub for the colour with this id: its "#rrggbb" (the default's for an unknown id). */
fun colourToSend(id: String): String = (micColour(id) ?: micColour(DEFAULT_COLOUR))?.hex ?: "#0000ff"

/**
 * The id of the colour to start with, from the device's own [themeColours] (the first that is not a grey): theme colours
 * are dull, and players' colours must stand out on the game's screen, so it is the bright colour offered that is nearest
 * in hue. [DEFAULT_COLOUR] if there is no such theme colour.
 */
fun defaultColour(themeColours: List<Long>): String {
    val hue = themeColours.map { HueOf(it) }.firstOrNull { it.chroma >= 32 }?.degrees ?: return DEFAULT_COLOUR
    return MIC_COLOURS.filter { c -> HueOf(c.argb).let { it.brightest >= 224 && it.chroma >= 0.8 * it.brightest } }
        .minByOrNull { c -> abs(HueOf(c.argb).degrees - hue).let { minOf(it, 360 - it) } }?.id ?: DEFAULT_COLOUR
}

/** The hue of an ARGB colour in [degrees] (0: red, 120: green, 240: blue), and how far it is from grey: [chroma], 0 to 255. */
private class HueOf(argb: Long) {
    private val r = (argb shr 16 and 255).toInt()
    private val g = (argb shr 8 and 255).toInt()
    private val b = (argb and 255).toInt()
    val brightest = maxOf(r, g, b)
    val chroma = brightest - minOf(r, g, b)
    val degrees = 60.0 * when {
        chroma == 0 -> 0.0
        brightest == r -> ((g - b).toDouble() / chroma).mod(6.0)
        brightest == g -> (b - r).toDouble() / chroma + 2
        else -> (r - g).toDouble() / chroma + 4
    }
}

/** "#rrggbb" (either case) as an opaque ARGB value, or null if [hex] is not that. */
fun colourArgb(hex: String): Long? {
    if (hex.length != 7 || hex[0] != '#') return null
    return hex.substring(1).toLongOrNull(16)?.let { 0xFF000000 or it }
}

/** "#rrggbb" for an ARGB (or RGB) value: how colours are sent to the hub. */
fun colourHex(argb: Long): String = "#" + (argb and 0xFFFFFF).toString(16).padStart(6, '0')

/** The offered colour that is exactly [hex] ("#rrggbb"), if there is one: for the colour the hub assigned. */
fun micColourOfHex(hex: String): MicColour? = colourArgb(hex)?.let { argb -> MIC_COLOURS.firstOrNull { it.argb == argb } }

fun midiOf(freq: Float): Double = 69.0 + 12.0 * log2(freq / 440.0)

private val NOTE_NAMES = listOf("C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B")

/** "A3 +12¢" */
fun noteName(freq: Float): String {
    val midi = midiOf(freq)
    val n = midi.roundToInt()
    val cents = ((midi - n) * 100).roundToInt()
    val sign = if (cents >= 0) "+" else "−"
    return "${NOTE_NAMES[((n % 12) + 12) % 12]}${n / 12 - 1} $sign${abs(cents)}¢"
}

/** Groups a pairing code for reading: XXXX-XXXX-... */
fun formatCode(code: String): String = code.chunked(4).joinToString("-")
