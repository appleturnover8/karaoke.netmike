// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.foundation.Canvas
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.geometry.Size
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.AlertDialog
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenuAnchorType
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.Icon
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.material3.IconButton
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

@Composable
fun App(controller: MikeController, onExit: () -> Unit) {
    val ui by controller.ui.collectAsState()
    val settings by controller.settings.collectAsState()
    var scanning by remember { mutableStateOf(false) }
    var scanMessage by remember { mutableStateOf<String?>(null) }
    var typingCode by remember { mutableStateOf(false) }
    var showingLog by remember { mutableStateOf(false) }
    var showingAbout by remember { mutableStateOf(false) }
    var showingOptions by remember { mutableStateOf(false) }
    MaterialTheme(colorScheme = darkColorScheme()) {
        Surface(Modifier.fillMaxSize()) {
            if (scanning) {
                QrScanner(
                    message = scanMessage,
                    onScanned = { text ->
                        scanMessage = controller.connect(text, typed = false)
                        if (scanMessage == null) scanning = false
                    },
                    onClose = { scanning = false },
                    onTypeCode = {
                        scanning = false
                        typingCode = true
                    },
                )
                return@Surface
            }
            if (showingLog) {
                LogScreen(ui.log, onBack = { showingLog = false })
                return@Surface
            }
            if (showingAbout) {
                AboutScreen(onBack = { showingAbout = false })
                return@Surface
            }
            if (showingOptions) {
                OptionsScreen(ui, settings, controller, onBack = { showingOptions = false })
                return@Surface
            }
            if (typingCode) {
                CodeDialog(
                    title = if (qrScanAvailable) "QR code failed" else "Pairing code",
                    // Without a camera the code is typed every time: offer the last one
                    initial = if (qrScanAvailable) "" else formatCode(NetMikeNative.parsePairing(settings.code)[0]),
                    connect = { text -> controller.connect(text, typed = true) },
                    onDone = { typingCode = false },
                )
            }
            // Focusable so that it, not Player Name, gets the focus Android before 9 gives a new window: that would
            // open the keyboard at every launch
            Box(Modifier.fillMaxSize().safeDrawingPadding().focusable(), contentAlignment = Alignment.TopCenter) {
                Column(Modifier.widthIn(max = 720.dp).fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    // Pinned at the top, whatever is scrolled: the heading, and Mute with what is being sent. Mute only
                    // while connected: there is nothing to mute before that
                    TitleBar(
                        onShowOptions = { showingOptions = true },
                        onShowAbout = { showingAbout = true },
                        onShowLog = { showingLog = true },
                        onExit = onExit,
                    )
                    if (ui.running && ui.state == "Streaming") {
                        MuteButton(ui, onClick = controller::toggleMute)
                    } else if (ui.running) {
                        val hub = settings.hub.ifBlank { "the computer" }
                        Text(if (ui.reconnecting) "Connection lost.\nWaiting for $hub" else "Waiting for $hub", fontSize = 18.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.fillMaxWidth(), textAlign = TextAlign.Center)
                    }
                    Column(
                        Modifier.weight(1f).verticalScroll(rememberScrollState()),
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        OutlinedTextField(
                            value = settings.name,
                            onValueChange = { v -> controller.updateSettings { it.copy(name = v.take(24), nameChosen = true) } },
                            label = { Text("Player Name") },
                            singleLine = true,
                            enabled = !ui.running,
                            modifier = Modifier.fillMaxWidth(),
                        )
                        ColourPicker(settings.colour, assigned = ui.assignedColour, enabled = !ui.running) { colour ->
                            controller.updateSettings { it.copy(colour = colour, colourChosen = true) }
                        }
                        ConnectButton(
                            running = ui.running,
                            onConnect = {
                                if (qrScanAvailable) {
                                    scanMessage = null
                                    scanning = true
                                } else {
                                    typingCode = true
                                }
                            },
                            onDisconnect = controller::stop,
                        )
                        if (!ui.running && settings.code.isNotBlank()) ReconnectButton(settings.hub, onClick = controller::start)
                        ui.problem?.let { Text(it, color = MaterialTheme.colorScheme.error) }
                        if (ui.mic.isNotEmpty() || ui.state == "Streaming" && ui.mode == "idle") PitchCard(ui, colourArgb(ui.assignedColour) ?: micColour(settings.colour)?.argb, settings.minLevelDb, onMeterClick = { showingOptions = true })
                    }
                }
            }
        }
    }
}

