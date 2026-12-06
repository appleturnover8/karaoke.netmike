// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "phone_session.hh"

#include "analyzer.hh"
#include "discovery.hh"
#include "usdx_pitch.hh"
#include "vocaluxe_pitch.hh"

#include <nlohmann/json.hpp>
#include <opus.h>
#include <rtc/rtc.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

namespace netmike {

using json = nlohmann::json;
using namespace std::chrono_literals;

char const* toString(PhoneStatus::State state) {
	switch (state) {
	  case PhoneStatus::State::Listening: return "Listening";
	  case PhoneStatus::State::Handshaking: return "Handshaking";
	  case PhoneStatus::State::Streaming: return "Streaming";
	  case PhoneStatus::State::Stopped: return "Stopped";
	}
	return "?";
}

namespace {
	constexpr std::size_t kFramesPerPacket = 8;  // Each packet repeats the last 8 frames; sent every 2nd frame
	constexpr std::size_t kMaxLogLines = 200;

	/// Linear interpolation between sample rates, for the 44.1 kHz microphones some phones have: Opus takes 48 kHz.
	/// Only ever upsamples here, so it needs no anti-aliasing filter; plenty for speech.
	struct Resampler {
		double step = 1.0;  // Input samples per output sample
		double t = 0.0;     // Position of the next output, from prev (0) towards the next input sample (1)
		float prev = 0.0f;
		template <typename Out> void process(float const* in, std::size_t n, Out&& out) {
			for (std::size_t i = 0; i < n; ++i) {
				float cur = in[i];
				for (; t <= 1.0; t += step) out(prev + (cur - prev) * static_cast<float>(t));
				t -= 1.0;
				prev = cur;
			}
		}
	};

	std::optional<std::string> getString(json const& j, char const* key) {
		auto it = j.find(key);
		if (it == j.end() || !it->is_string()) return std::nullopt;
		return it->get<std::string>();
	}

	/// Runs callbacks' work on one thread, so no lock is held while calling into libdatachannel; also runs a
	/// periodic tick there, once one is set.
	class Worker {
	  public:
		Worker(): m_thread([this] { run(); }) {}
		void setTick(std::chrono::milliseconds period, std::function<void()> tick) {
			{
				std::lock_guard<std::mutex> l(m_mutex);
				m_period = period;
				m_tick = std::move(tick);
			}
			m_cv.notify_one();
		}
		~Worker() { stop(); }
		void post(std::function<void()> f) {
			{
				std::lock_guard<std::mutex> l(m_mutex);
				if (m_stop) return;
				m_tasks.push_back(std::move(f));
			}
			m_cv.notify_one();
		}
		/// Finishes every task queued before the call, then stops.
		void stop() {
			{ std::lock_guard<std::mutex> l(m_mutex); m_stop = true; }
			m_cv.notify_one();
			if (m_thread.joinable()) m_thread.join();
		}
	  private:
		void run() {
			std::unique_lock<std::mutex> l(m_mutex);
			auto nextTick = std::chrono::steady_clock::now() + m_period;
			for (;;) {
				m_cv.wait_until(l, nextTick, [this] { return m_stop || !m_tasks.empty(); });
				std::function<void()> f;
				if (!m_tasks.empty()) {
					f = std::move(m_tasks.front());
					m_tasks.pop_front();
				} else if (m_stop) {
					break;  // Stopped and drained
				} else if (auto now = std::chrono::steady_clock::now(); now >= nextTick) {
					nextTick = now + m_period;
					f = m_tick;
				}
				if (!f) continue;
				l.unlock();
				try { f(); } catch (std::exception const&) {}
				l.lock();
			}
		}
		std::mutex m_mutex;
		std::condition_variable m_cv;
		std::deque<std::function<void()>> m_tasks;
		std::chrono::milliseconds m_period{500};
		std::function<void()> m_tick;
		bool m_stop = false;
		std::thread m_thread;
	};
}

struct PhoneSession::Impl {
	enum class Expect { Auth, Offer, Nothing };

