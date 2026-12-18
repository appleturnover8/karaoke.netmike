// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.PI
import kotlin.math.sin

// The big button's colours (MuteButton), so the pictures match what people see
private val PITCH_GREEN = Color(0xFF2E7D32)
private val VOICE_RED = Color(0xFFC62828)

/** What Net Mike does, for people rather than engineers: a few short sections, each with a picture. Full screen. */
@Composable
fun AboutScreen(onBack: () -> Unit) {
    SystemBack(onBack)
    Column(Modifier.fillMaxSize().safeDrawingPadding().padding(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = onBack) { Icon(AppIcons.ArrowBack, contentDescription = "Back") }
            Text("About Net Mike", style = MaterialTheme.typography.titleLarge)
        }
        Box(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()), contentAlignment = Alignment.TopCenter) {
            Column(
                Modifier.widthIn(max = 600.dp).fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Section(
                    "What it does",
                    "Net Mike turns your phone into a microphone for your computer: for karaoke games such as Performous, " +
                        "or, with a Microphone Receiver, for any program. Scan the QR code on the computer's screen, then " +
                        "sing or talk into your phone.",
                ) {
                    Picture(AppIcons.Smartphone, "Your phone")
                    Arrow()
                    Picture(AppIcons.Tv, "Computer")
                }
                Section(
                    "Pitch Mode: for singing",
                    "While you sing in a karaoke game, your phone works out which notes you are singing and sends only those, not your " +
                        "voice. The big button turns green and says Sending Pitch Data.",
                ) {
                    Drawn("You sing") { Wave(LocalContentColor.current) }
                    Arrow()
                    Picture(AppIcons.Smartphone, "Your\nphone")
                    Arrow()
                    Drawn("Just the\nnotes") { Notes(PITCH_GREEN) }
                    Arrow()
                    Picture(AppIcons.Tv, "Karaoke\ngame")
                }
                Section(
                    "Voice Mode: for talking",
                    "Your phone can send your voice instead: between songs, for the game to play through its speakers, " +
                        "or all the time, to a Microphone Receiver. The big button turns red and says Sending Voice.",
                ) {
                    Drawn("You talk") { Wave(LocalContentColor.current) }
                    Arrow()
                    Picture(AppIcons.Smartphone, "Your\nphone")
                    Arrow()
                    Drawn("Your\nvoice") { Wave(VOICE_RED) }
                    Arrow()
                    Picture(AppIcons.VolumeUp, "Speakers")
                }
                Section(
                    "Idle: between songs",
                    "When the game needs neither, your phone sends nothing. The big button turns grey and says Idle. It " +
                        "starts again by itself for the next song. An option turns the microphone off meanwhile.",
                ) {
                    Picture(AppIcons.Smartphone, "Your\nphone")
                    Picture(AppIcons.Tv, "Karaoke\ngame")
                }
                Section(
                    "The game switches for you",
                    "You don't need to do anything: the game uses Pitch Mode for each song, and can use Voice Mode in " +
                        "between. Press Mute at any time to send nothing at all. Only you can unmute.",
                ) {
                    ModeBar("Voice", VOICE_RED, 1f)
                    ModeBar("Pitch: the song", PITCH_GREEN, 2.2f)
                    ModeBar("Voice", VOICE_RED, 1f)
                }
                Section(
                    "Microphone Receiver: for any program",
                    "The Net Mike Daemon (netmiked) is a Microphone Receiver for Linux computers. Like the receiver of a " +
                        "wireless microphone, it picks up your phone and passes the sound on: voice chat and other " +
                        "programs see an ordinary microphone called Net Mike 1.",
                ) {
                    Picture(AppIcons.Smartphone, "Your phone")
                    Arrow()
                    Picture(AppIcons.Mic, "Receiver")
                    Arrow()
                    Picture(AppIcons.Tv, "Any program")
                }
                Section(
                    "Private",
                    "Everything your phone sends is scrambled (encrypted). The QR code holds a secret key, so only the " +
                        "computer whose code you scanned can connect to your phone. It works only on " +
                        "your local network, nothing goes over the internet, and the microphone is on only while " +
                        "you are connected.",
                ) {
                    Picture(AppIcons.Smartphone, "Your phone")
                    Arrow()
                    Picture(AppIcons.Lock, "Encrypted")
                    Arrow()
                    Picture(AppIcons.Tv, "Computer")
                }
                Section(
                    "Your colour",
                    "Pick any colour you like. If it looks too much like another player's, the computer changes yours " +
                        "a little (lighter, darker or stronger) so the two are easy to tell apart, and the app shows " +
                        "the colour you got. Your choice is kept for next time.",
                ) {
                    Drawn("Another player") { Swatch(0xFFFFFFFF) }
                    Drawn("You pick") { Swatch(0xFFFFFFF0) }
                    Arrow()
                    Drawn("You get") { Swatch(0xFFF5F5AF) }
                }
                Text(
                    "Version ${NetMikeNative.version()}",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.fillMaxWidth().padding(top = 4.dp),
                )
                // The GPL's "appropriate legal notices" for a program with a user interface
                Text(
                    "Copyright (C) 2026 appleturnover8. " +
                        "Net Mike is free software: you can share and change it under the GNU General Public License, " +
                        "version 3 or later. It comes with NO WARRANTY. Its pitch analysis comes from Performous " +
                        "(GPL version 2 or later), and its symbols from Material Design (Apache License 2.0).",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.fillMaxWidth().padding(bottom = 8.dp),
                )
            }
        }
    }
}

