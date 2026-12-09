// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp

actual val qrScanAvailable = false

/** Not offered on the desktop (qrScanAvailable is false): paste the netmike://pair?... text or type the code. */
@Composable
actual fun QrScanner(message: String?, onScanned: (String) -> Unit, onClose: () -> Unit, onTypeCode: () -> Unit) {
    Column(Modifier.fillMaxSize().padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Text("This version cannot use a camera.")
        Button(onClick = onTypeCode) { Text("Type code") }
        Button(onClick = onClose) { Text("Back") }
    }
}
