// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Plays the pitch phones send as piano-like notes: each slot's latest pitch, rounded to the nearest semitone, strikes
// a note when it starts or moves to another note, and the note is damped when the singer stops. Lets you hear what
// the hub receives. Polls Hub::latestPitch() from the audio output callback.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace netmike {

class Hub;

class Piano {
  public:
	explicit Piano(Hub const& hub);
	/// Adds the notes of every slot to out: frames mono samples at kAudioRate. Called on the audio output thread only.
	void render(float* out, std::size_t frames);
	/// Off: plays nothing, and any sounding notes stop.
	void setEnabled(bool on) { m_enabled = on; }
	bool enabled() const { return m_enabled; }

  private:
	static constexpr int kPartials = 10;
	struct Voice {
		bool active = false;
		bool released = false;
		double phase[kPartials] = {};
		double step[kPartials] = {};      // Phase increment per sample, radians
		double fast[kPartials] = {};      // Two-stage decay, like a struck string: a prompt part and an aftersound
		double slow[kPartials] = {};
		double fastMul[kPartials] = {}, slowMul[kPartials] = {};
		double release = 1.0;             // Damper: falls once released
		std::size_t attack = 0;           // Samples since the strike, for a click-free onset
		std::uint64_t serial = 0;         // Which strike this voice is playing
	};
	struct SlotState {
		int note = -1;                    // MIDI note sounding, -1 none
		int candidate = -1;               // Note the pitch has moved to, waiting to be confirmed
		std::size_t candidateSamples = 0; // How long it has held there
		std::size_t voice = SIZE_MAX;     // Index of the voice playing note, if serial still matches it (it may
		std::uint64_t serial = 0;         // have died away and been reused by another slot)
	};

	void update(std::size_t slot, std::size_t frames);
	void strike(SlotState& s, int note, float stableDb);
	Voice& freeVoice();

	Hub const& m_hub;
	std::atomic<bool> m_enabled{true};
	std::vector<SlotState> m_slots;
	std::vector<Voice> m_voices;     // Shared by all slots, so a released note can ring out
	std::uint64_t m_serial = 0;
};

}  // namespace netmike