	PhoneOptions opt;
	// Status and log, shared with any thread
	mutable std::mutex statusMutex;
	PhoneStatus st;
	std::deque<std::string> logLines;
	// What to send; written by the network threads and setMuted(), read by the capture thread
	std::atomic<SendMode> mode{SendMode::Pitch};
	std::atomic<bool> muted{false};
	std::atomic<PitchAnalyzer> analyzerKind{PitchAnalyzer::Performous};  // Which pitch analysis the hub asked for
	/// When the hub last pinged; written by libdatachannel's thread, read by the worker's tick
	std::atomic<std::int64_t> lastPingUs{0};
	// Network, worker thread only (except the pitch and audio channels, which the capture thread reads)
	Worker worker;
	std::unique_ptr<rtc::WebSocketServer> server;
	std::unique_ptr<Publisher> publisher;
	std::vector<std::shared_ptr<rtc::WebSocket>> pending;
	std::shared_ptr<rtc::WebSocket> ws;
	std::shared_ptr<rtc::PeerConnection> pc;
	std::shared_ptr<rtc::DataChannel> control;
	std::mutex channelMutex;
	std::shared_ptr<rtc::DataChannel> pitchChannel, audioChannel;
	std::string phoneNonce, hubNonce;
	Expect expect = Expect::Auth;
	// Audio, capture thread only. Performous' and USDX's analyses are fed all the time, so that switching needs no new
	// audio first. Vocaluxe's only while the hub wants it (its resampling to 44.1 kHz costs as much as its analysis):
	// it starts afresh when switched to, and has a first result 2048 samples (46 ms) later.
	Analyzer analyzer;
	usdx::PitchDetector usdxPitch;
	vocaluxe::PitchDetector vocaluxePitch;
	PitchFrame vocaluxeLast;       // Vocaluxe's newest result (freq, stableDb), repeated until the next
	PitchAnalyzer running = PitchAnalyzer::Performous;  // The one emitting frames: analyzerKind, at the next frame
	std::size_t hop;               // Samples per pitch frame (10 ms)
	std::size_t inHop = 0;         // Samples fed since the last frame
	std::deque<PitchFrame> recent;
	std::uint32_t seq = 0;
	OpusEncoder* encoder = nullptr;
	Resampler resampler;
	std::vector<float> audioFrame = std::vector<float>(kAudioFrameSamples);
	std::size_t audioFill = 0;     // Samples in audioFrame
	double levelPeak = 0.0;        // Peak power with decay, as the analyzer measures it, for voice mode
	std::uint32_t audioSeq = 0;
	std::uint8_t opusBuf[kMaxOpusPacket];

