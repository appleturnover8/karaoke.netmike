// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

#include <functional>
#include <string>

namespace netmike { class Hub; class AudioOut; class Piano; }

/// Runs the console monitor until File -> Exit (or SIGINT/SIGTERM). Returns the process exit code.
/// showPairingQr: Microphones > Pairing QR code; returns a line to show in the status bar.
/// notice: shown in the status bar for a few seconds at start (empty: none).
/// audio: plays phones in audio mode; Audio > Speakers switches it on and off.
/// piano: plays pitch data as notes; Audio > Piano switches it on and off.
int runUi(netmike::Hub& hub, std::string const& logPath, std::function<std::string()> const& showPairingQr,
  std::string const& notice, netmike::AudioOut& audio, netmike::Piano& piano);
