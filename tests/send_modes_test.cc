// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// Tests what phones send (SendMode): a real Hub and a real PhoneSession on this computer, fed a synthesised tone, and an
// older phone that does not know idle mode (OldPhone below).

#include "hub.hh"
#include "phone_session.hh"
#include "protocol.hh"

#include <nlohmann/json.hpp>
#include <rtc/rtc.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

using namespace netmike;
using namespace std::chrono_literals;
using json = nlohmann::json;

namespace {
	int g_failures = 0;

	void check(bool ok, std::string const& what) {
		std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
		if (!ok) ++g_failures;
	}

	/// Whether it comes true in time
	bool eventually(std::function<bool()> const& condition, std::chrono::milliseconds limit = 10s) {
		auto const end = std::chrono::steady_clock::now() + limit;
		while (!condition()) {
			if (std::chrono::steady_clock::now() >= end) return false;
			std::this_thread::sleep_for(5ms);
		}
		return true;
	}

	HubOptions hubFor(std::string const& code, std::uint16_t port) {
		HubOptions o;
		o.pairingCode = code;
		o.manualPeers.emplace_back("127.0.0.1", port);
		o.mdns = false;          // Not the real phones on this network
		o.scanFallback = false;
		o.initialSlots = 1;
		return o;
	}

	SlotView slotOf(Hub const& hub) {
		HubView const v = hub.view();
		return v.slots.empty() ? SlotView{} : v.slots[0];
	}

	bool hearsNote(Hub const& hub, double freq) {
		auto const p = hub.latestPitch(0);
		return p && std::abs(p->freq - freq) < 5.0;
	}

	/// The loudest sample of the next 20 ms of the phones' voice
	float voicePeak(Hub& hub) {
		std::vector<float> out(kAudioFrameSamples);
		hub.mixAudio(out.data(), out.size());
		float peak = 0.0f;
		for (float v: out) peak = std::max(peak, std::abs(v));
		return peak;
	}

	/// A phone with a singer who holds one note: feeds a PhoneSession in real time, as a microphone does.
	class SingingPhone {
	  public:
		explicit SingingPhone(std::string const& code): m_session(options(code)), m_thread([this] { run(); }) {}
		~SingingPhone() {
			m_quit = true;
			m_thread.join();
		}
		PhoneSession& session() { return m_session; }
		PhoneStatus status() const { return m_session.status(); }
		void sing(double freq) { m_freq = freq; }
		/// Pitch frames and audio packets sent so far
		std::uint64_t sent() const {
			PhoneStatus const s = status();
			return s.framesSent + s.audioPacketsSent;
		}
	  private:
		static PhoneOptions options(std::string const& code) {
			PhoneOptions o;
			o.code = code;
			o.name = "Test";
			o.port = 0;
			o.advertise = false;
			return o;
		}
		void run() {
			std::vector<float> chunk(480);  // 10 ms
			double phase = 0.0;
			auto next = std::chrono::steady_clock::now();
			while (!m_quit) {
				double const step = 2.0 * 3.14159265358979 * m_freq / 48000.0;
				for (float& v: chunk) {
					// With overtones, as a voice has
					v = static_cast<float>(0.2 * std::sin(phase) + 0.1 * std::sin(2.0 * phase) + 0.05 * std::sin(3.0 * phase));
					phase += step;
				}
				m_session.feed(chunk.data(), chunk.size(), nowUs());
				next += 10ms;
				std::this_thread::sleep_until(next);
			}
		}
		std::atomic<double> m_freq{440.0};
		std::atomic<bool> m_quit{false};
		PhoneSession m_session;
		std::thread m_thread;
	};