/** "Dark Slate Grey" for "darkslategray" */
private fun colourLabel(id: String) = micColour(id)?.label ?: id

/** A colour square, outlined so that black and grey show on the dark theme. */
@Composable
private fun Swatch(argb: Long?, modifier: Modifier = Modifier.size(24.dp)) {
    Box(modifier.background(Color(argb ?: 0xFF808080)).border(1.dp, Color(0xFF9E9E9E)))
}

/**
 * A drop-down field like Player Name above it: the chosen colour's square and name, the others in its menu. While
 * connected it shows the colour the hub [assigned] ("#rrggbb"), which differs from the one asked for when that
 * looked too like another player's (the hub moves it just far enough away): by its name if it has one, else as
 * Custom. The preference ([colour], an id) stays as chosen, for next time.
 */
private val MENU_ITEM_HEIGHT = 40.dp
/** Six and a half rows: the half row shows there are more, and it fits below the field on a small phone */
private val MENU_HEIGHT = MENU_ITEM_HEIGHT * 6.5f

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ColourPicker(colour: String, assigned: String, enabled: Boolean, onPick: (String) -> Unit) {
    var open by remember { mutableStateOf(false) }
    val chosen = micColour(colour)
    val assignedArgb = colourArgb(assigned)
    val changed = assignedArgb != null && assignedArgb != chosen?.argb
    val shownLabel = if (changed) micColourOfHex(assigned)?.label ?: "Custom" else colourLabel(colour)
    val shownArgb = if (changed) assignedArgb else chosen?.argb
    // The menu is as wide as the field
    val density = LocalDensity.current
    var fieldWidth by remember { mutableStateOf(0.dp) }
    ExposedDropdownMenuBox(expanded = open && enabled, onExpandedChange = { open = it && enabled }) {
        OutlinedTextField(
            value = shownLabel,
            onValueChange = {},
            readOnly = true,
            enabled = enabled,
            singleLine = true,
            label = { Text("Player Colour") },
            supportingText = if (changed) ({ Text("${colourLabel(colour)} was too like another player's") }) else null,
            leadingIcon = { Swatch(shownArgb) },
            trailingIcon = { ExposedDropdownMenuDefaults.TrailingIcon(expanded = open && enabled) },
            modifier = Modifier.menuAnchor(ExposedDropdownMenuAnchorType.PrimaryNotEditable, enabled).fillMaxWidth()
                .onSizeChanged { fieldWidth = with(density) { it.width.toDp() } },
        )
        ExposedDropdownMenu(expanded = open && enabled, onDismissRequest = { open = false }) {
            ColourList(colour, fieldWidth) { id ->
                onPick(id)
                open = false
            }
        }
    }
}

/**
 * The colours, opened scrolled to the chosen one, a few rows down from the top. Lazy, so only the rows in view are
 * built: building all of them made the menu take a second or more to open, long enough to tap again and close it.
 * A fixed size, because the menu asks its content how wide it wants to be, which a lazy list cannot answer.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ColourList(colour: String, width: Dp, onPick: (String) -> Unit) {
    val state = remember { LazyListState(maxOf(0, MIC_COLOURS.indexOfFirst { it.id == colour } - 2)) }
    LazyColumn(Modifier.width(width).height(MENU_HEIGHT), state = state) {
        items(MIC_COLOURS, key = { it.id }) { option ->
            val picked = option.id == colour
            DropdownMenuItem(
                text = { Text(option.label, fontWeight = if (picked) FontWeight.Bold else null) },
                leadingIcon = { Swatch(option.argb) },
                trailingIcon = if (picked) ({ Text("✓") }) else null,
                onClick = { onPick(option.id) },
                modifier = Modifier.height(MENU_ITEM_HEIGHT),  // Material's 48 dp is roomier than a long list needs
                contentPadding = ExposedDropdownMenuDefaults.ItemContentPadding,
            )
        }
    }
}

/**
 * The main connection control: scanning the QR code a computer shows pairs and starts listening for it; Disconnect
 * stops, back to where scanning starts again.
 */
