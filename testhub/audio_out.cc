// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "audio_out.hh"

#include "protocol.hh"

#include <portaudio.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>

namespace netmike {

namespace {
	/// ALSA and JACK print diagnostics to stderr while PortAudio probes devices, which would scribble over the
	/// curses screen. Sends stderr to /dev/null for the lifetime of this object.
	class QuietStderr {
	  public:
		QuietStderr(): m_saved(::dup(2)) {
			int null = ::open("/dev/null", O_WRONLY);
			if (null >= 0) { ::dup2(null, 2); ::close(null); }
		}
		~QuietStderr() {
			if (m_saved >= 0) { ::dup2(m_saved, 2); ::close(m_saved); }
		}
		QuietStderr(QuietStderr const&) = delete;
		QuietStderr& operator=(QuietStderr const&) = delete;
	  private:
		int m_saved;
	};

	int callback(void const*, void* output, unsigned long frames, PaStreamCallbackTimeInfo const*, PaStreamCallbackFlags, void* self) {
		static_cast<AudioOut*>(self)->render(static_cast<float*>(output), frames);
		return paContinue;
	}
}

AudioOut::AudioOut(std::function<void(float*, std::size_t)> fill): m_fill(std::move(fill)) {
	QuietStderr quiet;
	PaError err = Pa_Initialize();
	if (err != paNoError) { m_error = Pa_GetErrorText(err); return; }
	m_initialised = true;
	PaDeviceIndex dev = Pa_GetDefaultOutputDevice();
	if (dev == paNoDevice) { m_error = "no default output device"; return; }
	PaDeviceInfo const* info = Pa_GetDeviceInfo(dev);
	PaStreamParameters params{};
	params.device = dev;
	params.channelCount = 1;
	params.sampleFormat = paFloat32;
	params.suggestedLatency = info ? info->defaultLowOutputLatency : 0.02;
	PaStream* stream = nullptr;
	err = Pa_OpenStream(&stream, nullptr, &params, kAudioRate, paFramesPerBufferUnspecified, paClipOff, &callback, this);
	if (err != paNoError) { m_error = Pa_GetErrorText(err); return; }
	err = Pa_StartStream(stream);
	if (err != paNoError) { m_error = Pa_GetErrorText(err); Pa_CloseStream(stream); return; }
	m_stream = stream;
	m_device = info && info->name ? info->name : "default";
}

AudioOut::~AudioOut() {
	QuietStderr quiet;
	if (m_stream) {
		Pa_StopStream(static_cast<PaStream*>(m_stream));
		Pa_CloseStream(static_cast<PaStream*>(m_stream));
	}
	if (m_initialised) Pa_Terminate();
}

void AudioOut::render(float* out, std::size_t frames) {
	m_fill(out, frames);  // Even when off, so the buffers keep moving and nothing stale plays when it is back on
	if (!m_enabled) std::fill(out, out + frames, 0.0f);
}

}  // namespace netmike