/** A heading, a picture (a row of [picture]'s items, spread evenly on a darker panel) and a few sentences. */
@Composable
private fun Section(title: String, text: String, picture: @Composable RowScope.() -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Text(title, style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(Color(0xFF1E2228)).padding(12.dp),
            horizontalArrangement = Arrangement.SpaceEvenly,
            verticalAlignment = Alignment.CenterVertically,
            content = picture,
        )
        Text(text, style = MaterialTheme.typography.bodyLarge)
    }
}

/**
 * One thing in a picture: [content] drawn in a 40 dp square, with its label under it. As wide as the label, which
 * never wraps by itself (it would break a word in two on a narrow phone): put "\n" where it may.
 */
@Composable
private fun Drawn(label: String, content: @Composable () -> Unit) {
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(40.dp), contentAlignment = Alignment.Center) { content() }
        Text(label, fontSize = 12.sp, textAlign = TextAlign.Center, lineHeight = 14.sp, softWrap = false)
    }
}

@Composable
private fun Picture(icon: ImageVector, label: String) = Drawn(label) {
    Icon(icon, contentDescription = null, Modifier.size(36.dp))
}

/** "Goes to", between the things in a picture */
@Composable
private fun Arrow() {
    val colour = LocalContentColor.current.copy(alpha = 0.6f)
    Canvas(Modifier.size(16.dp, 40.dp)) {
        val y = size.height / 2
        val w = 2.dp.toPx()
        drawLine(colour, Offset(0f, y), Offset(size.width, y), w, StrokeCap.Round)
        drawLine(colour, Offset(size.width, y), Offset(size.width - 5.dp.toPx(), y - 5.dp.toPx()), w, StrokeCap.Round)
        drawLine(colour, Offset(size.width, y), Offset(size.width - 5.dp.toPx(), y + 5.dp.toPx()), w, StrokeCap.Round)
    }
}

/** A sound: a wave that dies away */
@Composable
private fun Wave(colour: Color) {
    Canvas(Modifier.size(36.dp, 28.dp)) {
        val path = Path()
        val steps = 60
        for (i in 0..steps) {
            val t = i / steps.toFloat()
            val y = size.height / 2 * (1 - (1 - t * 0.6f) * sin(t * 5 * 2 * PI).toFloat())
            if (i == 0) path.moveTo(0f, y) else path.lineTo(t * size.width, y)
        }
        drawPath(path, colour, style = Stroke(2.dp.toPx(), cap = StrokeCap.Round))
    }
}

/** Notes as karaoke games draw them: bars at different heights */
@Composable
private fun Notes(colour: Color) {
    Canvas(Modifier.size(36.dp, 28.dp)) {
        val h = 5.dp.toPx()
        val r = CornerRadius(h / 2)
        val w = size.width / 3
        for ((i, level) in listOf(0.7f, 0.25f, 0.5f).withIndex()) {
            drawRoundRect(colour, Offset(i * w, level * (size.height - h)), Size(w - 2.dp.toPx(), h), r)
        }
    }
}

/** A colour square, outlined like the colour picker's */
@Composable
private fun Swatch(argb: Long) {
    Box(Modifier.size(28.dp).background(Color(argb)).border(1.dp, Color(0xFF9E9E9E)))
}

/** A stretch of time in one mode, [weight] for how long */
@Composable
private fun RowScope.ModeBar(label: String, colour: Color, weight: Float) {
    Box(
        Modifier.weight(weight).height(40.dp).clip(RoundedCornerShape(8.dp)).background(colour),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, color = Color.White, fontSize = 13.sp, fontWeight = FontWeight.Medium, textAlign = TextAlign.Center)
    }
}
