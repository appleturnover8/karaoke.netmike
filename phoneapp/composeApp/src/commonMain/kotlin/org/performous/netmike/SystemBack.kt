package org.performous.netmike

import androidx.compose.runtime.Composable

/** Runs [onBack] for the system Back gesture or button (Android) instead of leaving the app; nothing on the desktop. */
@Composable
expect fun SystemBack(onBack: () -> Unit)
