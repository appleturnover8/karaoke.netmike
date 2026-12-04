// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Plays what the hub mixes from phones in audio mode, through PortAudio (as Performous does), on the default output.

#include <atomic>
#include <functional>
#include <string>

namespace netmike {

class AudioOut {
  public:
	/// fill(out, frames): mono float samples at kAudioRate. Called on PortAudio's thread.
	explicit AudioOut(std::function<void(float*, std::size_t)> fill);
	~AudioOut();
	AudioOut(AudioOut const&) = delete;
	AudioOut& operator=(AudioOut const&) = delete;

	bool ok() const { return m_stream != nullptr; }
	std::string const& error() const { return m_error; }  ///< Why there is no output, or empty
	std::string const& device() const { return m_device; }
	/// Off: plays silence (the hub keeps receiving and discarding). For stopping feedback through speakers near a phone.
	void setEnabled(bool on) { m_enabled = on; }
	bool enabled() const { return m_enabled; }

	/// The output callback's work: fills out with frames samples. Called on PortAudio's thread.
	void render(float* out, std::size_t frames);

  private:
	std::function<void(float*, std::size_t)> m_fill;
	std::atomic<bool> m_enabled{true};
	void* m_stream = nullptr;  // PaStream*
	bool m_initialised = false;
	std::string m_error, m_device;
};

}  // namespace netmike
