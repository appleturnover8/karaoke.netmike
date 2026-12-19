// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Net Mike in Performous (prototype): runs the hub and gives each of its slots a microphone, as the
// audio/net_mikes setting asks. Phones send the pitch they found while someone sings (a song, or the practice
// screen); the rest of the time, they send their voice if audio/pass-through is on, which Performous plays like the
// wired microphones, and nothing if it is off.
//
// The setting is only changed from the main menu, so only the main menu calls updateMicrophones(): never while a
// song or the practice screen is using the microphones. That is what makes it safe to add and remove microphones
// there.

#include <optional>
#include <string>

class Audio;

namespace netmike {

/// Starts, resizes or stops the hub to match audio/net_mikes, and keeps one microphone (an Analyzer whose
/// tones come from the hub) per slot at the end of audio.analyzers(), including after an audio restart. Cheap when
/// nothing has changed: call it every frame while the main menu is shown.
void updateMicrophones(Audio& audio);

/// Shows each microphone in its phone's colour when a phone has joined, left or changed colour; grey without a phone.
/// Not while someone sings (Audio::isSinging()): that waits until the song is over. Never adds or removes
/// microphones. Cheap when nothing has changed: call it every frame, on every screen, after any screen change.
void updateColours(Audio& audio);

/// Asks the phones for pitch while someone sings (Audio::isSinging(), and not paused), else for their voice if
/// audio/pass-through is on: the voice is then played with the wired microphones (Audio::setPassThroughSource()). Else
/// asks them to idle: nothing would use what they send. But not while a song is only paused: they may turn their
/// microphones off to idle, and would miss the first notes after the pause.
/// Cheap when nothing has changed: call it every frame, on every screen, after any screen change.
void updateSendMode(Audio& audio);

/// Stops the hub. Call once, at exit.
void shutdownHub();

struct MenuNotice {
	std::string pairingCode;  ///< Grouped for reading and typing
	std::string pairingUri;   ///< What the phone app scans: netmike://pair?...
};
/// What the main menu shows while the hub runs; nothing while it is off.
std::optional<MenuNotice> menuNotice();

}  // namespace netmike