@Composable
private fun ConnectButton(running: Boolean, onConnect: () -> Unit, onDisconnect: () -> Unit) {
    val modifier = Modifier.fillMaxWidth().height(64.dp)
    if (running) {
        Button(onClick = onDisconnect, modifier = modifier) { Text("Disconnect", fontSize = 20.sp) }
    } else {
        Button(onClick = onConnect, modifier = modifier) {
            QrIcon(Modifier.size(32.dp))
            Spacer(Modifier.size(12.dp))
            Text(if (qrScanAvailable) "Scan to Connect" else "Enter Code to Connect", fontSize = 20.sp)
        }
    }
}

/** Connects without scanning, to the computer last scanned ([hub], if its name is known), while its code is the same. */
@Composable
private fun ReconnectButton(hub: String, onClick: () -> Unit) {
    OutlinedButton(onClick = onClick, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp)) {
        Text(if (hub.isBlank()) "Reconnect" else "Reconnect to $hub", fontSize = 16.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** A QR code drawn from its three finder squares and a few modules, in the current content colour. */
@Composable
private fun QrIcon(modifier: Modifier) {
    val colour = LocalContentColor.current
    Canvas(modifier) {
        val m = size.minDimension / 7f  // A 7 x 7 module grid
        fun finder(x: Int, y: Int) {
            drawRect(colour, Offset(x * m, y * m), Size(3 * m, 3 * m), style = Stroke(m * 0.8f))
            drawRect(colour, Offset((x + 1) * m, (y + 1) * m), Size(m, m))
        }
        finder(0, 0)
        finder(4, 0)
        finder(0, 4)
        for ((x, y) in listOf(4 to 4, 6 to 4, 5 to 5, 4 to 6, 6 to 6)) drawRect(colour, Offset(x * m, y * m), Size(m, m))
    }
}

/** Typing the code printed under the QR code, for when scanning fails. */
@Composable
private fun CodeDialog(title: String, initial: String, connect: (String) -> String?, onDone: () -> Unit) {
    var text by remember { mutableStateOf(initial) }
    var error by remember { mutableStateOf<String?>(null) }
    AlertDialog(
        onDismissRequest = onDone,
        title = { Text(title) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Type the code shown under the QR code.")
                OutlinedTextField(
                    value = text,
                    onValueChange = { text = it.uppercase().take(40); error = null },
                    isError = error != null,
                    supportingText = error?.let { { Text(it) } },
                    singleLine = true,
                    textStyle = MaterialTheme.typography.bodyLarge.copy(fontFamily = FontFamily.Monospace),
                    keyboardOptions = KeyboardOptions(capitalization = KeyboardCapitalization.Characters, autoCorrectEnabled = false),
                )
            }
        },
        confirmButton = {
            TextButton(onClick = {
                error = connect(text)
                if (error == null) onDone()
            }) { Text("Connect") }
        },
        dismissButton = { TextButton(onClick = onDone) { Text("Cancel") } },
    )
}

/**
 * Big enough to hit without looking, and readable from across the room: the mute toggle, shown as a microphone
 * (struck through when muted), and under it what is leaving this device (its colour too). Shown only while
 * connected; a mute set during a session carries over to the next.
 */
@Composable
private fun MuteButton(ui: MikeUi, onClick: () -> Unit) {
    val (status, background) = when {
        ui.muted -> "Off" to Color(0xFFF9A825)  // Amber: the user's own choice
        ui.mode == "audio" -> "Sending Voice" to Color(0xFFC62828)
        ui.mode == "idle" -> "Idle" to Color(0xFF546E7A)  // Grey: nothing is sent until the hub asks
        else -> "Sending Pitch Data" to Color(0xFF2E7D32)
    }
    Button(
        onClick = onClick,
        modifier = Modifier.fillMaxWidth().height(112.dp),
        colors = ButtonDefaults.buttonColors(
            containerColor = background,
            contentColor = if (ui.muted) Color.Black else Color.White,
        ),
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            // Only the standard symbol for the current state, as call apps show it: the microphone, struck through when
            // muted (the words "Mute" and "Unmute" confused people: state or action?); the line under it says what is
            // being sent
            when {
                ui.muted -> Icon(AppIcons.MicOff, contentDescription = "Muted: tap to unmute", Modifier.size(48.dp))
                else -> Icon(AppIcons.Mic, contentDescription = "Tap to mute", Modifier.size(48.dp))
            }
            Text(status, fontSize = 18.sp, fontWeight = FontWeight.Medium)
        }
    }
}