	explicit Impl(PhoneOptions o): opt(std::move(o)), analyzer(opt.sampleRate, "netmike"), usdxPitch(opt.sampleRate),
	  vocaluxePitch(opt.sampleRate),
	  hop(static_cast<std::size_t>(std::lround(opt.sampleRate / 100.0))) {
		muted = opt.muted;
		st.muted = opt.muted;
		resampler.step = opt.sampleRate / kAudioRate;
		int err = OPUS_OK;
		encoder = opus_encoder_create(kAudioRate, 1, OPUS_APPLICATION_VOIP, &err);
		if (err != OPUS_OK || !encoder) throw std::runtime_error(std::string("Opus encoder: ") + opus_strerror(err));
		opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000));
		// Each packet also carries a coarse copy of the previous frame, so a single lost packet can be recovered
		opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(1));
		opus_encoder_ctl(encoder, OPUS_SET_PACKET_LOSS_PERC(10));
		worker.setTick(500ms, [this] { checkHubAlive(); });
	}
	~Impl() { opus_encoder_destroy(encoder); }
	Impl(Impl const&) = delete;
	Impl& operator=(Impl const&) = delete;

	void log(std::string msg) {
		std::lock_guard<std::mutex> l(statusMutex);
		logLines.push_back(std::move(msg));
		if (logLines.size() > kMaxLogLines) logLines.pop_front();
	}
	void setState(PhoneStatus::State s) { std::lock_guard<std::mutex> l(statusMutex); st.state = s; }

	std::shared_ptr<rtc::DataChannel> currentPitch() {
		std::lock_guard<std::mutex> l(channelMutex);
		return pitchChannel;
	}
	std::shared_ptr<rtc::DataChannel> currentAudio() {
		std::lock_guard<std::mutex> l(channelMutex);
		return audioChannel;
	}

	std::string stateMessage() const {
		return json{{"t", "state"}, {"mode", toString(mode.load())}, {"muted", muted.load()}, {"analyzer", toString(analyzerKind.load())}}.dump();
	}
	/// What is being sent, for the log
	std::string sendingText() const {
		return muted ? "muted, sending nothing" : mode == SendMode::Audio ? "sending audio" : "sending pitch";
	}

	// ---- Signalling (callbacks register at once, work goes to the worker) ----

	void newClient(std::shared_ptr<rtc::WebSocket> sock) {
		std::string remote = sock->remoteAddress().value_or("?");
		if (!isLocalAddress(hostOf(remote))) {
			log("Rejected " + remote + ": not a local network address");
			sock->close();
			return;
		}
		std::weak_ptr<rtc::WebSocket> w = sock;
		sock->onOpen([this, w, remote] { worker.post([this, w, remote] { if (auto s = w.lock()) opened(s, remote); }); });
		sock->onMessage([this, w](rtc::message_variant m) {
			if (auto* text = std::get_if<std::string>(&m))
				worker.post([this, w, t = std::move(*text)] { if (auto s = w.lock()) signal(s, t); });
		});
		sock->onClosed([this, w] {
			worker.post([this, w] {
				auto s = w.lock();
				pending.erase(std::remove(pending.begin(), pending.end(), s), pending.end());
				if (s && s == ws && !pc) endSession("signalling closed", true);
			});
		});
		worker.post([this, sock] { pending.push_back(sock); });  // Keep it alive until it opens or closes
	}

	void opened(std::shared_ptr<rtc::WebSocket> sock, std::string const& remote) {
		pending.erase(std::remove(pending.begin(), pending.end(), sock), pending.end());
		if (ws || pc) {
			log("Refused " + remote + ": already connected to a hub");
			sock->send(json{{"t", "error"}, {"message", "busy"}}.dump());
			sock->close();
			return;
		}
		log("Hub connecting from " + remote);
		ws = sock;
		phoneNonce = randomNonce();
		expect = Expect::Auth;
		{
			std::lock_guard<std::mutex> l(statusMutex);
			st.state = PhoneStatus::State::Handshaking;
			st.hub = remote;
			st.error.clear();
		}
		sock->send(json{{"t", "challenge"}, {"v", kProtocolVersion}, {"nonce", phoneNonce}}.dump());
	}

	void signal(std::shared_ptr<rtc::WebSocket> sock, std::string const& text) {
		if (sock != ws) return;
		json j = json::parse(text, nullptr, false);
		if (j.is_discarded() || !j.is_object()) return endSession("malformed signalling message", true);
		std::string type = getString(j, "t").value_or("");
		if (type == "auth" && expect == Expect::Auth) {
			auto nonce = getString(j, "nonce");
			auto m = getString(j, "mac");
			if (!nonce || nonce->size() != 64 || !m || !macEqual(*m, mac(opt.code, "hub-auth", {phoneNonce, *nonce}))) {
				sock->send(json{{"t", "error"}, {"message", "authentication failed"}}.dump());
				return endSession("hub failed authentication (different pairing code?)", true);
			}
			hubNonce = *nonce;
			expect = Expect::Offer;
			sock->send(json{{"t", "auth-ok"}, {"mac", mac(opt.code, "phone-auth", {phoneNonce, hubNonce})}}.dump());
			log("Hub authenticated");
		} else if (type == "offer" && expect == Expect::Offer) {
			auto sdp = getString(j, "sdp");
			auto m = getString(j, "mac");
			if (!sdp || !m || !macEqual(*m, mac(opt.code, "offer", {phoneNonce, hubNonce, *sdp})))
				return endSession("offer failed authentication", true);
			expect = Expect::Nothing;
			log("Authenticated offer received");
			startPeerConnection(*sdp);
		} else {
			endSession("unexpected signalling message \"" + type + "\"", true);
		}
	}

	void startPeerConnection(std::string const& offer) {
		rtc::Configuration cfg;  // No ICE servers: host candidates only, so traffic stays on the local network
		cfg.maxMessageSize = 16 * 1024;
		pc = std::make_shared<rtc::PeerConnection>(cfg);
		std::weak_ptr<rtc::PeerConnection> wpc = pc;
		pc->onStateChange([this, wpc](rtc::PeerConnection::State s) { worker.post([this, wpc, s] { if (wpc.lock() == pc) pcState(s); }); });
		pc->onGatheringStateChange([this, wpc](rtc::PeerConnection::GatheringState s) {
			if (s == rtc::PeerConnection::GatheringState::Complete) worker.post([this, wpc] { if (wpc.lock() == pc) sendAnswer(); });
		});
		pc->onDataChannel([this, wpc](std::shared_ptr<rtc::DataChannel> dc) {
			watchChannel(dc);
			worker.post([this, wpc, dc] { if (wpc.lock() == pc) dataChannel(dc); });
		});
		try {
			pc->setRemoteDescription(rtc::Description(offer, "offer"));  // The answer is created automatically
		} catch (std::exception const& e) {
			endSession(std::string("bad offer: ") + e.what(), true);
		}
	}

	void sendAnswer() {
		auto desc = pc->localDescription();
		if (!desc || !ws) return;
		std::string sdp = *desc;
		ws->send(json{{"t", "answer"}, {"sdp", sdp}, {"mac", mac(opt.code, "answer", {phoneNonce, hubNonce, sdp})}}.dump());
		log("Authenticated answer sent");
	}

	void pcState(rtc::PeerConnection::State s) {
		using S = rtc::PeerConnection::State;
		if (s == S::Connected) {
			std::string remote = pc->remoteAddress().value_or("?");
			if (!isLocalAddress(hostOf(remote))) return endSession("peer connected from non-local address " + remote, true);
			log("Encrypted connection up with " + remote);
		} else if (s == S::Disconnected || s == S::Failed || s == S::Closed) {
			endSession("connection to the hub lost", true);
		}
	}

	/// Called from libdatachannel's thread as soon as a channel arrives, so no message is missed.
	void watchChannel(std::shared_ptr<rtc::DataChannel> dc) {
		std::weak_ptr<rtc::DataChannel> w = dc;
		if (dc->label() == kControlLabel) {
			dc->onMessage([this, w](rtc::message_variant m) {
				auto* text = std::get_if<std::string>(&m);
				if (!text) return;
				json j = json::parse(*text, nullptr, false);
				if (j.is_discarded() || !j.is_object()) return;
				std::string type = getString(j, "t").value_or("");
				if (type == "ping") {
					lastPingUs = nowUs();
					// Reply here rather than via the worker: queueing delay would bias the hub's clock estimate
					if (auto chan = w.lock())
						chan->send(json{{"t", "pong"}, {"id", j.value("id", 0)}, {"t1", j.value("t1", std::int64_t{0})}, {"t2", nowUs()}}.dump());
				} else if (type == "welcome") {
					int slot = j.value("slot", 0);
					std::string colour = j.value("colour", std::string());
					{
						std::lock_guard<std::mutex> l(statusMutex);
						st.slot = slot;
						auto rgb = parseColour(colour);
						st.colour = rgb ? formatColour(*rgb) : "";
					}
					log("Welcome: slot " + std::to_string(slot) + ", colour " + colour);
				} else if (type == "mode") {
					auto asked = parseSendMode(getString(j, "mode").value_or(""));
					if (!asked) return;
					SendMode old = mode.exchange(*asked);
					{
						std::lock_guard<std::mutex> l(statusMutex);
						st.mode = *asked;
					}
					if (auto chan = w.lock()) chan->send(stateMessage());  // Confirms even an unchanged mode
					if (old != *asked) log(std::string("Performous asked for ") + toString(*asked) + ": " + sendingText());
				} else if (type == "analyzer") {
					auto asked = parsePitchAnalyzer(getString(j, "name").value_or(""));
					if (!asked) {
						log("The hub asked for an unknown pitch analysis \"" + getString(j, "name").value_or("") + "\"; keeping " + toString(analyzerKind.load()));
					} else {
						PitchAnalyzer old = analyzerKind.exchange(*asked);
						{
							std::lock_guard<std::mutex> l(statusMutex);
							st.analyzer = *asked;
						}
						if (old != *asked) log(std::string("The hub asked for pitch analysis ") + toString(*asked));
					}
					if (auto chan = w.lock()) chan->send(stateMessage());  // Says which one runs, asked for or not
				}
			});
		}
		dc->onClosed([this, w] {
			worker.post([this, w] {
				auto chan = w.lock();
				if (chan && (chan == control || chan == currentPitch() || chan == currentAudio())) endSession(chan->label() + " channel closed", false);
			});
		});
	}

	void dataChannel(std::shared_ptr<rtc::DataChannel> dc) {
		std::string label = dc->label();
		if (label == kControlLabel) {
			control = dc;
			std::string hello = json{{"t", "hello"}, {"name", opt.name}, {"colour", opt.colour}, {"analyzer", toString(analyzerKind.load())},
			  {"analyzers", {toString(PitchAnalyzer::Performous), toString(PitchAnalyzer::Usdx), toString(PitchAnalyzer::Vocaluxe)}}}.dump();
			std::weak_ptr<rtc::DataChannel> w = dc;
			// The state goes on the worker after hello, so a later setMuted() cannot be overtaken by it
			auto greet = [this, w, hello] {
				if (auto chan = w.lock()) chan->send(hello);
				worker.post([this, w] { if (auto chan = w.lock(); chan && chan == control) chan->send(stateMessage()); });
			};
			if (dc->isOpen()) greet();
			else dc->onOpen(greet);
		} else if (label == kPitchLabel) {
			std::lock_guard<std::mutex> l(channelMutex);
			pitchChannel = dc;
		} else if (label == kAudioLabel) {
			std::lock_guard<std::mutex> l(channelMutex);
			audioChannel = dc;
		} else {
			dc->close();
		}
		if (control && currentPitch() && currentAudio() && ws) {
			// All channels are up: signalling is no longer needed
			ws->resetCallbacks();
			ws->close();
			ws.reset();
			lastPingUs = nowUs();  // The hub's silence is timed from here
			setState(PhoneStatus::State::Streaming);
			log("Connected to the hub: " + sendingText());
		}
	}

	/// Worker tick. A hub that crashed, or a phone gone out of Wi-Fi range, closes nothing: without this the
	/// connection would take ICE's timeouts (over 10 s) to fail, with the microphone on all the while.
	void checkHubAlive() {
		if (!pc || ws || !control) return;  // Streaming only: signalling has its own timeouts
		std::int64_t silent = nowUs() - lastPingUs.load();
		if (silent > kHubSilenceLimitUs)
			endSession("no word from the hub for " + std::to_string(silent / 1'000'000) + " s", true);
	}

	void endSession(std::string const& why, bool isError) {
		if (!ws && !pc) return;
		log("Session ended: " + why);
		std::shared_ptr<rtc::DataChannel> pitch, audio;
		{
			std::lock_guard<std::mutex> l(channelMutex);
			pitch.swap(pitchChannel);
			audio.swap(audioChannel);
		}
		if (pitch) { pitch->resetCallbacks(); pitch->close(); }
		if (audio) { audio->resetCallbacks(); audio->close(); }
		mode = SendMode::Pitch;  // The next hub starts in pitch mode too
		analyzerKind = PitchAnalyzer::Performous;  // and with Performous' analysis, until it asks for another
		if (control) { control->resetCallbacks(); control->close(); control.reset(); }
		if (pc) { pc->resetCallbacks(); pc->close(); pc.reset(); }
		if (ws) { ws->resetCallbacks(); ws->close(); ws.reset(); }
		expect = Expect::Auth;
		std::lock_guard<std::mutex> l(statusMutex);
		st.state = PhoneStatus::State::Listening;
		st.hub.clear();
		st.slot = 0;
		st.colour.clear();
		st.mode = SendMode::Pitch;
		st.analyzer = PitchAnalyzer::Performous;
		st.error = isError ? why : "";
	}

	// ---- Audio ----

	void feed(float const* samples, std::size_t count, std::int64_t lastSampleUs) {
		if (mode == SendMode::Audio) {
			// No pitch analysis while chatting: nothing would use it. The UI still gets the level.
			if (!muted) feedAudio(samples, count, lastSampleUs);
			else audioFill = 0;  // Drop a partial frame: the next one starts fresh
			recent.clear();  // Back in pitch mode, the first packet must not repeat frames from before
			inHop = 0;
			measureLevel(samples, count);
		} else {
			audioFill = 0;
			feedPitch(samples, count, lastSampleUs);  // Also measures the level, in the analyzer
		}
	}

	/// The level for the UI without the analyzer: the same peak-with-decay that Analyzer::getPeak() reports.
	void measureLevel(float const* samples, std::size_t count) {
		for (std::size_t i = 0; i < count; ++i) {
			double p = double(samples[i]) * samples[i];
			if (p > levelPeak) levelPeak = p; else levelPeak *= 0.999;
		}
		double db = levelPeak > 0.0 ? 10.0 * std::log10(levelPeak) : -200.0;
		std::lock_guard<std::mutex> l(statusMutex);
		st.freq = 0.0f;
		st.stableDb = -200.0f;
		st.peakDb = static_cast<float>(std::max(db, -200.0));
	}

	/// Resamples to 48 kHz, cuts 20 ms frames, encodes them with Opus and sends each as one packet.
	void feedAudio(float const* samples, std::size_t count, std::int64_t lastSampleUs) {
		double const usPerSample = 1e6 / opt.sampleRate;
		auto dc = currentAudio();
		std::size_t consumed = 0;
		std::uint64_t sent = 0;
		auto push = [&](float v) {
			audioFrame[audioFill++] = v;
			if (audioFill < audioFrame.size()) return;
			audioFill = 0;
			int bytes = opus_encode_float(encoder, audioFrame.data(), kAudioFrameSamples, opusBuf, static_cast<opus_int32>(sizeof opusBuf));
			if (bytes <= 0 || !dc || !dc->isOpen()) return;
			// The frame ends at the input sample being consumed now; it began 20 ms earlier
			auto endUs = lastSampleUs - static_cast<std::int64_t>(static_cast<double>(count - consumed) * usPerSample);
			auto packet = encodeAudioPacket(audioSeq++, endUs - 20'000, opusBuf, static_cast<std::size_t>(bytes));
			try { dc->send(packet.data(), packet.size()); ++sent; } catch (std::exception const&) {}
		};
		if (opt.sampleRate == kAudioRate) {
			for (; consumed < count; ++consumed) push(samples[consumed]);
		} else {
			for (; consumed < count; ++consumed) resampler.process(samples + consumed, 1, push);
		}
		if (sent) {
			std::lock_guard<std::mutex> l(statusMutex);
			st.audioPacketsSent += sent;
		}
	}

	void feedPitch(float const* samples, std::size_t count, std::int64_t lastSampleUs) {
		double const usPerSample = 1e6 / opt.sampleRate;
		std::size_t i = 0;
		while (i < count) {
			// Never more than one hop per call into the analyzer: its input buffer only holds 2 * FFT_N samples
			std::size_t n = std::min(count - i, hop - inHop);
			analyzer.input(samples + i, samples + i + n);
			usdxPitch.input(samples + i, n);
			if (analyzerKind.load() == PitchAnalyzer::Vocaluxe) vocaluxePitch.input(samples + i, n);
			i += n;
			inHop += n;
			if (inHop < hop) break;
			inHop = 0;
			analyzer.process();  // Always: it also measures the level the app shows
			PitchAnalyzer const wanted = analyzerKind.load();
			if (wanted != running) {
				running = wanted;
				recent.clear();  // No frame of the other analysis is repeated after the switch
				if (running == PitchAnalyzer::Vocaluxe) {
					vocaluxePitch.reset();  // Nothing from an earlier time it ran (this hop's samples too: 10 ms)
					vocaluxeLast = PitchFrame{};
				}
			}
			PitchFrame f;
			double delaySamples;  // Input samples from what the frame describes to the last sample consumed so far
			if (running == PitchAnalyzer::Usdx) {
				// The centre of the newest window, which ends at the last sample consumed
				delaySamples = static_cast<double>(usdx::PitchDetector::kBufferSize) * usdxPitch.decimation() / 2.0;
				double const floor = std::pow(10.0, kUsdxFloorDb / 20.0);
				usdx::PitchDetector::Result const r = usdxPitch.analyze(floor);
				f.freq = r.toneAbs >= 0 ? static_cast<float>(usdx::PitchDetector::toneFrequency(r.toneAbs)) : 0.0f;
				f.stableDb = r.maxVolume > 0.0 ? static_cast<float>(std::max(20.0 * std::log10(r.maxVolume), -200.0)) : -200.0f;
			} else if (running == PitchAnalyzer::Vocaluxe) {
				delaySamples = vocaluxePitch.latencySamples();
				// A result once a window is complete (every 1024 samples at 44.1 kHz); the frames between repeat it
				if (auto const r = vocaluxePitch.analyze()) {
					vocaluxeLast.freq = r->toneAbs >= 0 ? static_cast<float>(vocaluxe::PitchDetector::toneFrequency(r->toneAbs)) : 0.0f;
					vocaluxeLast.stableDb = r->maxVolume > 0.0f ? static_cast<float>(std::max(20.0 * std::log10(r->maxVolume), -200.0)) : -200.0f;
				}
				f.freq = vocaluxeLast.freq;
				f.stableDb = vocaluxeLast.stableDb;
			} else {
				delaySamples = static_cast<double>(FFT_N) / 2.0;  // The centre of the newest window, as above
				Tone const* tone = analyzer.findTone();
				f.freq = tone ? static_cast<float>(tone->freq) : 0.0f;
				f.stableDb = tone && std::isfinite(tone->stabledb) ? static_cast<float>(tone->stabledb) : -200.0f;
			}
			// count - i: the samples of this call not consumed yet, newer than the last one consumed
			f.captureUs = lastSampleUs - static_cast<std::int64_t>((static_cast<double>(count - i) + delaySamples) * usPerSample);
			emit(f);
		}
	}

	void emit(PitchFrame const& f) {
		bool const sending = mode == SendMode::Pitch && !muted;
		// Not sending: forget the recent frames, so the first packet after resuming repeats none from before
		if (!sending) recent.clear();
		else recent.push_back(f);
		if (recent.size() > kFramesPerPacket) recent.pop_front();
		++seq;
		std::uint64_t sent = 0;
		if (sending && seq % 2 == 0) {
			if (auto dc = currentPitch(); dc && dc->isOpen()) {
				std::vector<PitchFrame> frames(recent.begin(), recent.end());
				auto packet = encodePitchPacket(seq - static_cast<std::uint32_t>(frames.size()), frames.data(), frames.size());
				try { dc->send(packet.data(), packet.size()); sent = 2; } catch (std::exception const&) {}
			}
		}
		double peak = analyzer.getPeak();
		std::lock_guard<std::mutex> l(statusMutex);
		st.freq = f.freq;
		st.stableDb = f.stableDb;
		st.peakDb = std::isfinite(peak) ? static_cast<float>(std::max(peak, -200.0)) : -200.0f;
		st.framesSent += sent;
	}
};

