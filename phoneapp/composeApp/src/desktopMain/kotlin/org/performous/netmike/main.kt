package org.performous.netmike

import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Window
import androidx.compose.ui.window.application
import androidx.compose.ui.window.rememberWindowState
import kotlin.system.exitProcess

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
                    )
                }
            }
        }
        LaunchedEffect(Unit) { if (autoStart) controller.start() }
        val exit = {
            controller.stop()
            exitApplication()
        }
        Window(
            onCloseRequest = exit,
            title = "Net Mike",
            state = rememberWindowState(width = 520.dp, height = 860.dp),
        ) {
            App(controller, onExit = exit)
        }
    }
}

private fun usage(problem: String): Nothing {
    System.err.println("$problem\nUsage: Net Mike [--code CODE|URI] [--name NAME] [--colour COLOUR] [--start]")
    exitProcess(2)
}