	/// A phone from before idle mode: its hello has no "modes", and it ignores a mode it does not know, so that it goes on
	/// with what it was doing. Says it sends what it was asked to; sends pitch frames (440 Hz) when told to.
	class OldPhone {
	  public:
		explicit OldPhone(std::string code): m_code(std::move(code)) {
			rtc::WebSocketServer::Configuration cfg;
			cfg.port = 0;
			cfg.enableTls = true;
			cfg.maxMessageSize = kMaxSignallingMessage;
			m_server = std::make_unique<rtc::WebSocketServer>(cfg);
			m_server->onClient([this](std::shared_ptr<rtc::WebSocket> sock) {
				m_ws = sock;
				sock->onOpen([this] { m_ws->send(json{{"t", "challenge"}, {"v", kProtocolVersion}, {"nonce", m_nonce}}.dump()); });
				sock->onMessage([this](rtc::message_variant m) { if (auto* text = std::get_if<std::string>(&m)) signal(json::parse(*text)); });
			});
		}
		~OldPhone() {
			if (m_pc) m_pc->close();
			m_server->stop();
		}
		std::uint16_t port() const { return m_server->port(); }
		/// Every mode the hub asked for, in order
		std::vector<std::string> asked() const {
			std::lock_guard<std::mutex> l(m_mutex);
			return m_asked;
		}
		void sendPitch() {
			std::lock_guard<std::mutex> l(m_mutex);
			if (!m_pitch || !m_pitch->isOpen()) return;
			PitchFrame const f{nowUs(), 440.0f, -20.0f};
			auto const packet = encodePitchPacket(m_seq++, &f, 1);
			m_pitch->send(packet.data(), packet.size());
		}
	  private:
		void signal(json const& j) {
			std::string const type = j.value("t", "");
			if (type == "auth") {
				m_hubNonce = j.value("nonce", "");
				m_ws->send(json{{"t", "auth-ok"}, {"mac", mac(m_code, "phone-auth", {m_nonce, m_hubNonce})}}.dump());
			} else if (type == "offer") {
				m_pc = std::make_shared<rtc::PeerConnection>(rtc::Configuration{});
				m_pc->onGatheringStateChange([this](rtc::PeerConnection::GatheringState s) {
					if (s != rtc::PeerConnection::GatheringState::Complete) return;
					std::string const sdp = usableCandidatesOnly(*m_pc->localDescription(), "127.0.0.1");
					m_ws->send(json{{"t", "answer"}, {"sdp", sdp}, {"mac", mac(m_code, "answer", {m_nonce, m_hubNonce, sdp})}}.dump());
				});
				m_pc->onDataChannel([this](std::shared_ptr<rtc::DataChannel> dc) { channel(dc); });
				m_pc->setRemoteDescription(rtc::Description(usableCandidatesOnly(j.value("sdp", ""), "127.0.0.1"), "offer"));
			}
		}
		void channel(std::shared_ptr<rtc::DataChannel> const& dc) {
			std::lock_guard<std::mutex> l(m_mutex);
			m_channels.push_back(dc);
			if (dc->label() == kPitchLabel) m_pitch = dc;
			if (dc->label() != kControlLabel) return;
			m_control = dc;
			dc->onMessage([this](rtc::message_variant m) { if (auto* text = std::get_if<std::string>(&m)) control(json::parse(*text)); });
			dc->onOpen([this] {
				send({{"t", "hello"}, {"name", "Old"}, {"colour", "#00ff00"}, {"analyzer", "performous-analyzer"}});
				sendState("pitch");
			});
		}
		void control(json const& j) {
			std::string const type = j.value("t", "");
			if (type == "ping") send({{"t", "pong"}, {"id", j["id"]}, {"t1", j["t1"]}, {"t2", nowUs()}});
			if (type != "mode") return;
			std::string const mode = j.value("mode", "");
			{
				std::lock_guard<std::mutex> l(m_mutex);
				m_asked.push_back(mode);
			}
			if (mode == "pitch" || mode == "audio") sendState(mode);
		}
		void sendState(std::string const& mode) { send({{"t", "state"}, {"mode", mode}, {"muted", false}}); }
		void send(json const& j) {
			std::shared_ptr<rtc::DataChannel> dc;
			{
				std::lock_guard<std::mutex> l(m_mutex);
				dc = m_control;
			}
			if (dc) dc->send(j.dump());
		}

		std::string const m_code;
		std::string const m_nonce = randomNonce();
		std::string m_hubNonce;
		mutable std::mutex m_mutex;
		std::vector<std::string> m_asked;
		std::uint32_t m_seq = 0;
		std::vector<std::shared_ptr<rtc::DataChannel>> m_channels;
		std::shared_ptr<rtc::DataChannel> m_control, m_pitch;
		std::shared_ptr<rtc::PeerConnection> m_pc;
		std::shared_ptr<rtc::WebSocket> m_ws;
		std::unique_ptr<rtc::WebSocketServer> m_server;
	};

	// ---- The tests ----

	void namesOnTheWire() {
		std::cout << "Names on the wire" << std::endl;
		for (auto const& [mode, name]: {std::pair{SendMode::Pitch, "pitch"}, {SendMode::Audio, "audio"}, {SendMode::Idle, "idle"}}) {
			check(toString(mode) == std::string(name), std::string("toString gives ") + name);
			check(parseSendMode(name) == mode, std::string("parseSendMode takes ") + name);
		}
		for (char const* bad: {"", "Idle", "idle ", "voice"}) check(!parseSendMode(bad), std::string("parseSendMode refuses \"") + bad + "\"");
	}

	/// Waits until the hub, the phone and what the phone says agree
	bool settles(Hub const& hub, SingingPhone const& phone, SendMode mode) {
		return eventually([&] {
			SlotView const s = slotOf(hub);
			return s.requested == mode && s.sending == mode && phone.status().mode == mode;
		});
	}

	/// That the phone sends nothing and the game gets nothing, for a while
	void checkSilent(Hub& hub, SingingPhone const& phone, std::string const& when) {
		// What was under way when the mode changed, and the end of the voice: the hub fades it out as it is played
		for (int i = 0; i < 5; ++i) {
			voicePeak(hub);
			std::this_thread::sleep_for(20ms);
		}
		std::uint64_t const before = phone.sent();
		bool pitch = false;
		float voice = 0.0f;
		for (int i = 0; i < 25; ++i) {
			pitch = pitch || hub.latestPitch(0).has_value();
			voice = std::max(voice, voicePeak(hub));
			std::this_thread::sleep_for(20ms);
		}
		check(phone.sent() == before, when + ": the phone sends nothing");
		check(!pitch, when + ": the game gets no pitch");
		check(voice == 0.0f, when + ": the game gets no voice");
	}