PhoneSession::PhoneSession(PhoneOptions options) {
	auto code = normalisePairingCode(options.code);
	if (!code) throw std::invalid_argument("invalid pairing code");
	options.code = *code;
	if (!(options.sampleRate >= 8000.0 && options.sampleRate <= 192000.0)) throw std::invalid_argument("unsupported sample rate");
	options.name = sanitiseName(options.name);
	if (options.name.empty()) options.name = "Net Mike";
	if (options.serviceName.empty()) options.serviceName = options.name;
	self = std::make_unique<Impl>(std::move(options));
	Impl& s = *self;

	rtc::WebSocketServer::Configuration cfg;
	cfg.port = s.opt.port;
	cfg.enableTls = true;  // Self-signed certificate generated now; the hub authenticates us with the pairing code
	cfg.maxMessageSize = kMaxSignallingMessage;
	cfg.connectionTimeout = 10s;
	s.server = std::make_unique<rtc::WebSocketServer>(cfg);  // Throws if the port is taken
	Impl* impl = &s;
	s.server->onClient([impl](std::shared_ptr<rtc::WebSocket> sock) { impl->newClient(sock); });
	{
		std::lock_guard<std::mutex> l(s.statusMutex);
		s.st.state = PhoneStatus::State::Listening;
		s.st.port = s.server->port();
	}
	s.log("Listening on port " + std::to_string(s.server->port()) + " as \"" + s.opt.name + "\"");
	if (s.opt.advertise) {
		s.publisher = std::make_unique<Publisher>(s.opt.serviceName, s.server->port());
		if (s.publisher->available()) s.log("Advertising " + std::string(kServiceType) + " as \"" + s.opt.serviceName + "\"");
		else { s.log("Not advertising: " + s.publisher->error()); s.publisher.reset(); }
	}
}

