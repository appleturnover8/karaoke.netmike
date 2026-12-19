// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

/** What the user can choose, full screen. Each works at once, connected or not, and is remembered. */
@Composable
fun OptionsScreen(ui: MikeUi, settings: MikeSettings, controller: MikeController, onBack: () -> Unit) {
    SystemBack(onBack)
    DisposableEffect(controller) {
        controller.keepLit = true
        onDispose { controller.keepLit = false }
    }
    Column(Modifier.fillMaxSize().safeDrawingPadding().padding(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = onBack) { Icon(AppIcons.ArrowBack, contentDescription = "Back") }
            Text("Options", style = MaterialTheme.typography.titleLarge)
        }
        Box(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.widthIn(max = 600.dp).fillMaxWidth().padding(vertical = 8.dp)) {
                Heading("Pitch Mode")
                MinLevelOption(ui, settings.minLevelDb, onChange = controller::setMinLevel)
                Heading("Voice Mode")
                Option(
                    "Higher Bitrate Sound",
                    "Better sound, above all for singing and music. Needs good Wi-Fi: dropouts are easier to hear.",
                    settings.highBitrate,
                    onChange = controller::setHighBitrate,
                )
                Option(
                    "Noise Suppression",
                    if (controller.canSuppressNoise) "Takes out background noise. Good for talking, but it can spoil singing and music."
                    else "This device has none.",
                    settings.noiseSuppression && controller.canSuppressNoise,
                    enabled = controller.canSuppressNoise,
                    onChange = controller::setNoiseSuppression,
                )
                Text(
                    "These two do not change Pitch Mode, for karaoke songs.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(12.dp),
                )
                Heading("Between Songs")
                Option(
                    "Turn Microphone Off When Idle",
                    "While the game needs neither your singing nor your voice. The microphone takes a moment to come back for the " +
                        "next song. Off: it stays on, but nothing is sent.",
                    settings.micOffWhenIdle,
                    onChange = controller::setMicOffWhenIdle,
                )
                Heading("Screen")
                Option(
                    "Dim Screen When Singing",
                    if (controller.canDimScreen) "Turns the brightness right down while you sing or talk, until you are " +
                        "silent for ${MikeController.DIM_UNTIL_SILENT.inWholeSeconds} seconds. Touch the screen to light it for a moment."
                    else "Not on this device.",
                    settings.dimWhenSinging && controller.canDimScreen,
                    enabled = controller.canDimScreen,
                    onChange = controller::setDimWhenSinging,
                )
            }
        }
    }
}

@Composable
private fun Heading(text: String) = Text(
    text,
    style = MaterialTheme.typography.titleSmall,
    color = MaterialTheme.colorScheme.primary,
    modifier = Modifier.padding(start = 12.dp, end = 12.dp, top = 12.dp),
)

/** The level below which notes are ignored: a slider, under the level meter while the microphone is on. */
@Composable
private fun MinLevelOption(ui: MikeUi, minLevelDb: Int, onChange: (Int) -> Unit) {
    val dim = MaterialTheme.colorScheme.onSurfaceVariant
    Column(Modifier.fillMaxWidth().padding(12.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text("Ignore Quiet Notes", style = MaterialTheme.typography.titleMedium)
            Text(if (minLevelDb <= MIN_LEVEL_OFF) "Off" else "Below $minLevelDb dB", style = MaterialTheme.typography.titleMedium)
        }
        Text(
            "So that your phone does not pick up the person singing beside you. Hold it as you do to sing. Sing, then let them " +
                "sing, and put the marker between the two. Too high, and it ignores your own soft notes too.",
            style = MaterialTheme.typography.bodyMedium,
            color = dim,
        )
        if (ui.mic.isNotEmpty()) {
            LevelMeter(ui.peakDb, minLevelDb, Modifier.padding(top = 8.dp))
            Text(
                "Loudest in the last 3 seconds: ${if (ui.recentPeakDb > -100f) "${ui.recentPeakDb.roundToInt()} dB" else "–"}",
                style = MaterialTheme.typography.bodyMedium,
            )
        } else {
            Text("Connect to see how loud you are here.", style = MaterialTheme.typography.bodyMedium, modifier = Modifier.padding(top = 8.dp))
        }
        // The same scale as the meter
        Slider(
            value = minLevelDb.toFloat(),
            onValueChange = { onChange(it.roundToInt()) },
            valueRange = MIN_LEVEL_OFF.toFloat()..0f,
            modifier = Modifier.semantics { contentDescription = "Ignore notes quieter than" },
        )
    }
}

/** A switch with its name and what it does; a tap anywhere on it switches. */
@Composable
private fun Option(title: String, text: String, on: Boolean, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().toggleable(on, enabled = enabled, role = Role.Switch, onValueChange = onChange).padding(12.dp),
        horizontalArrangement = Arrangement.spacedBy(16.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f).alpha(if (enabled) 1f else 0.5f)) {
            Text(title, style = MaterialTheme.typography.titleMedium)
            Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Switch(on, onCheckedChange = null, enabled = enabled)
    }
}
