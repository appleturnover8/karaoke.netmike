// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "pipewire_mics.hh"

#include "protocol.hh"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace netmike {

struct PipeWireMics::Mic {
	PipeWireMics* owner = nullptr;
	std::size_t index = 0;
	std::string name;
	pw_stream* stream = nullptr;
	spa_hook listener{};
	bool recording = false;
};

struct PipeWireMics::Events {
	spa_hook coreListener{};

	static void coreError(void* data, std::uint32_t id, int, int res, char const* message) {
		auto& self = *static_cast<PipeWireMics*>(data);
		if (id == PW_ID_CORE && res == -EPIPE) self.m_lost = true;
		else self.m_log(std::string("PipeWire: ") + message);
	}

	static void stateChanged(void* data, pw_stream_state, pw_stream_state state, char const* error) {
		auto& mic = *static_cast<Mic*>(data);
		if (state == PW_STREAM_STATE_ERROR) {
			mic.owner->m_log(mic.name + ": " + (error ? error : "PipeWire error"));
			mic.owner->m_lost = true;
		}
		bool const recording = state == PW_STREAM_STATE_STREAMING;
		if (recording != mic.recording) mic.owner->m_log(mic.name + (recording ? ": in use" : ": no longer in use"));
		mic.recording = recording;
	}

	static void process(void* data) {
		auto& mic = *static_cast<Mic*>(data);
		pw_buffer* const buffer = pw_stream_dequeue_buffer(mic.stream);
		if (!buffer) return;
		spa_data& d = buffer->buffer->datas[0];
		if (d.data) {
			std::size_t frames = d.maxsize / sizeof(float);
			if (buffer->requested) frames = std::min(frames, static_cast<std::size_t>(buffer->requested));
			mic.owner->m_fill(mic.index, static_cast<float*>(d.data), frames);
			d.chunk->offset = 0;
			d.chunk->stride = sizeof(float);
			d.chunk->size = static_cast<std::uint32_t>(frames * sizeof(float));
		}
		pw_stream_queue_buffer(mic.stream, buffer);
	}

	static pw_core_events const* core() {
		static pw_core_events const events = [] {
			pw_core_events e{};
			e.version = PW_VERSION_CORE_EVENTS;
			e.error = &coreError;
			return e;
		}();
		return &events;
	}
	static pw_stream_events const* stream() {
		static pw_stream_events const events = [] {
			pw_stream_events e{};
			e.version = PW_VERSION_STREAM_EVENTS;
			e.state_changed = &stateChanged;
			e.process = &process;
			return e;
		}();
		return &events;
	}
};

PipeWireMics::PipeWireMics(std::size_t count, Fill fill, Log log)
  : m_fill(std::move(fill)), m_log(std::move(log)), m_events(std::make_unique<Events>()) {
	pw_init(nullptr, nullptr);
	auto require = [](bool ok, char const* what) {
		if (!ok) throw std::runtime_error(std::string("cannot ") + what + ": " + std::strerror(errno));
	};
	try {
		m_loop = pw_thread_loop_new("netmiked", nullptr);
		require(m_loop, "make a PipeWire loop");
		m_context = pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0);
		require(m_context, "make a PipeWire context");
		require(pw_thread_loop_start(m_loop) == 0, "start the PipeWire loop");
		pw_thread_loop_lock(m_loop);
		struct Unlock {
			pw_thread_loop* loop;
			~Unlock() { pw_thread_loop_unlock(loop); }
		} const unlock{m_loop};
		m_core = pw_context_connect(m_context, pw_properties_new(PW_KEY_APP_NAME, "Net Mike", nullptr), 0);
		require(m_core, "connect to PipeWire");
		pw_core_add_listener(m_core, &m_events->coreListener, Events::core(), this);
		for (std::size_t i = 0; i < count; ++i) {
			m_mics.push_back(std::make_unique<Mic>());
			Mic& mic = *m_mics.back();
			std::string const number = std::to_string(i + 1);
			mic.owner = this;
			mic.index = i;
			mic.name = "Net Mike " + number;
			// The node's name is what applications remember the microphone by: it must stay the same
			mic.stream = pw_stream_new(m_core, mic.name.c_str(), pw_properties_new(
			  PW_KEY_MEDIA_CLASS, "Audio/Source",
			  PW_KEY_NODE_NAME, ("netmike.mic" + number).c_str(),
			  PW_KEY_NODE_DESCRIPTION, mic.name.c_str(),
			  PW_KEY_NODE_NICK, mic.name.c_str(),
			  PW_KEY_NODE_VIRTUAL, "true",
			  PW_KEY_NODE_LATENCY, "512/48000",
			  PW_KEY_PRIORITY_SESSION, "100",  // Below sound cards' (1000 and up): never the default by itself
			  PW_KEY_MEDIA_ICON_NAME, "audio-input-microphone",
			  nullptr));
			require(mic.stream, "make a microphone");
			pw_stream_add_listener(mic.stream, &mic.listener, Events::stream(), &mic);

			std::uint8_t space[1024];
			spa_pod_builder builder;
			spa_pod_builder_init(&builder, space, sizeof space);
			spa_audio_info_raw info{};
			info.format = SPA_AUDIO_FORMAT_F32;
			info.rate = kAudioRate;
			info.channels = 1;
			info.position[0] = SPA_AUDIO_CHANNEL_MONO;
			spa_pod const* params[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};
			int const res = pw_stream_connect(mic.stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
			  static_cast<pw_stream_flags>(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1);
			if (res < 0) throw std::runtime_error("cannot add " + mic.name + " to PipeWire: " + std::strerror(-res));
		}
	} catch (...) {
		close();
		throw;
	}
}

PipeWireMics::~PipeWireMics() { close(); }

void PipeWireMics::close() {
	if (m_loop) pw_thread_loop_stop(m_loop);  // From here on there are no callbacks
	for (auto& mic: m_mics) {
		if (!mic->stream) continue;
		spa_hook_remove(&mic->listener);
		pw_stream_destroy(mic->stream);
	}
	m_mics.clear();
	if (m_core) {
		spa_hook_remove(&m_events->coreListener);
		pw_core_disconnect(m_core);
	}
	if (m_context) pw_context_destroy(m_context);
	if (m_loop) pw_thread_loop_destroy(m_loop);
	m_core = nullptr;
	m_context = nullptr;
	m_loop = nullptr;
	pw_deinit();
}

}  // namespace netmike
