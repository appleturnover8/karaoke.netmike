// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import android.os.Bundle
import android.os.Process
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.cancel

class MainActivity : ComponentActivity() {
    private val scope = MainScope()
    private lateinit var controller: MikeController
    private var exiting = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        controller = MikeController(AndroidPlatform(this), scope)
        setContent { App(controller, onExit = ::exit) }
    }

    /** Any touch or key: lights the screen if it was dimmed. The touch also does what it would do on a bright one. */
    override fun onUserInteraction() {
        super.onUserInteraction()
        controller.userActive()
    }

    /** Exit in the menu: disconnects, closes the app and takes it out of Recents, then ends the process. */
    private fun exit() {
        exiting = true
        controller.stop()
        finishAndRemoveTask()
    }

    override fun onDestroy() {
        controller.stop()
        scope.cancel()
        super.onDestroy()
        // Otherwise Android keeps the process (and the native library's threads) cached until it needs the memory
        if (exiting) Process.killProcess(Process.myPid())
    }
}
