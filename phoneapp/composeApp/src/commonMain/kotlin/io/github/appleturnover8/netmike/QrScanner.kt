// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.runtime.Composable

/** True where [QrScanner] has a camera to use (Android). Elsewhere the pairing code is typed or pasted. */
expect val qrScanAvailable: Boolean

/**
 * A full-screen camera view that reads QR codes, asking for the camera permission itself.
 * [onScanned] gets each code read (a repeat of the same code at most every couple of seconds); the caller closes the
 * scanner when it accepts one, or sets [message] to say why not and lets it keep looking. [onTypeCode]: the user
 * gave up on the camera and wants to type the code.
 */
@Composable
expect fun QrScanner(message: String?, onScanned: (String) -> Unit, onClose: () -> Unit, onTypeCode: () -> Unit)