@Composable
private fun PitchCard(ui: MikeUi, argb: Long?, minLevelDb: Int, onMeterClick: () -> Unit) {
    val colour = argb?.let { Color(it) } ?: MaterialTheme.colorScheme.primary
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            // A fixed height (in sp, so it follows the font size setting): "♯" and "¢" come from a fallback font with
            // taller lines, and the card bounced as the text switched between a note and "silent"
            Row(
                Modifier.fillMaxWidth().height(with(LocalDensity.current) { 27.sp.toDp() }),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                // Voice mode does no pitch analysis: it only tells talking from silence. "quiet" there, because the sound is
                // sent all the same. Idle: nothing is sent until the hub asks, and the microphone may
                // be off until then
                when {
                    ui.mode == "idle" ->
                        Text("waiting for a song", fontSize = 18.sp, fontStyle = FontStyle.Italic, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1)
                    ui.silent ->
                        Text(if (ui.mode == "audio") "quiet" else if (ui.tooQuiet) "too quiet" else "silent", fontSize = 18.sp, fontStyle = FontStyle.Italic, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1)
                    ui.mode == "audio" ->
                        Text("chatting", fontSize = 18.sp, fontStyle = FontStyle.Italic, maxLines = 1)
                    else ->
                        Text(noteName(ui.freq), fontSize = 18.sp, fontWeight = FontWeight.Bold, maxLines = 1)
                }
                Spacer(Modifier.size(12.dp))
                if (ui.freq > 0f) Text("${(ui.freq * 10).toInt() / 10.0} Hz", style = MaterialTheme.typography.bodyLarge, maxLines = 1)
                Spacer(Modifier.weight(1f))
                val level = if (ui.peakDb > -100f) "${ui.peakDb.toInt()} dB" else "–"
                Text(if (ui.mic.isEmpty()) "Microphone off" else "Level $level", style = MaterialTheme.typography.bodySmall, maxLines = 1)
            }
            // Tapping it opens Options, where its marker is set
            if (ui.mic.isNotEmpty()) LevelMeter(ui.peakDb, minLevelDb, Modifier.clickable(onClickLabel = "Set the marker", onClick = onMeterClick))
            // Only pitch mode has pitch to draw
            if (ui.mode == "pitch") PitchGraph(ui.pitchHistory, colour, Modifier.fillMaxWidth().height(120.dp))
        }
    }
}

/**
 * The input level, -60 dB .. 0 dB, with a marker at [minLevelDb] (none if that is off): notes are ignored while the level
 * is left of it, and the bar is grey then.
 */
@Composable
fun LevelMeter(peakDb: Float, minLevelDb: Int, modifier: Modifier = Modifier) {
    val scheme = MaterialTheme.colorScheme
    val on = minLevelDb > MIN_LEVEL_OFF
    val bar = if (on && peakDb < minLevelDb) scheme.outline else scheme.primary
    Canvas(modifier.fillMaxWidth().height(24.dp)) {
        fun x(db: Float) = size.width * ((db + 60f) / 60f).coerceIn(0f, 1f)
        val thick = 6.dp.toPx()
        val top = (size.height - thick) / 2
        drawRect(scheme.surfaceContainerHighest, Offset(0f, top), Size(size.width, thick))
        drawRect(bar, Offset(0f, top), Size(x(peakDb), thick))
        if (on) drawLine(scheme.tertiary, Offset(x(minLevelDb.toFloat()), 0f), Offset(x(minLevelDb.toFloat()), size.height), 3.dp.toPx())
    }
}

