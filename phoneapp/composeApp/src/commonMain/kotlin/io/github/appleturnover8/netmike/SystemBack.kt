// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
package io.github.appleturnover8.netmike

import androidx.compose.runtime.Composable

/** Runs [onBack] for the system Back gesture or button (Android) instead of leaving the app; nothing on the desktop. */
@Composable
expect fun SystemBack(onBack: () -> Unit)
