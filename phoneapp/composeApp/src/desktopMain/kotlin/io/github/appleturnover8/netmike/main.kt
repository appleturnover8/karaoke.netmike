// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.graphics.painter.BitmapPainter
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.graphics.toComposeImageBitmap
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Window
import androidx.compose.ui.window.application
import androidx.compose.ui.window.rememberWindowState
import kotlin.system.exitProcess
import org.jetbrains.skia.Data
import org.jetbrains.skia.Surface
import org.jetbrains.skia.svg.SVGDOM

/**
 * Options: --code CODE (a pairing code, or the netmike://pair?... text of a pairing QR code), --name NAME,
 * --colour COLOUR (one of the app's colour names, such as darkorange or "Dark Orange"), --start (start straight away).
 */
fun main(args: Array<String>) {
    val options = mutableMapOf<String, String>()
    var autoStart = false
    var i = 0
    while (i < args.size) {
        when (val arg = args[i++]) {
            "--start" -> autoStart = true
            "--code", "--name", "--colour", "--color" -> {
                if (i >= args.size) usage("$arg needs a value")
                options[arg.replace("color", "colour")] = args[i++]
            }
            else -> usage("unknown option $arg")
        }
    }
    val colour = options["--colour"]?.let { c ->
        val wanted = c.replace(" ", "")
        MIC_COLOURS.firstOrNull { it.id.equals(wanted, ignoreCase = true) || it.label.replace(" ", "").equals(wanted, ignoreCase = true) }?.id
            ?: usage("--colour $c is not one of the app's colour names")
    }
    application {
        val scope = rememberCoroutineScope()
        val controller = remember {
            MikeController(DesktopPlatform(), scope).apply {
                updateSettings { s ->
                    s.copy(
                        code = options["--code"] ?: s.code,
                        hub = if (options["--code"] != null) "" else s.hub,
                        name = options["--name"] ?: s.name,
                        nameChosen = s.nameChosen || options["--name"] != null,
                        colour = colour ?: s.colour,
                        colourChosen = s.colourChosen || colour != null,
                    )
                }
            }
        }
        LaunchedEffect(Unit) { if (autoStart) controller.start() }
        val exit = {
            controller.stop()
            exitApplication()
        }
        val icon = remember { netMikeIcon() }
        Window(
            onCloseRequest = exit,
            title = "Net Mike",
            icon = icon,
            state = rememberWindowState(width = 520.dp, height = 860.dp),
        ) {
            App(controller, onExit = exit)
        }
    }
}

/**
 * Net Mike's icon for the window and the taskbar (else they show Java's): art/netmike-icon.svg, which the build puts
 * on the classpath, drawn at 256 px. Null, and Java's icon, if it cannot be drawn.
 */
private fun netMikeIcon(): Painter? = runCatching {
    val svg = object {}.javaClass.getResourceAsStream("/netmike-icon.svg")?.use { it.readBytes() } ?: return null
    val artSize = 108f  // The SVG's width and height
    val size = 256
    val surface = Surface.makeRasterN32Premul(size, size)
    surface.canvas.scale(size / artSize, size / artSize)
    SVGDOM(Data.makeFromBytes(svg)).apply { setContainerSize(artSize, artSize) }.render(surface.canvas)
    BitmapPainter(surface.makeImageSnapshot().toComposeImageBitmap())
}.getOrNull()

private fun usage(problem: String): Nothing {
    System.err.println("$problem\nUsage: Net Mike [--code CODE|URI] [--name NAME] [--colour COLOUR] [--start]")
    exitProcess(2)
}
