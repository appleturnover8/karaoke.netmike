// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Microphones in PipeWire, which every application sees as it does a sound card's: those that use PipeWire, and through
// its PulseAudio, JACK and ALSA replacements those that use these. Nothing needs root; they go when this object goes.

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct pw_thread_loop;
struct pw_context;
struct pw_core;

namespace netmike {

class PipeWireMics {
  public:
	/// fill(mic, out, frames): the next samples of microphone mic (0-based), mono float at kAudioRate. Called on
	/// PipeWire's real-time thread, only while something records from that microphone.
	using Fill = std::function<void(std::size_t mic, float* out, std::size_t frames)>;
	/// log(line): called on PipeWire's other thread, and from the constructor.
	using Log = std::function<void(std::string const& line)>;

	/// Adds count microphones, "Net Mike 1" and so on. Throws std::runtime_error if it cannot, such as when PipeWire is
	/// not running.
	PipeWireMics(std::size_t count, Fill fill, Log log);
	~PipeWireMics();
	PipeWireMics(PipeWireMics const&) = delete;
	PipeWireMics& operator=(PipeWireMics const&) = delete;

	/// The connection to PipeWire has gone (it was restarted, say), and the microphones with it: make a new one of these.
	bool lost() const { return m_lost; }

  private:
	struct Mic;
	struct Events;
	void close();

	Fill m_fill;
	Log m_log;
	std::atomic<bool> m_lost{false};
	pw_thread_loop* m_loop = nullptr;
	pw_context* m_context = nullptr;
	pw_core* m_core = nullptr;
	std::unique_ptr<Events> m_events;
	std::vector<std::unique_ptr<Mic>> m_mics;
};

}  // namespace netmike