PhoneSession::~PhoneSession() {
	Impl& s = *self;
	s.publisher.reset();
	if (s.server) s.server->stop();
	s.worker.post([&s] {
		s.endSession("stopped", false);
		for (auto& sock: s.pending) { sock->resetCallbacks(); sock->close(); }
		s.pending.clear();
	});
	s.worker.stop();
}

void PhoneSession::feed(float const* samples, std::size_t count, std::int64_t lastSampleUs) {
	self->feed(samples, count, lastSampleUs);
}

void PhoneSession::setMuted(bool muted) {
	Impl& s = *self;
	if (s.muted.exchange(muted) == muted) return;
	{
		std::lock_guard<std::mutex> l(s.statusMutex);
		s.st.muted = muted;
	}
	s.log(muted ? "Muted: sending nothing" : "Unmuted: " + s.sendingText());
	s.worker.post([&s] { if (s.control && s.control->isOpen()) try { s.control->send(s.stateMessage()); } catch (std::exception const&) {} });
}

PhoneStatus PhoneSession::status() const {
	std::lock_guard<std::mutex> l(self->statusMutex);
	return self->st;
}

std::vector<std::string> PhoneSession::drainLog() {
	std::lock_guard<std::mutex> l(self->statusMutex);
	std::vector<std::string> out(self->logLines.begin(), self->logLines.end());
	self->logLines.clear();
	return out;
}

std::uint16_t PhoneSession::port() const {
	std::lock_guard<std::mutex> l(self->statusMutex);
	return self->st.port;
}

}  // namespace netmike