/** The last few seconds of pitch, newest at the right; the note range follows the data. */
@Composable
private fun PitchGraph(history: List<Float>, colour: Color, modifier: Modifier) {
    val voiced = history.filter { it > 0f }.map { midiOf(it) }
    val mid = if (voiced.isEmpty()) 60.0 else (voiced.min() + voiced.max()) / 2
    val lo = minOf(voiced.minOrNull() ?: mid, mid - 6.0) - 1.0
    val hi = maxOf(voiced.maxOrNull() ?: mid, mid + 6.0) + 1.0
    Canvas(modifier.background(Color(0xFF101418))) {
        val step = size.width / MikeController.HISTORY
        val x0 = size.width - history.size * step
        history.forEachIndexed { i, f ->
            if (f <= 0f) return@forEachIndexed
            val y = size.height * (1f - ((midiOf(f) - lo) / (hi - lo)).toFloat())
            drawCircle(colour, radius = 3f, center = Offset(x0 + i * step, y))
        }
    }
}

/**
 * The centred title, with the overflow menu (⋮) at the right: the usual place for what most people never need, here
 * the options, About, the log, and Exit (closes the app completely, disconnecting first).
 */
@Composable
private fun TitleBar(onShowOptions: () -> Unit, onShowAbout: () -> Unit, onShowLog: () -> Unit, onExit: () -> Unit) {
    var menuOpen by remember { mutableStateOf(false) }
    Box(Modifier.fillMaxWidth()) {
        Text(
            "Net Mike",
            style = MaterialTheme.typography.headlineMedium,
            textAlign = TextAlign.Center,
            modifier = Modifier.fillMaxWidth().align(Alignment.Center),
        )
        Box(Modifier.align(Alignment.CenterEnd)) {
            IconButton(onClick = { menuOpen = true }) { Icon(AppIcons.MoreVert, contentDescription = "More") }
            DropdownMenu(expanded = menuOpen, onDismissRequest = { menuOpen = false }) {
                DropdownMenuItem(text = { Text("Options") }, onClick = {
                    menuOpen = false
                    onShowOptions()
                })
                DropdownMenuItem(text = { Text("About") }, onClick = {
                    menuOpen = false
                    onShowAbout()
                })
                DropdownMenuItem(text = { Text("Log") }, onClick = {
                    menuOpen = false
                    onShowLog()
                })
                DropdownMenuItem(text = { Text("Exit") }, onClick = {
                    menuOpen = false
                    onExit()
                })
            }
        }
    }
}

/** The session log, full screen; Back (the arrow, or the system's) returns. Newest at the bottom, scrolled to. */
@Composable
private fun LogScreen(lines: List<String>, onBack: () -> Unit) {
    SystemBack(onBack)
    val scroll = rememberScrollState()
    LaunchedEffect(lines.size) { scroll.scrollTo(scroll.maxValue) }
    Column(Modifier.fillMaxSize().safeDrawingPadding().padding(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = onBack) { Icon(AppIcons.ArrowBack, contentDescription = "Back") }
            Text("Log", style = MaterialTheme.typography.titleLarge)
        }
        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(scroll).padding(horizontal = 8.dp)) {
            if (lines.isEmpty()) Text("Nothing yet: the log starts when you connect.", fontStyle = FontStyle.Italic)
            val theirs = SpanStyle(fontWeight = FontWeight.Bold, color = MaterialTheme.colorScheme.tertiary)
            for (line in lines) Text(markTheirWords(line, theirs), fontFamily = FontFamily.Monospace, fontSize = 12.sp)
        }
    }
}

/** Text in [ and ] is what the other side sent (the native code puts it so: quoteForeign), shown in [style]. */
private fun markTheirWords(line: String, style: SpanStyle): AnnotatedString = buildAnnotatedString {
    var at = 0
    for (match in Regex("""\[[^\[\]]*\]""").findAll(line)) {
        append(line.substring(at, match.range.first))
        withStyle(style) { append(match.value) }
        at = match.range.last + 1
    }
    append(line.substring(at))
}