	void everyMode() {
		std::cout << "From each mode to the others" << std::endl;
		std::string const code = generatePairingCode();
		SingingPhone phone(code);
		Hub hub(hubFor(code, phone.session().port()));
		check(eventually([&] { return slotOf(hub).state == SlotState::Connected; }), "the phone connects");
		check(eventually([&] { return hearsNote(hub, 440.0); }), "at first it sends pitch");

		hub.setMode(0, SendMode::Idle);
		check(settles(hub, phone, SendMode::Idle), "pitch to idle: the phone goes idle, and says so");
		checkSilent(hub, phone, "idle after pitch");
		PhoneStatus const idle = phone.status();
		check(idle.peakDb > -40.0f, "idle: the app still has the input level to show");
		check(idle.freq == 0.0f, "idle: no pitch is analysed");

		phone.session().setMuted(true);
		check(eventually([&] { return slotOf(hub).muted; }), "idle: muting still reaches the hub");
		phone.session().setMuted(false);
		check(eventually([&] { return !slotOf(hub).muted; }), "idle: and so does unmuting");
		checkSilent(hub, phone, "idle after unmuting");

		// Longer than either side waits for the other (kHubSilenceLimitUs, kPhoneSilenceLimitUs)
		std::this_thread::sleep_for(5s);
		check(slotOf(hub).state == SlotState::Connected && phone.status().state == PhoneStatus::State::Streaming, "idle: the connection stays up");

		phone.sing(660.0);
		std::this_thread::sleep_for(100ms);
		std::uint64_t const lostBefore = slotOf(hub).lost;
		hub.setMode(0, SendMode::Pitch);
		check(eventually([&] { return hearsNote(hub, 660.0); }, 1s), "idle to pitch: the game gets the note sung now");
		check(settles(hub, phone, SendMode::Pitch), "idle to pitch: the phone says so");
		std::this_thread::sleep_for(200ms);
		check(slotOf(hub).lost - lostBefore < 10, "idle to pitch: the time spent idle does not count as lost frames");

		hub.setMode(0, SendMode::Audio);
		check(settles(hub, phone, SendMode::Audio), "pitch to audio");
		check(eventually([&] { return voicePeak(hub) > 0.05f; }), "audio: the game gets the voice");
		hub.setMode(0, SendMode::Idle);
		check(settles(hub, phone, SendMode::Idle), "audio to idle");
		checkSilent(hub, phone, "idle after audio");
		hub.setMode(0, SendMode::Audio);
		check(eventually([&] { return voicePeak(hub) > 0.05f; }), "idle to audio: the game gets the voice");
	}

	void idleBeforeConnecting() {
		std::cout << "A phone that connects to a slot that is idle already" << std::endl;
		std::string const code = generatePairingCode();
		SingingPhone phone(code);
		Hub hub(hubFor(code, phone.session().port()));
		hub.setMode(0, SendMode::Idle);
		check(settles(hub, phone, SendMode::Idle), "goes idle by itself");
		checkSilent(hub, phone, "idle from the start");
		check(slotOf(hub).playerName == "Test", "the game knows the player all the same");
		hub.setMode(0, SendMode::Pitch);
		check(eventually([&] { return hearsNote(hub, 440.0); }), "sends pitch when the song starts");
	}

	void oldPhone() {
		std::cout << "An older phone, which does not know idle mode" << std::endl;
		std::string const code = generatePairingCode();
		OldPhone phone(code);
		Hub hub(hubFor(code, phone.port()));
		check(eventually([&] { return slotOf(hub).sending == SendMode::Pitch; }), "connects, sending pitch");
		hub.setMode(0, SendMode::Audio);
		check(eventually([&] { return slotOf(hub).sending == SendMode::Audio; }), "sends its voice when asked");
		hub.setMode(0, SendMode::Idle);
		check(eventually([&] { return slotOf(hub).sending == SendMode::Pitch; }), "audio to idle: it stops sending its voice, and sends pitch");
		check(phone.asked() == std::vector<std::string>{"audio", "pitch"}, "it is never asked to idle");

		std::uint64_t const before = slotOf(hub).frames;
		bool got = false;
		check(eventually([&] {
			phone.sendPitch();
			got = got || hub.latestPitch(0).has_value();
			return slotOf(hub).frames >= before + 20;
		}), "idle: its pitch arrives");
		check(!got, "idle: the game does not get that pitch");
		hub.setMode(0, SendMode::Pitch);
		check(eventually([&] { phone.sendPitch(); return hearsNote(hub, 440.0); }), "idle to pitch: the game gets its pitch again");
	}
}

int main() {
	rtc::InitLogger(rtc::LogLevel::Error);
	namesOnTheWire();
	everyMode();
	idleBeforeConnecting();
	oldPhone();
	rtc::Cleanup().wait_for(2s);
	std::cout << (g_failures ? std::to_string(g_failures) + " FAILED" : std::string("All passed")) << std::endl;
	return g_failures ? 1 : 0;
}
